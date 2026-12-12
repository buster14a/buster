// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Wavefront Engine top-level driver: Stage 0 Slab + Tile-Locked Stages 1-5 Pipeline.
#ifndef BUSTER_C_WAVEFRONT_C
#define BUSTER_C_WAVEFRONT_C

#include <time.h>
#include "buster/compiler/c_wavefront_base.h"
#include "buster/compiler/c_wavefront_lex.c"
#include "buster/compiler/c_wavefront_intern.c"
#include "buster/compiler/c_wavefront_pp.c"
#include "buster/compiler/c_wavefront_encode.c"
#include "buster/compiler/c_wavefront_lower.c"
#ifndef BUSTER_WF_NO_BAKED_PREDEFS
#include "buster/compiler/c_wavefront_predefs_baked.h"
#endif

static inline uint64_t wf_now_ns(void)
{
    struct timespec ts;
    (void)clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * UINT64_C(1000000000) + (uint64_t)ts.tv_nsec;
}

#ifndef BUSTER_WF_NO_BAKED_PREDEFS
BUSTER_WF_COLD
static void wf_restore_baked_base_cold(WfEngine* eng)
{
    uint64_t* const t0 = eng->t0;
    uint32_t* const t0_val = (uint32_t*)(t0 + BUSTER_WF_T0_SIZE);
    for (uint32_t i = 0u; i < BUSTER_WF_BAKED_T0_COUNT; i += 1u)
    {
        const uint32_t s = wf_baked_t0_slot[i];
        t0[s] = wf_baked_t0_key[i];
        t0_val[s] = wf_baked_t0_val[i];
    }
    WfL2Set* const l2 = eng->l2_idents;
    for (uint32_t i = 0u; i < BUSTER_WF_BAKED_L2_COUNT; i += 1u)
    {
        const uint16_t si = wf_baked_l2_idx[i];
        memcpy(l2 + si, wf_baked_l2_raw + (size_t)i * 8u, sizeof(WfL2Set));
        eng->l2_dirty_sets[i] = si;
    }
    eng->l2_dirty_count = BUSTER_WF_BAKED_L2_COUNT;
    for (uint32_t i = 0u; i < BUSTER_WF_BAKED_BLOOM_COUNT; i += 1u)
    {
        eng->defined_bloom[wf_baked_bloom_idx[i]] = wf_baked_bloom_val[i];
    }
    memcpy(eng->str_pool, wf_baked_str_pool, BUSTER_WF_BAKED_STR_USED);
    memcpy(eng->ident_str_off, wf_baked_ident_str_off, (size_t)(BUSTER_WF_BAKED_IDENT_COUNT + 1u) * sizeof(uint32_t));
    memcpy(eng->ident_str_len, wf_baked_ident_str_len, (size_t)(BUSTER_WF_BAKED_IDENT_COUNT + 1u) * sizeof(uint16_t));
    memcpy(eng->binds, wf_baked_binds, (size_t)(BUSTER_WF_BAKED_IDENT_COUNT + 1u) * sizeof(WfBind));
    memcpy(eng->macros, wf_baked_macros_raw, (size_t)(BUSTER_WF_BAKED_MACRO_COUNT + 1u) * sizeof(WfMacro));
    memcpy(eng->macro_def_hash, wf_baked_macro_def_hash, (size_t)(BUSTER_WF_BAKED_MACRO_COUNT + 1u) * sizeof(uint64_t));
    memcpy(eng->macro_of_ident, wf_baked_macro_of_ident, (size_t)(BUSTER_WF_BAKED_IDENT_COUNT + 1u) * sizeof(uint32_t));
    memcpy(eng->is_macro_bits, wf_baked_is_macro_bits, sizeof(wf_baked_is_macro_bits));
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
        memcpy(eng->f64_is_f32, wf_baked_f64_is_f32, BUSTER_WF_BAKED_F64_COUNT);
    }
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
    memcpy(&eng->structs[1], wf_baked_struct1_raw, sizeof(WfStructInfo));
    memcpy(&eng->arr_info[1], wf_baked_arr1_raw, sizeof(WfArrayInfo));
    eng->pp_base_seeded = true;
    eng->pp_predefs_seeded = false;
}
#endif

BUSTER_WF_COLD
static bool wf_engine_init(WfEngine* eng, uint64_t slab_bytes)
{
    memset(eng, 0, sizeof(*eng));
    // Zone 0 (hot_slab): 1 x 2 MB MADV_HUGEPAGE for ALL compact hot tables + label_off (~2.01 MB -> 1 fault!).
    // Zone 1 (2 MB-aligned MADV_HUGEPAGE regions in slab): dense sequential stream buffers (elf_out/text, rodata, tile).
    // Zone 2 (4 KB MADV_NOHUGEPAGE in slab): sparse ID/overflow arrays (zero clear_page_erms on untouched tails!).
    bool ok = wf_slab_init_ex(&eng->hot_slab, BUSTER_WF_HUGE_PAGE, true) &&
              wf_slab_init_ex(&eng->slab, slab_bytes, false);
    if (ok)
    {
        WfSlab* const hs = &eng->hot_slab;
        WfSlab* const s = &eng->slab;
        eng->t0 = (uint64_t*)wf_slab_alloc(hs, (uint64_t)BUSTER_WF_T0_SIZE * (sizeof(uint64_t) + sizeof(uint32_t)), 64u);
        eng->t1 = (WfT1Entry*)wf_slab_alloc(hs, (uint64_t)BUSTER_WF_T1_SIZE * sizeof(WfT1Entry), 64u);
        eng->member_l1 = (WfMemberCache*)wf_slab_alloc(hs, (uint64_t)BUSTER_WF_MEMB_L1_SIZE * sizeof(WfMemberCache), 64u);
        eng->l2_idents = (WfL2Set*)wf_slab_alloc(hs, (uint64_t)BUSTER_WF_L2_SETS * sizeof(WfL2Set), 64u);
        eng->members = (WfMemberSet*)wf_slab_alloc(hs, (uint64_t)BUSTER_WF_MEMB_SETS * sizeof(WfMemberSet), 64u);
        eng->vfs_ht = (uint16_t*)wf_slab_alloc(hs, (uint64_t)BUSTER_WF_VFS_HT_SIZE * sizeof(uint16_t), 64u);
        eng->label_off = (uint32_t*)wf_slab_alloc(hs, (uint64_t)(BUSTER_WF_MAX_LABELS + 1u) * sizeof(uint32_t), 64u);
        eng->hot_slab.persistent_end = eng->hot_slab.used;

        eng->patches = (WfBranchPatch*)wf_slab_alloc(s, (uint64_t)(BUSTER_WF_MAX_PATCHES + 16u) * sizeof(WfBranchPatch), 64u);
        eng->t1_long = (WfT1LongEntry*)wf_slab_alloc(s, (uint64_t)BUSTER_WF_T1L_SIZE * sizeof(WfT1LongEntry), 64u);
        eng->switch_cases = (WfSwitchCase*)wf_slab_alloc(s, 2048u * sizeof(WfSwitchCase), 64u);
        eng->hdr_cache = (WfHdrCacheEntry*)wf_slab_alloc(s, (uint64_t)BUSTER_WF_MAX_HDR_CACHE * sizeof(WfHdrCacheEntry), 64u);

        eng->binds = (WfBind*)wf_slab_alloc(s, (uint64_t)BUSTER_WF_MAX_IDENTS * sizeof(WfBind), 64u);
        eng->ident_str_off = (uint32_t*)wf_slab_alloc(s, (uint64_t)BUSTER_WF_MAX_IDENTS * sizeof(uint32_t), 64u);
        eng->ident_str_len = (uint16_t*)wf_slab_alloc(s, (uint64_t)BUSTER_WF_MAX_IDENTS * sizeof(uint16_t), 64u);
        eng->ident_sym_idx = (uint32_t*)wf_slab_alloc(s, (uint64_t)BUSTER_WF_MAX_IDENTS * sizeof(uint32_t), 64u);
        eng->ident_asm_off = (uint32_t*)wf_slab_alloc(s, (uint64_t)BUSTER_WF_MAX_IDENTS * sizeof(uint32_t), 64u);
        eng->tag_struct_id = (uint32_t*)wf_slab_alloc(s, (uint64_t)BUSTER_WF_MAX_IDENTS * sizeof(uint32_t), 64u);
        eng->structs = (WfStructInfo*)wf_slab_alloc(s, (uint64_t)BUSTER_WF_MAX_STRUCTS * sizeof(WfStructInfo), 64u);
        eng->struct_field_cap = 65536u;
        eng->struct_fields = (WfStructField*)wf_slab_alloc(s, (uint64_t)eng->struct_field_cap * sizeof(WfStructField), 64u);
        eng->arr_info = (WfArrayInfo*)wf_slab_alloc(s, (uint64_t)BUSTER_WF_MAX_ARRAYS * sizeof(WfArrayInfo), 64u);
        eng->fn_sigs = (WfFnSig*)wf_slab_alloc(s, (uint64_t)BUSTER_WF_MAX_FN_SIGS * sizeof(WfFnSig), 64u);
        eng->i64_pool = (uint64_t*)wf_slab_alloc(s, (uint64_t)BUSTER_WF_MAX_I64_POOL * sizeof(uint64_t), 64u);
        eng->i64_type = (uint32_t*)wf_slab_alloc(s, (uint64_t)BUSTER_WF_MAX_I64_POOL * sizeof(uint32_t), 64u);
        eng->i64_is_ll = (uint8_t*)wf_slab_alloc(s, (uint64_t)BUSTER_WF_MAX_I64_POOL * sizeof(uint8_t), 64u);
        eng->f64_pool = (uint64_t*)wf_slab_alloc(s, (uint64_t)BUSTER_WF_MAX_F64_POOL * sizeof(uint64_t), 64u);
        eng->f64_is_f32 = (uint8_t*)wf_slab_alloc(s, (uint64_t)BUSTER_WF_MAX_F64_POOL * sizeof(uint8_t), 64u);
        eng->ident_ty_extra = (uint8_t*)wf_slab_alloc(s, (uint64_t)BUSTER_WF_MAX_IDENTS * sizeof(uint8_t), 64u);
        eng->macros = (WfMacro*)wf_slab_alloc(s, (uint64_t)BUSTER_WF_MAX_MACROS * sizeof(WfMacro), 64u);
        eng->macro_def_hash = (uint64_t*)wf_slab_alloc(s, (uint64_t)BUSTER_WF_MAX_MACROS * sizeof(uint64_t), 64u);
        eng->macro_of_ident = (uint32_t*)wf_slab_alloc(s, (uint64_t)BUSTER_WF_MAX_IDENTS * sizeof(uint32_t), 64u);
        eng->str_pool_cap = 8u << 20;
        eng->str_pool = (uint8_t*)wf_slab_alloc(s, eng->str_pool_cap, 64u);

        eng->pp_tok_cap = 1048576u;
        eng->pp_tok_kind = (uint8_t*)wf_slab_alloc(s, (uint64_t)eng->pp_tok_cap * sizeof(uint8_t), 64u);
        eng->pp_tok_len = (uint8_t*)wf_slab_alloc(s, (uint64_t)eng->pp_tok_cap * sizeof(uint8_t), 64u);
        eng->pp_tok_flags = (uint8_t*)wf_slab_alloc(s, (uint64_t)eng->pp_tok_cap * sizeof(uint8_t), 64u);
        eng->pp_tok_data = (uint32_t*)wf_slab_alloc(s, (uint64_t)eng->pp_tok_cap * sizeof(uint32_t), 64u);
        eng->pp_param_cap = 131072u;
        eng->pp_param_ids = (uint32_t*)wf_slab_alloc(s, (uint64_t)eng->pp_param_cap * sizeof(uint32_t), 64u);
        eng->pp_hs_cap = 131072u;
        eng->pp_hs_pool = (uint32_t*)wf_slab_alloc(s, (uint64_t)eng->pp_hs_cap * sizeof(uint32_t), 64u);
        eng->pp_flat_dep_cap = 65536u;
        eng->pp_flat_deps = (uint32_t*)wf_slab_alloc(s, (uint64_t)eng->pp_flat_dep_cap * sizeof(uint32_t), 64u);
        eng->macro_flat_dep = (uint32_t*)wf_slab_alloc(s, (uint64_t)BUSTER_WF_MAX_MACROS * sizeof(uint32_t), 64u);
        eng->pp_work_cap = 524288u;
        eng->pp_work_in = (WfPpTok*)wf_slab_alloc(s, (uint64_t)eng->pp_work_cap * sizeof(WfPpTok), 64u);
        eng->pp_work_out = (WfPpTok*)wf_slab_alloc(s, (uint64_t)eng->pp_work_cap * sizeof(WfPpTok), 64u);
        eng->pp_spill_cap = 262144u;
        eng->pp_spill = (WfPpTok*)wf_slab_alloc(s, (uint64_t)eng->pp_spill_cap * sizeof(WfPpTok), 64u);

        eng->data_cap = 16u << 20;
        eng->data_sec = (uint8_t*)wf_slab_alloc(s, eng->data_cap, 64u);
        eng->tdata_cap = 256u << 10;
        eng->tdata = (uint8_t*)wf_slab_alloc(s, eng->tdata_cap, 64u);
        eng->syms = (WfObjSym*)wf_slab_alloc(s, (uint64_t)BUSTER_WF_MAX_SYMS * sizeof(WfObjSym), 64u);
        eng->sym_remap = (uint32_t*)wf_slab_alloc(s, (uint64_t)BUSTER_WF_MAX_SYMS * sizeof(uint32_t), 64u);
        eng->relocs = (WfObjReloc*)wf_slab_alloc(s, (uint64_t)(BUSTER_WF_MAX_RELOCS + 16u) * sizeof(WfObjReloc), 64u);
        eng->data_relocs = (WfObjReloc*)wf_slab_alloc(s, (uint64_t)BUSTER_WF_MAX_DATA_RELOCS * sizeof(WfObjReloc), 64u);
        eng->vfs_entries = (WfVfsEntry*)wf_slab_alloc(s, (uint64_t)BUSTER_WF_MAX_VFS_HDRS * sizeof(WfVfsEntry), 64u);
        eng->predef_snap = (WfPredefSnap*)wf_slab_alloc(s, sizeof(WfPredefSnap), 64u);

        eng->tile = (WfTile*)wf_slab_alloc(s, sizeof(WfTile), 64u);
        eng->rodata_cap = 8u << 20;
        eng->rodata = (uint8_t*)wf_slab_alloc(s, eng->rodata_cap, 64u);
        // Zone 1 (2 MB-aligned MADV_HUGEPAGE stream buffer): elf_out (.text emitted in-place at elf_out + 64!).
        eng->elf_out_cap = 64u << 20;
        eng->elf_out = (uint8_t*)wf_slab_alloc(s, eng->elf_out_cap, BUSTER_WF_HUGE_PAGE);
        if (eng->elf_out != NULL) (void)madvise(eng->elf_out, eng->elf_out_cap, MADV_HUGEPAGE);
        eng->text = eng->elf_out != NULL ? (eng->elf_out + 64u) : NULL;
        eng->text_cap = 24u << 20;
        eng->slab.persistent_end = eng->slab.used;

        // 192 MB contiguous virtual source arena (0..96MB per-TU + 96..192MB persistent zero-copy VFS header pool!).
        eng->src_arena_cap = BUSTER_WF_SRC_ARENA_BYTES;
        void* const sa = mmap(NULL, eng->src_arena_cap, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
        eng->src_arena = (sa != MAP_FAILED) ? (uint8_t*)sa : NULL;
        eng->src = eng->src_arena;

        ok = eng->t0 != NULL && eng->t1 != NULL && eng->t1_long != NULL && eng->l2_idents != NULL &&
             eng->member_l1 != NULL && eng->members != NULL && eng->binds != NULL && eng->tile != NULL &&
             eng->label_off != NULL && eng->patches != NULL && eng->switch_cases != NULL && eng->hdr_cache != NULL &&
             eng->ident_asm_off != NULL && eng->struct_fields != NULL && eng->arr_info != NULL && eng->fn_sigs != NULL &&
             eng->i64_pool != NULL && eng->i64_type != NULL && eng->i64_is_ll != NULL &&
             eng->f64_pool != NULL && eng->f64_is_f32 != NULL && eng->ident_ty_extra != NULL &&
             eng->macros != NULL && eng->macro_def_hash != NULL && eng->macro_of_ident != NULL &&
             eng->pp_tok_kind != NULL && eng->pp_tok_len != NULL && eng->pp_tok_flags != NULL && eng->pp_tok_data != NULL &&
             eng->pp_param_ids != NULL && eng->pp_hs_pool != NULL && eng->pp_flat_deps != NULL && eng->macro_flat_dep != NULL &&
             eng->pp_work_in != NULL && eng->pp_work_out != NULL &&
             eng->pp_spill != NULL &&
             eng->text != NULL && eng->rodata != NULL && eng->data_sec != NULL && eng->tdata != NULL &&
             eng->syms != NULL && eng->sym_remap != NULL && eng->relocs != NULL && eng->data_relocs != NULL &&
             eng->vfs_entries != NULL && eng->vfs_ht != NULL && eng->predef_snap != NULL &&
             eng->elf_out != NULL && eng->src_arena != NULL;
        if (ok)
        {
            eng->t1_gen = 1u;
            eng->str_pool[0] = 0;
            eng->str_pool_used = 1u;
            eng->sym_count = 1u;
            eng->pp_macro_gen = 1u;
#ifndef BUSTER_WF_NO_BAKED_PREDEFS
            wf_restore_baked_base_cold(eng);
#else
            wf_seed_keywords(eng);
#endif
        }
        else if (eng->src_arena != NULL)
        {
            (void)munmap(eng->src_arena, eng->src_arena_cap);
            eng->src_arena = NULL;
            eng->src = NULL;
        }
    }
    return ok;
}

BUSTER_WF_COLD __attribute__((unused))
static void wf_engine_destroy(WfEngine* eng)
{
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
    if (eng->src_arena != NULL)
    {
        (void)munmap(eng->src_arena, eng->src_arena_cap);
        eng->src_arena = NULL;
        eng->src = NULL;
        eng->src_mapped_len = 0u;
    }
    if (eng->inl_defs != NULL)
    {
        (void)munmap(eng->inl_defs, (size_t)eng->inl_def_cap * sizeof(WfDeferredInline));
        eng->inl_defs = NULL;
    }
    if (eng->inl_param_ids != NULL)
    {
        (void)munmap(eng->inl_param_ids, (size_t)eng->inl_param_cap * 2u * sizeof(uint32_t));
        eng->inl_param_ids = NULL;
        eng->inl_param_types = NULL;
    }
    if (eng->inl_data != NULL)
    {
        (void)munmap(eng->inl_data, (size_t)eng->inl_tok_cap * 6u);
        eng->inl_kind = NULL;
        eng->inl_len = NULL;
        eng->inl_data = NULL;
    }
    if (eng->hdr_pool != NULL)
    {
        (void)munmap(eng->hdr_pool, sizeof(WfHdrReplayPool));
        eng->hdr_pool = NULL;
    }
    wf_slab_destroy(&eng->slab);
    wf_slab_destroy(&eng->hot_slab);
}

BUSTER_WF_COLD
static uint64_t wf_predef_cfg_hash_cold(const WfEngine* eng)
{
    uint64_t h = UINT64_C(0xcbf29ce484222325) ^ (eng->pp_strict_ansi ? UINT64_C(1) : UINT64_C(0));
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
    WfPredefSnap* const snap = eng->predef_snap;
    if (snap == NULL) return;
    if (eng->ident_count + 1u >= BUSTER_WF_PSNAP_MAX_IDENTS ||
        eng->macro_count + 1u >= BUSTER_WF_PSNAP_MAX_MACROS ||
        eng->l2_dirty_count > BUSTER_WF_PSNAP_MAX_L2 ||
        eng->str_pool_used > BUSTER_WF_PSNAP_MAX_STR ||
        eng->pp_tok_used > BUSTER_WF_PSNAP_MAX_TOKS ||
        eng->pp_param_used > BUSTER_WF_PSNAP_MAX_PARAMS ||
        eng->i64_count > BUSTER_WF_PSNAP_MAX_LITS ||
        eng->f64_count > BUSTER_WF_PSNAP_MAX_LITS ||
        eng->struct_count != 1u || eng->arr_count != 1u)
    {
        return;
    }
    for (uint32_t m = 1u; m <= eng->macro_count; m += 1u)
    {
        if (eng->macros[m].mac_kind == WF_MAC_LAZY && eng->macros[m].tok_start < BUSTER_WF_VFS_ARENA_BASE)
        {
            return;
        }
    }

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

    const uint32_t nl2 = eng->l2_dirty_count;
    snap->l2_count = nl2;
    for (uint32_t i = 0u; i < nl2; i += 1u)
    {
        const uint16_t si = eng->l2_dirty_sets[i];
        snap->l2_set_idx[i] = si;
        snap->l2_sets[i] = eng->l2_idents[si];
    }
    memcpy(snap->t0_raw, eng->t0, sizeof(snap->t0_raw));
    memcpy(snap->str_pool, eng->str_pool, eng->str_pool_used);
    const uint32_t nid = eng->ident_count + 1u;
    memcpy(snap->ident_str_off, eng->ident_str_off, (size_t)nid * sizeof(uint32_t));
    memcpy(snap->ident_str_len, eng->ident_str_len, (size_t)nid * sizeof(uint16_t));
    memcpy(snap->binds, eng->binds, (size_t)nid * sizeof(WfBind));
    memcpy(snap->macros, eng->macros, (size_t)(eng->macro_count + 1u) * sizeof(WfMacro));
    memcpy(snap->macro_def_hash, eng->macro_def_hash, (size_t)(eng->macro_count + 1u) * sizeof(uint64_t));
    memcpy(snap->macro_of_ident, eng->macro_of_ident, (size_t)nid * sizeof(uint32_t));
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
        memcpy(snap->f64_is_f32, eng->f64_is_f32, eng->f64_count);
    }
    snap->struct1 = eng->structs[1];
    snap->arr1 = eng->arr_info[1];
    snap->valid = true;
}

// Fast warm reset between compilations (zero mmap/munmap, zero page faults!).
BUSTER_WF_COLD
static void wf_engine_reset_warm(WfEngine* eng)
{
    eng->warm_reset_count += 1u;
    eng->hdr_rec_active = false;
    eng->hdr_rec = NULL;
    eng->hdr_replay_var = NULL;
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

    if (use_snap)
    {
        memcpy(eng->t0, snap->t0_raw, sizeof(snap->t0_raw));
    }
    else
    {
        memset(eng->t0, 0, (size_t)BUSTER_WF_T0_SIZE * sizeof(uint64_t));
    }
    eng->t1_gen += 1u;
    if (__builtin_expect(eng->t1_gen == 0u, 0))
    {
        memset(eng->t1, 0, (size_t)BUSTER_WF_T1_SIZE * sizeof(WfT1Entry));
        memset(eng->t1_long, 0, (size_t)BUSTER_WF_T1L_SIZE * sizeof(WfT1LongEntry));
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
        memset(eng->l2_idents, 0, (size_t)BUSTER_WF_L2_SETS * sizeof(WfL2Set));
    }
    eng->l2_dirty_count = 0u;
    const uint32_t nclear = eng->ident_count + 1u;
    const size_t bit_words = (size_t)((nclear + 63u) >> 6) * sizeof(uint64_t);
    if (eng->has_macros)
    {
        memset(eng->is_macro_bits, 0, bit_words);
        memset(eng->macro_of_ident, 0, (size_t)nclear * sizeof(uint32_t));
    }
    if (eng->has_defines)
    {
        memset(eng->is_defined_bits, 0, bit_words);
        if (!use_snap) memset(eng->defined_bloom, 0, sizeof(eng->defined_bloom));
    }
    if (eng->struct_field_count != 0u || eng->memb_dirty_count != 0u)
    {
        memset(eng->member_l1, 0, (size_t)BUSTER_WF_MEMB_L1_SIZE * sizeof(WfMemberCache));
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
            memset(eng->members, 0, (size_t)BUSTER_WF_MEMB_SETS * sizeof(WfMemberSet));
        }
        eng->memb_dirty_count = 0u;
    }
    memset(eng->binds, 0, (size_t)nclear * sizeof(WfBind));
    memset(eng->ident_sym_idx, 0, (size_t)nclear * sizeof(uint32_t));
    memset(eng->ident_asm_off, 0, (size_t)nclear * sizeof(uint32_t));
    memset(eng->ident_ty_extra, 0, (size_t)nclear * sizeof(uint8_t));
    memset(eng->tag_struct_id, 0, (size_t)nclear * sizeof(uint32_t));

    eng->struct_field_count = 0u;
    eng->fn_sig_count = 0u;
    eng->pp_if_depth = 0u;
    eng->mop_count = 0u;
    eng->flush_gen = 0u;
    eng->expr_depth = 0u;
    eng->label_count = 0u;
    eng->patch_count = 0u;
    eng->fn_fixup_count = 0u;
    eng->label_data_fixup_count = 0u;
    eng->sym_alias_count = 0u;
    eng->decl_is_weak = false;
    eng->decl_is_inline = false;
    eng->decl_is_gnu_inline = false;
    eng->emitting_deferred = false;
    eng->decl_vec_size = 0u;
    eng->decl_attr_align = 0u;
    eng->decl_alias_target_id = 0u;
    eng->inl_def_count = 0u;
    eng->inl_param_used = 0u;
    eng->inl_tok_used = 0u;
    eng->vec_type_count = 0u;
    eng->pragma_pack = 0u;
    eng->pragma_pack_sp = 0u;
    eng->undo_count = 0u;
    if (eng->rodata_used != 0u) memset(eng->rodata, 0, eng->rodata_used);
    if (eng->data_used != 0u) memset(eng->data_sec, 0, eng->data_used);
    if (eng->tdata_used != 0u) memset(eng->tdata, 0, eng->tdata_used);
    eng->text_used = 0u;
    eng->rodata_used = 0u;
    eng->data_used = 0u;
    eng->bss_used = 0u;
    eng->tdata_used = 0u;
    eng->tbss_used = 0u;
    eng->decl_is_tls = false;
    eng->stream_init.active = false;
    eng->sym_count = 1u;
    eng->local_sym_count = 0u;
    eng->reloc_count = 0u;
    eng->data_reloc_count = 0u;
    eng->data_reloc_max_off = 0u;
    eng->elf_out_size = 0u;
    eng->lex_pos = 0u;
    eng->carry_brace = 0u;
    eng->carry_paren = 0u;
    eng->failed = false;
    eng->fail_reason = NULL;
    memset(&eng->stats, 0, sizeof(eng->stats));

    eng->pp_hs_used = 0u;
    eng->pp_macro_sp = 0u;
    eng->pp_counter = 0u;
    eng->inc_depth = 0u;
    eng->hdr_cache_count = 0u;
    eng->pp_deferred_macro = false;
    eng->pp_deferred_pos = 0u;
    eng->lex_stopped_at_dir = false;
    eng->cur_src_start = 0u;
    eng->cur_src_end = (uint32_t)eng->src_len;
    eng->inc_stack[0].line_off = 0u;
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
        WfL2Set* const l2 = eng->l2_idents;
        const uint32_t nl2 = snap->l2_count;
        for (uint32_t i = 0u; i < nl2; i += 1u)
        {
            const uint16_t si = snap->l2_set_idx[i];
            l2[si] = snap->l2_sets[i];
            eng->l2_dirty_sets[i] = si;
        }
        eng->l2_dirty_count = nl2;
        const uint32_t nid = snap->ident_count + 1u;
        const size_t sbw = (size_t)((nid + 63u) >> 6) * sizeof(uint64_t);
        memcpy(eng->str_pool, snap->str_pool, snap->str_pool_used);
        memcpy(eng->ident_str_off, snap->ident_str_off, (size_t)nid * sizeof(uint32_t));
        memcpy(eng->ident_str_len, snap->ident_str_len, (size_t)nid * sizeof(uint16_t));
        memcpy(eng->binds, snap->binds, (size_t)nid * sizeof(WfBind));
        memcpy(eng->macros, snap->macros, (size_t)(snap->macro_count + 1u) * sizeof(WfMacro));
        memcpy(eng->macro_def_hash, snap->macro_def_hash, (size_t)(snap->macro_count + 1u) * sizeof(uint64_t));
        memcpy(eng->macro_of_ident, snap->macro_of_ident, (size_t)nid * sizeof(uint32_t));
        memcpy(eng->is_macro_bits, snap->is_macro_bits, sbw);
        memcpy(eng->is_defined_bits, snap->is_defined_bits, sbw);
        memcpy(eng->defined_bloom, snap->defined_bloom, sizeof(snap->defined_bloom));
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
            memcpy(eng->f64_is_f32, snap->f64_is_f32, snap->f64_count);
        }
        eng->ident_count = snap->ident_count;
        eng->str_pool_used = snap->str_pool_used;
        eng->macro_count = snap->macro_count;
        eng->pp_tok_used = snap->pp_tok_used;
        eng->pp_param_used = snap->pp_param_used;
        eng->i64_count = snap->i64_count;
        eng->f64_count = snap->f64_count;
        eng->pp_macro_gen = snap->pp_macro_gen;
        eng->main_ident_id = snap->main_ident_id;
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
    eng->pp_dep_capture_cnt = 0u;
    eng->pp_dep_capture_on = 0u;
}

static void wf_unmap_source(WfEngine* eng)
{
    if (eng->src_mapped_len != 0u && eng->src_arena != NULL)
    {
        (void)mmap(eng->src_arena, eng->src_mapped_len, PROT_READ | PROT_WRITE,
                   MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED | MAP_NORESERVE, -1, 0);
        eng->src_mapped_len = 0u;
    }
    eng->src = eng->src_arena;
}

#ifndef BUSTER_WF_USE_MMAP
#define BUSTER_WF_USE_MMAP 2
#endif

BUSTER_WF_COLD
static bool wf_read_source_into_slab(WfEngine* eng, const char* path)
{
    bool ok = false;
    if (eng->src_arena == NULL) return false;
    wf_unmap_source(eng);
    const int fd = open(path, O_RDONLY);
    if (fd >= 0)
    {
        struct stat st;
        if (fstat(fd, &st) == 0 && st.st_size >= 0)
        {
            const uint64_t sz = (uint64_t)st.st_size;
            const uint64_t map_len = (sz + 4095u) & ~UINT64_C(4095);
            if (map_len + 8192u <= (uint64_t)BUSTER_WF_VFS_ARENA_BASE)
            {
#if BUSTER_WF_USE_MMAP != 0
                if (sz >= 65536u)
                {
                    const int mflags = MAP_PRIVATE | MAP_FIXED
#if BUSTER_WF_USE_MMAP == 2
                                       | MAP_POPULATE
#endif
                        ;
                    void* const m = mmap(eng->src_arena, sz, PROT_READ, mflags, fd, 0);
                    if (m != MAP_FAILED)
                    {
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
                    uint64_t got = 0u;
                    ok = true;
                    while (got < sz)
                    {
                        const ssize_t r = read(fd, eng->src_arena + got, (size_t)(sz - got));
                        if (r <= 0)
                        {
                            ok = false;
                            break;
                        }
                        got += (uint64_t)r;
                    }
                    if (ok)
                    {
                        memset(eng->src_arena + sz, 0, BUSTER_WF_SRC_PAD);
                        eng->src = eng->src_arena;
                        eng->src_len = sz;
                        eng->src_mapped_len = 0u;
                        eng->src_arena_used = (uint32_t)(map_len + 4096u);
                    }
                }
                if (ok)
                {
                    eng->cur_src_start = 0u;
                    eng->cur_src_end = (uint32_t)sz;
                    eng->inc_depth = 0u;
                    const uint32_t plen = (uint32_t)strlen(path);
                    const uint32_t poff = wf_src_arena_copy_str_cold(eng, (const uint8_t*)path, plen);
                    WfIncFrame* const f0 = &eng->inc_stack[0];
                    memset(f0, 0, sizeof(*f0));
                    f0->src_start = 0u;
                    f0->src_end = (uint32_t)sz;
                    f0->saved_pos = 0u;
                    f0->line_off = 0u;
                    f0->line_num = 1;
                    f0->dir_idx = UINT32_MAX;
                    f0->file_path_off = poff;
                    f0->file_path_len = plen;
                    f0->virt_file_off = poff;
                    f0->virt_file_len = plen;
                    f0->if_depth_base = 0u;
                    f0->hdr_idx = -1;
                }
            }
        }
        (void)close(fd);
    }
    if (!ok && eng->fail_reason == NULL)
    {
        eng->fail_reason = "cannot open or read source file";
    }
    return ok;
}

BUSTER_WF_COLD
static bool wf_write_elf_file(const WfEngine* eng, const char* out_path)
{
    bool ok = false;
    const int fd = open(out_path, O_WRONLY | O_CREAT, 0644);
    if (fd >= 0)
    {
        uint32_t sent = 0u;
        ok = true;
        while (sent < eng->elf_out_size)
        {
            const ssize_t w = write(fd, eng->elf_out + sent, (size_t)(eng->elf_out_size - sent));
            if (w <= 0)
            {
                ok = false;
                break;
            }
            sent += (uint32_t)w;
        }
        if (ok && ftruncate(fd, (off_t)eng->elf_out_size) != 0)
        {
            ok = false;
        }
        if (close(fd) != 0)
        {
            ok = false;
        }
    }
    return ok;
}

BUSTER_WF_COLD
static void wf_prepare_unit_cold(WfEngine* eng)
{
    {
        uint64_t vh = UINT64_C(0xcbf29ce484222325) ^ (uint64_t)eng->inc_dir_count;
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
        if (vh != eng->vfs_inc_hash)
        {
            eng->vfs_count = 0u;
            eng->vfs_used = 0u;
            memset(eng->vfs_ht, 0, (size_t)BUSTER_WF_VFS_HT_SIZE * sizeof(uint16_t));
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
    if (!eng->pp_predefs_seeded)
    {
        wf_pp_seed_predefines_cold(eng);
        eng->pp_predefs_seeded = true;
        if (eng->warm_reset_count >= 1u && eng->predef_snap != NULL && !eng->predef_snap->valid)
        {
            wf_predef_snap_capture_cold(eng, wf_predef_cfg_hash_cold(eng));
        }
    }
    eng->lex_pos = (uint64_t)eng->cur_src_start;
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
    eng->tile->dyn_line_count = 0u;
    for (int32_t ci = (int32_t)eng->cli_include_count - 1; ci >= 0; ci -= 1)
    {
        char resolved[1024];
        uint32_t dir_idx = 0u;
        if (wf_pp_resolve_include_cold(eng, eng->cli_includes[ci], false, false, resolved, (uint32_t)sizeof(resolved), &dir_idx))
        {
            eng->lex_pos = wf_pp_push_file_by_path_cold(eng, resolved, dir_idx, eng->lex_pos);
        }
    }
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
        tile->kind[fill] = t.kind;
        tile->tok_len[fill] = t.len;
        tile->data[fill] = t.data;
        if (t.kind == WF_TOK_FLOAT) tile->saw_float = true;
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
__attribute__((unused))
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
        if (eng->lex_pos >= (uint64_t)eng->cur_src_end && eng->inc_depth == 0u) break;

        const uint32_t prev_fill = fill;
        const uint64_t t0 = timed ? wf_now_ns() : 0u;
        const uint32_t n = wf_lex_tile(eng, fill, 22528u);
        const uint64_t t1 = timed ? wf_now_ns() : 0u;
        if (timed) eng->stats.lex_ns += t1 - t0;
        if (__builtin_expect(eng->hdr_replay_var != NULL, 0))
        {
            const WfHdrVariant* const rv = eng->hdr_replay_var;
            eng->hdr_replay_var = NULL;
            const uint64_t tr0 = timed ? wf_now_ns() : 0u;
            fill = wf_hdr_apply_replay_cold(eng, rv, fill);
            const uint64_t tr1 = timed ? wf_now_ns() : 0u;
            if (timed) eng->stats.pp_ns += tr1 - tr0;
            if (fill > 0u)
            {
                eng->tile->count = fill;
                wf_structure_tile(eng);
                if (timed) eng->stats.struct_ns += wf_now_ns() - tr1;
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
            if (timed) eng->stats.intern_ns += t2 - t1;
            const bool chunk_eof = (eng->lex_pos >= (uint64_t)eng->cur_src_end && eng->inc_depth == 0u);
            fill = wf_pp_expand_tile(eng, pending_exp, chunk_eof);
            const uint64_t t2b = timed ? wf_now_ns() : 0u;
            if (timed) eng->stats.pp_ns += t2b - t2;
            if (__builtin_expect(eng->hdr_rec_active, 0))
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
                if (timed) eng->stats.struct_ns += t3 - t2b;
                fill = 0u;
                pending_exp = 0u;
                eng->tile->dyn_line_count = 0u;
            }
        }
    }
    return !eng->failed;
}

// Run the full end-to-end Stages 1-5 pipeline from eng->src into eng->elf_out!
static bool wf_compile_memory(WfEngine* eng, bool timed)
{
    wf_prepare_unit_cold(eng);
    uint32_t fill = 0u;
    uint32_t pending_exp = 0u;
    const uint32_t base_target = 24576u;
    uint32_t cur_target = base_target;
    const uint32_t defer_cap = BUSTER_WF_TILE_MAX - 4096u;

    while (!eng->failed)
    {
        if (fill == 0u) eng->tile->saw_float = false;
        // Phase A: Fill tile up to cur_target expanded tokens (draining pp_spill first and stepping cleanly across directives/#include!).
        while (!eng->failed)
        {
            if (eng->pp_spill_head < eng->pp_spill_tail)
            {
                const uint32_t cap = eng->pp_deferred_macro ? defer_cap : cur_target;
                if (fill >= cap) break;
                fill = wf_drain_pp_spill(eng, fill, cap, &pending_exp);
                if (eng->pp_spill_head < eng->pp_spill_tail) break;
            }
            while (eng->lex_pos >= (uint64_t)eng->cur_src_end && eng->inc_depth > 0u)
            {
                (void)wf_pp_pop_include_cold(eng);
            }
            const bool at_eof = (eng->lex_pos >= (uint64_t)eng->cur_src_end && eng->inc_depth == 0u);
            if (at_eof) break;
            if (!eng->pp_deferred_macro && fill >= cur_target) break;
            if (fill >= defer_cap) break;

            const uint32_t prev_fill = fill;
            const uint32_t lex_cap = eng->pp_deferred_macro ? defer_cap : cur_target;
            const uint64_t t0 = timed ? wf_now_ns() : 0u;
            const uint32_t n = wf_lex_tile(eng, fill, lex_cap);
            const uint64_t t1 = timed ? wf_now_ns() : 0u;
            if (timed) eng->stats.lex_ns += t1 - t0;

            if (__builtin_expect(eng->hdr_replay_var != NULL, 0))
            {
                const WfHdrVariant* const rv = eng->hdr_replay_var;
                eng->hdr_replay_var = NULL;
                const uint64_t tr0 = timed ? wf_now_ns() : 0u;
                fill = wf_hdr_apply_replay_cold(eng, rv, fill);
                if (timed) eng->stats.pp_ns += wf_now_ns() - tr0;
                pending_exp = fill;
                eng->tile->dyn_line_count = 0u;
                continue;
            }

            if (n > fill)
            {
                wf_intern_tile(eng, fill);
                const uint64_t t2 = timed ? wf_now_ns() : 0u;
                if (timed) eng->stats.intern_ns += t2 - t1;

                const bool chunk_eof = (eng->lex_pos >= (uint64_t)eng->cur_src_end && eng->inc_depth == 0u);
                fill = wf_pp_expand_tile(eng, pending_exp, chunk_eof);
                const uint64_t t2b = timed ? wf_now_ns() : 0u;
                if (timed) eng->stats.pp_ns += t2b - t2;

                if (__builtin_expect(eng->hdr_rec_active, 0))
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
            else if (eng->lex_stopped_at_dir)
            {
                break;
            }
        }

        if (eng->failed) break;

        while (eng->lex_pos >= (uint64_t)eng->cur_src_end && eng->inc_depth > 0u)
        {
            (void)wf_pp_pop_include_cold(eng);
        }
        const bool true_eof = (eng->pp_spill_head == eng->pp_spill_tail) &&
                              (eng->lex_pos >= (uint64_t)eng->cur_src_end && eng->inc_depth == 0u);

        if (true_eof && eng->pp_deferred_macro && pending_exp < fill)
        {
            const uint64_t t0 = timed ? wf_now_ns() : 0u;
            eng->tile->count = fill;
            fill = wf_pp_expand_tile(eng, pending_exp, true);
            if (timed) eng->stats.pp_ns += wf_now_ns() - t0;
            pending_exp = fill;
            eng->tile->dyn_line_count = 0u;
        }

        if (fill == 0u)
        {
            if (true_eof) break;
            continue;
        }

        WfTile* const tile = eng->tile;
        const bool has_defer = eng->pp_deferred_macro && eng->pp_deferred_pos < fill;
        const uint32_t lower_end = has_defer ? eng->pp_deferred_pos : fill;
        const uint32_t defer_n = fill - lower_end;
        if (lower_end == 0u)
        {
            if (true_eof) break;
            eng->failed = true;
            eng->fail_reason = "deferred macro invocation exceeds tile capacity";
            break;
        }

        // Preserve any deferred unclosed macro tail before zero-padding tile->kind[lower_end..]!
        if (__builtin_expect(defer_n > 0u, 0))
        {
            for (uint32_t di = 0u; di < defer_n; di += 1u)
            {
                eng->pp_work_out[di].kind = tile->kind[lower_end + di];
                eng->pp_work_out[di].len = tile->tok_len[lower_end + di];
                eng->pp_work_out[di].data = tile->data[lower_end + di];
            }
        }

        const uint64_t t2 = timed ? wf_now_ns() : 0u;
        tile->count = lower_end;
        memset(tile->kind + lower_end, 0, BUSTER_WF_TILE_PAD);
        eng->carry_brace = 0u;
        eng->carry_paren = 0u;
        wf_structure_tile(eng);
        const uint64_t t3 = timed ? wf_now_ns() : 0u;
        const uint32_t consumed = wf_lower_tile(eng, true_eof && !has_defer);
        const uint64_t t4 = timed ? wf_now_ns() : 0u;

        if (timed)
        {
            eng->stats.struct_ns += t3 - t2;
            eng->stats.lower_ns += t4 - t3;
        }

        if (consumed < lower_end || (defer_n > 0u && !true_eof))
        {
            if (consumed == 0u)
            {
                if (true_eof) break;
                if (fill < defer_cap)
                {
                    // Giant top-level item (e.g. sqlite3VdbeExec): restore deferred tail and grow cur_target!
                    for (uint32_t di = 0u; di < defer_n; di += 1u)
                    {
                        tile->kind[lower_end + di] = eng->pp_work_out[di].kind;
                        tile->tok_len[lower_end + di] = eng->pp_work_out[di].len;
                        tile->data[lower_end + di] = eng->pp_work_out[di].data;
                    }
                    cur_target = (fill + 16384u < defer_cap) ? (fill + 16384u) : defer_cap;
                    continue;
                }
                eng->failed = true;
                eng->fail_reason = "top-level item exceeds tile capacity";
                break;
            }
            cur_target = base_target;
            // Zero-rewind L1D carry-forward: every source byte is lexed & interned exactly once!
            const uint32_t rem_lower = lower_end - consumed;
            if (rem_lower > 0u)
            {
                memmove(tile->kind, tile->kind + consumed, rem_lower);
                memmove(tile->tok_len, tile->tok_len + consumed, rem_lower);
                memmove(tile->data, tile->data + consumed, (size_t)rem_lower * sizeof(uint32_t));
            }
            for (uint32_t di = 0u; di < defer_n; di += 1u)
            {
                tile->kind[rem_lower + di] = eng->pp_work_out[di].kind;
                tile->tok_len[rem_lower + di] = eng->pp_work_out[di].len;
                tile->data[rem_lower + di] = eng->pp_work_out[di].data;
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
        }
    }

    if (!eng->failed && eng->inl_def_count > 0u)
    {
        const uint64_t ti0 = timed ? wf_now_ns() : 0u;
        wf_emit_referenced_inlines_cold(eng);
        if (timed) eng->stats.lower_ns += wf_now_ns() - ti0;
    }

    const uint64_t te0 = timed ? wf_now_ns() : 0u;
    const bool built = !eng->failed && wf_build_elf(eng);
    const uint64_t te1 = timed ? wf_now_ns() : 0u;
    if (timed)
    {
        eng->stats.elf_write_ns += te1 - te0;
    }
    return built;
}

#endif
