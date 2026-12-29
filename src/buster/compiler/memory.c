// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The engine's memory: its tables, how large each starts for an input and where it lies, and how it grows.
//
// A table is one or more columns with the same capacity. BUSTER_WF_TABLES has those that the engine keeps the capacity of, and says
// how they grow. BUSTER_WF_COLUMNS has every column in the order in which they are allocated. wf_plan_caps says how large a table starts
// under each plan (wf_plan_of chooses one by the input), and wf_plan_regions where a column lies, by its class.
//
// wf_grow_cold makes a table larger, wf_engine_init_ex allocates them all.
#pragma once

// NAME, the fields with its capacity and with how many entries are in use, whether these are numbered from 1 on, the entries behind the
// capacity that a vector store may reach, how many doublings a step has, and the least and the most that it grows to. A table whose
// most is 0 has the room that it starts with.
#define BUSTER_WF_TABLES(X)                                                                          \
    X(IDENT, ident_cap, ident_count, 1u, 0u, 1u, 0u, BUSTER_WF_MAX_IDENTS)                           \
    X(IDENT_WORD, ident_word_cap, ident_word_cap, 0u, 0u, 1u, 0u, BUSTER_WF_MAX_IDENTS / 64u)        \
    X(MACRO, macro_cap, macro_count, 1u, 0u, 1u, 16384u, BUSTER_WF_MAX_MACROS)                       \
    X(STR_POOL, str_pool_cap, str_pool_used, 0u, 0u, 1u, 512u << 10, BUSTER_WF_STR_POOL_MOST)        \
    X(RELOC, reloc_cap, reloc_count, 0u, 16u, 1u, 0u, BUSTER_WF_MAX_RELOCS)                          \
    X(DATA_RELOC, data_reloc_cap, data_reloc_count, 0u, 0u, 1u, 256u, BUSTER_WF_MAX_DATA_RELOCS)     \
    X(PATCH, patch_cap, patch_count, 0u, 16u, 2u, 32768u, BUSTER_WF_MAX_PATCHES)                     \
    X(SYM, sym_cap, sym_count, 0u, 0u, 2u, 16384u, BUSTER_WF_MAX_SYMS)                               \
    X(FN_SIG, fn_sig_cap, fn_sig_count, 1u, 0u, 1u, 0u, BUSTER_WF_MAX_FN_SIGS)                       \
    X(LAZY_PROTO, lazy_proto_cap, lazy_proto_count, 1u, 0u, 1u, BUSTER_WF_MAX_FN_SIGS, BUSTER_WF_MAX_FN_SIGS) \
    X(STRUCT, struct_cap, struct_count, 1u, 0u, 1u, 0u, BUSTER_WF_MAX_STRUCTS)                       \
    X(STRUCT_FIELD, struct_field_cap, struct_field_count, 1u, 0u, 1u, 0u, 65536u)                    \
    X(PP_TOK, pp_tok_cap, pp_tok_used, 0u, 64u, 1u, 0u, 1048576u)                                    \
    X(LAZY_TOK, lazy_tok_cap, lazy_tok_used, 0u, 64u, 1u, 0u, 524288u)                               \
    X(PP_TMPL, pp_tmpl_cap, pp_tmpl_used, 0u, 0u, 2u, 4096u, 16384u)                                 \
    X(PP_BC, pp_bc_cap, pp_bc_used, 0u, 0u, 2u, 16384u, 131072u)                                     \
    X(PP_PLAN_DEP, pp_plan_dep_cap, pp_plan_dep_used, 0u, 0u, 2u, 16384u, 131072u)                   \
    X(LABEL_OFF, label_off_cap, label_off_cap, 0u, 1u, 1u, 0u, BUSTER_WF_LABEL_OFF_CAP)              \
    X(I64, i64_cap, i64_count, 0u, 0u, 1u, 0u, BUSTER_WF_MAX_I64_POOL)                               \
    X(F64, f64_cap, f64_count, 0u, 0u, 1u, 0u, BUSTER_WF_MAX_F64_POOL)                               \
    X(ARRAY, arr_cap, arr_count, 1u, 0u, 1u, 0u, BUSTER_WF_MAX_ARRAYS)                               \
    X(SWITCH_CASE, switch_case_cap, switch_case_count, 0u, 0u, 1u, 0u, BUSTER_WF_MAX_SWITCH_CASES)   \
    X(ENUM_CONST, enum_const_cap, enum_const_count, 0u, 0u, 1u, 0u, BUSTER_WF_MAX_ENUM_POOL)         \
    X(QFN, qfn_cap, qfn_count, 0u, 0u, 1u, 0u, BUSTER_WF_MAX_QFN)                                    \
    X(QFN_PARAM, qfn_param_cap, qfn_pused, 0u, 0u, 1u, 0u, BUSTER_WF_MAX_QFN_PARAMS)                 \
    X(VFS, vfs_cap, vfs_count, 0u, 0u, 1u, 0u, BUSTER_WF_MAX_VFS_HDRS)                               \
    X(HDR, hdr_cap, hdr_cache_count, 0u, 0u, 1u, 0u, BUSTER_WF_MAX_HDR_CACHE)                         \
    X(LINK_LOG, link_log_cap, link_log_count, 0u, 0u, 1u, 0u, BUSTER_WF_LINK_LOG_CAP)                \
    X(CONST_OBJECT, const_object_cap, const_object_count, 0u, 0u, 1u, 0u, BUSTER_WF_MAX_CONST_OBJECTS) \
    X(FN_SIG_EXT, fn_sig_ext_cap, fn_sig_ext_used, 0u, 0u, 1u, 0u, BUSTER_WF_FN_SIG_EXT_CAP)         \
    X(SAVED_BIND, saved_bind_cap, saved_bind_count, 0u, 0u, 1u, 0u, 16u * BUSTER_WF_MAX_UNDO)        \
    X(INL_DEF, inl_def_cap, inl_def_count, 0u, 0u, 2u, 16384u, 65536u)                               \
    X(INL_TOK, inl_tok_cap, inl_tok_used, 0u, 0u, 1u, 524288u, 4194304u)                             \
    X(INL_PARAM, inl_param_cap, inl_param_used, 0u, 0u, 0u, 0u, 0u)                                  \
    X(PP_PARAM, pp_param_cap, pp_param_used, 0u, 0u, 0u, 0u, 0u)                                     \
    X(PP_FLAT_DEP, pp_flat_dep_cap, pp_flat_dep_used, 0u, 0u, 0u, 0u, 0u)                            \
    X(PP_WORK, pp_work_cap, pp_work_cap, 0u, 0u, 0u, 0u, 0u)                                         \
    X(PP_SPILL, pp_spill_cap, pp_spill_tail, 0u, 0u, 0u, 0u, 0u)                                     \
    X(DATA, data_cap, data_used, 0u, 0u, 0u, 0u, 0u)                                                 \
    X(RODATA, rodata_cap, rodata_used, 0u, 0u, 0u, 0u, 0u)                                           \
    X(TDATA, tdata_cap, tdata_used, 0u, 0u, 0u, 0u, 0u)                                              \
    X(RAW_BYTES, raw_bytes_cap, raw_bytes_count, 0u, 0u, 0u, 0u, 0u)                                 \
    X(RAW_BYTE_BUF, raw_byte_buf_cap, raw_byte_buf_used, 0u, 0u, 0u, 0u, 0u)                         \
    X(ELF_WINDOW, elf_window_cap, elf_window_cap, 0u, 0u, 0u, 0u, 0u)                                \
    X(ELF_OUT, elf_out_cap, elf_out_size, 0u, 0u, 0u, 0u, 0u)

// The capacity of these isn't kept, or is kept in another form.
#define BUSTER_WF_FIXED_TABLES(X) \
    X(LATE) \
    X(LATE_ROWS) \
    X(T1S) \
    X(T1) \
    X(T1_LONG) \
    X(L2) \
    X(MEMBER_L1) \
    X(MEMBERS) \
    X(VFS_HT) \
    X(PP_HS) \
    X(HDR_HT) \
    X(CUR_DIR) \
    X(ARRAY_HT) \
    X(TMPL_BUF) \
    X(TILE) \
    X(TILE_RAW) \
    X(TILE_BLOCK) \
    X(SLICES) \
    X(SYM_DIRTY) \
    X(TAG_DIRTY) \
    X(FS_DIRTY) \
    X(PREDEF_SNAP) \
    X(TYPES) \
    X(CONSTANTS) \
    X(RO_STR)

// The bytes of the last string pool, behind which the pipe writes labels down from the top of 8 MiB.
#define BUSTER_WF_STR_POOL_MOST (7u << 20)
#define BUSTER_WF_STR_POOL_LABELS (1u << 20)

#define BUSTER_WF_ELF_OUT_BYTES (64u << 20)
#define BUSTER_WF_TEXT_MOST (24u << 20)
#define BUSTER_WF_RODATA_BYTES (8u << 20)
#define BUSTER_WF_ELF_SOME_BYTES (1u << 20) // a larger object of a unit compiled alone gets BUSTER_WF_ELF_OUT_BYTES
// The second data buffer of the tile, for the raw tokens: it starts 192 bytes behind the start of this.
#define BUSTER_WF_TILE_RAW_BYTES ((BUSTER_WF_TILE_MAX + BUSTER_WF_TILE_PAD) * 4u + 704u)
#define BUSTER_WF_TILE_RAW_SKEW 192u

#define BUSTER_WF_MAX_SWITCH_CASES 2048u
#define BUSTER_WF_PP_SPILL_CAP 262144u // what a tile with room for everything can leave over
#define BUSTER_WF_SAVED_BINDS (BUSTER_WF_MAX_UNDO + BUSTER_WF_MAX_TAG_UNDO)
// How many tokens the columns of a unit compiled alone start with room for, by its plan: a multiple of 512. One with headers has them
// all from the start. And the cache lines that TOKENS of them take (wf_tile_move).
#define BUSTER_WF_TILE_SMALL 512u
#define BUSTER_WF_TILE_MEDIUM 32768u
#define BUSTER_WF_TILE_BLOCK(tokens) ((2u * ((tokens) / 8u + 64u) + 7u * ((tokens) + BUSTER_WF_TILE_SLACK)) / 64u)

typedef enum WfTableId
{
#define BUSTER_WF_X(name, cap, used, from1, slack, shift, least, most) WF_TABLE_##name,
    BUSTER_WF_TABLES(BUSTER_WF_X)
#undef BUSTER_WF_X
    WF_TABLE_KEPT,
    WF_TABLE_BEFORE_FIXED = WF_TABLE_KEPT - 1,
#define BUSTER_WF_X(name) WF_TABLE_##name,
    BUSTER_WF_FIXED_TABLES(BUSTER_WF_X)
#undef BUSTER_WF_X
    WF_TABLE_COUNT,
} WfTableId;

typedef struct WfTable WfTable;
struct WfTable
{
    uint32_t least;
    uint32_t most;
    uint16_t cap;  // the field's place in the engine, in fours
    uint16_t used; // likewise
    uint8_t from1;
    uint8_t slack;
    uint8_t shift;
};

static const WfTable wf_tables[WF_TABLE_KEPT] = {
#define BUSTER_WF_X(name, cap_field, used_field, from1_, slack_, shift_, least_, most_) \
    [WF_TABLE_##name] = {                                                               \
        .least = (least_),                                                              \
        .most = (most_),                                                                \
        .cap = (uint16_t)(offsetof(WfEngine, cap_field) / 4u),                          \
        .used = (uint16_t)(offsetof(WfEngine, used_field) / 4u),                        \
        .from1 = (from1_),                                                              \
        .slack = (slack_),                                                              \
        .shift = (shift_),                                                              \
    },
    BUSTER_WF_TABLES(BUSTER_WF_X)
#undef BUSTER_WF_X
};
#define BUSTER_WF_X(name, cap_field, used_field, from1_, slack_, shift_, least_, most_)                                       \
    _Static_assert(offsetof(WfEngine, cap_field) < 262144u && offsetof(WfEngine, used_field) < 262144u &&                     \
                       sizeof(((WfEngine*)0)->cap_field) == 4u && sizeof(((WfEngine*)0)->used_field) == 4u, #name " fields"); \
    _Static_assert((slack_) < 256u, #name " slack");
BUSTER_WF_TABLES(BUSTER_WF_X)
#undef BUSTER_WF_X

// Where a column can lie.
typedef enum WfRegion : uint8_t
{
    WF_REGION_SLAB,   // 4 KiB pages that are there once they are touched
    WF_REGION_SHARED, // the memory behind the source text, which a unit compiled alone and a batch share with their headers
    WF_REGION_HOT,
    WF_REGION_WORK,
    WF_REGION_DENSE,
    WF_REGION_COUNT,
} WfRegion;

// What decides where a column lies.
typedef enum WfClass : uint8_t
{
    WF_CLASS_SLAB,
    WF_CLASS_HOT,
    WF_CLASS_AUX,
    WF_CLASS_L2,
    WF_CLASS_T1_LONG,
    WF_CLASS_HDR,
    WF_CLASS_ARRAY,
    WF_CLASS_TILE,
    WF_CLASS_TABLE,
    WF_CLASS_QFN,
    WF_CLASS_DIRTY,
    WF_CLASS_DENSE,
    WF_CLASS_RAW_BYTES,
    WF_CLASS_VFS,
    WF_CLASS_SNAP,
    WF_CLASS_COUNT,
} WfClass;

typedef enum WfPlan
{
    WF_PLAN_SMALL,        // one file without an #include
    WF_PLAN_MEDIUM,       // one file with headers
    WF_PLAN_PLAIN,
    WF_PLAN_LARGE,        // one file from 64 KiB on
    WF_PLAN_LARGE_4M,
    WF_PLAN_UNITY,
    WF_PLAN_BATCH,
    WF_PLAN_COUNT,
} WfPlan;

// TABLE, the engine's field, its element's bytes, the class and log2 of the alignment. In the order of the allocations.
#define BUSTER_WF_COLUMNS(X)                                                     \
    X(T1S, t1s_sets, sizeof(WfT1Set8), HOT, 6)                                   \
    X(T1, t1_sets, sizeof(WfT1Set), HOT, 6)                                      \
    X(MEMBER_L1, member_l1, sizeof(WfMemberCache), AUX, 6)                       \
    X(L2, l2_idents, sizeof(WfL2Set), L2, 6)                                     \
    X(MEMBERS, members, sizeof(WfMemberSet), AUX, 6)                             \
    X(VFS_HT, vfs_ht, sizeof(uint16_t), AUX, 6)                                  \
    X(LABEL_OFF, label_off, sizeof(uint32_t), AUX, 6)                            \
    X(T1_LONG, t1_long, sizeof(WfT1LongEntry), T1_LONG, 6)                       \
    X(HDR, hdr_cache, sizeof(WfHdrCacheEntry), HDR, 6)                           \
    X(HDR_HT, hdr_ino_ht, sizeof(uint16_t), HDR, 6)                              \
    X(HDR, hdr_ino_slots, sizeof(uint16_t), HDR, 6)                              \
    X(HDR_HT, hdr_ang_ht, sizeof(uint16_t), HDR, 6)                              \
    X(HDR, hdr_ang_slots, sizeof(uint16_t), HDR, 6)                              \
    X(VFS_HT, vfs_ino_ht, sizeof(uint16_t), HDR, 6)                              \
    X(CUR_DIR, cur_dir_blooms, sizeof(WfCurDirBloom), HDR, 6)                    \
    X(CUR_DIR, cur_dir_paths, BUSTER_WF_CUR_DIR_PATH_MAX, HDR, 6)                \
    X(SWITCH_CASE, switch_cases, sizeof(WfSwitchCase), HDR, 6)                   \
    X(ARRAY, arr_info, sizeof(WfArrayInfo), ARRAY, 6)                            \
    X(ARRAY_HT, arr_ht, sizeof(uint16_t), ARRAY, 6)                              \
    X(ARRAY, arr_ht_slots, sizeof(uint16_t), ARRAY, 6)                           \
    X(IDENT_WORD, pp_plan_dep_bits, sizeof(uint64_t), ARRAY, 6)                  \
    X(TMPL_BUF, pp_tmpl_buf, sizeof(WfFlatSoA), ARRAY, 6)                        \
    X(TILE, tile_memory, 64u, TILE, 6)                                               \
    X(FN_SIG, fn_sigs, sizeof(WfFnSig), TABLE, 6)                                \
    X(QFN, qfn, sizeof(WfFnJob), QFN, 6)                                         \
    X(QFN_PARAM, qfn_pids, sizeof(uint32_t), QFN, 6)                             \
    X(QFN_PARAM, qfn_ptys, sizeof(uint32_t), QFN, 6)                             \
    X(STRUCT, structs, sizeof(WfStructInfo), TABLE, 6)                           \
    X(F64, f64_pool, sizeof(uint64_t), SLAB, 6)                                  \
    X(F64, f64_src, sizeof(uint64_t), SLAB, 6)                                   \
    X(F64, f64_kind, sizeof(uint8_t), SLAB, 6)                                   \
    X(PATCH, patches, sizeof(WfBranchPatch), TABLE, 6)                           \
    X(SYM, syms, sizeof(WfObjSym), TABLE, 6)                                     \
    X(SYM, sym_remap, sizeof(uint32_t), TABLE, 6)                                \
    X(STRUCT_FIELD, struct_fields, sizeof(WfStructField), TABLE, 6)              \
    X(I64, i64_pool, sizeof(uint64_t), SLAB, 6)                                  \
    X(I64, i64_src, sizeof(uint64_t), SLAB, 6)                                   \
    X(I64, i64_type, sizeof(uint32_t), SLAB, 6)                                  \
    X(I64, i64_is_ll, sizeof(uint8_t), SLAB, 6)                                  \
    X(STR_POOL, str_pool, 1u, TABLE, 6)                                          \
    X(PP_TOK, pp_tok_kind, sizeof(uint8_t), TABLE, 6)                            \
    X(PP_TOK, pp_tok_len, sizeof(uint8_t), TABLE, 6)                             \
    X(PP_TOK, pp_tok_flags, sizeof(uint8_t), TABLE, 6)                           \
    X(PP_TOK, pp_tok_data, sizeof(uint32_t), TABLE, 6)                           \
    X(PP_PARAM, pp_param_ids, sizeof(uint32_t), SLAB, 6)                         \
    X(PP_HS, pp_hs_memory, sizeof(uint32_t), SLAB, 6)                            \
    X(PP_FLAT_DEP, pp_flat_deps, sizeof(uint32_t), SLAB, 6)                      \
    X(PP_PLAN_DEP, pp_plan_deps, sizeof(WfPlanDep), QFN, 6)                      \
    X(PP_TMPL, pp_tmpls, sizeof(WfPpTmpl), QFN, 6)                               \
    X(PP_BC, pp_bc, sizeof(uint32_t), QFN, 6)                                    \
    X(PP_WORK, pp_work_in, sizeof(WfPpTok), SLAB, 6)                             \
    X(PP_WORK, pp_work_out, sizeof(WfPpTok), SLAB, 6)                            \
    X(PP_SPILL, pp_spill, sizeof(WfPpTok), SLAB, 6)                              \
    X(TILE_RAW, tile_raw, 64u, SLAB, 6)                                          \
    X(DATA, data_sec, 1u, SLAB, 21)                                              \
    X(RAW_BYTES, raw_bytes, sizeof(WfRawBytes), RAW_BYTES, 6)                    \
    X(RAW_BYTE_BUF, raw_byte_buf, 1u, SLAB, 21)                                  \
    X(STRUCT, lazy_structs, sizeof(WfLazyStruct), TABLE, 6)                      \
    X(LAZY_PROTO, lazy_protos, sizeof(WfLazyProto), TABLE, 6)                    \
    X(LAZY_TOK, lazy_tok_k, sizeof(uint8_t), TABLE, 6)                           \
    X(LAZY_TOK, lazy_tok_d, sizeof(uint32_t), TABLE, 6)                          \
    X(TILE, lazy_tile_memory, 64u, SLAB, 12)                                       \
    X(SAVED_BIND, saved_binds, sizeof(WfBind), SLAB, 6)                          \
    X(LINK_LOG, link_log, sizeof(uint32_t), SLAB, 6)                             \
    X(IDENT, ident_link, sizeof(uint8_t), SLAB, 6)                               \
    X(CONST_OBJECT, const_syms, sizeof(uint32_t), SLAB, 6)                       \
    X(CONST_OBJECT, const_objects, sizeof(WfConstObject), SLAB, 6)               \
    X(FN_SIG_EXT, fn_sig_ext_words, sizeof(uint32_t), SLAB, 6)                   \
    X(SYM_DIRTY, sym_dirty_ids, sizeof(uint32_t), DIRTY, 6)                      \
    X(TAG_DIRTY, tag_dirty_ids, sizeof(uint32_t), DIRTY, 6)                      \
    X(FS_DIRTY, bind_dirty_ids, sizeof(uint32_t), DIRTY, 6)                      \
    X(FS_DIRTY, ty_extra_dirty_ids, sizeof(uint32_t), DIRTY, 6)                  \
    X(TAG_DIRTY, asm_dirty_ids, sizeof(uint32_t), DIRTY, 6)                      \
    X(TDATA, tdata, 1u, SLAB, 6)                                                 \
    X(DATA_RELOC, data_relocs, sizeof(WfObjReloc), DENSE, 6)                     \
    X(VFS, vfs_entries, sizeof(WfVfsEntry), VFS, 6)                              \
    X(PREDEF_SNAP, predef_snap, 64u, SNAP, 6)                                    \
    X(RODATA, rodata, 1u, SLAB, 6)                                               \
    X(ELF_OUT, elf_slab_out, 1u, SLAB, 12)                                           \
    X(INL_DEF, inl_defs, sizeof(WfDeferredInline), DENSE, 6)                     \
    X(INL_PARAM, inl_param_ids, sizeof(uint32_t), SLAB, 6)                       \
    X(INL_PARAM, inl_param_types, sizeof(uint32_t), SLAB, 6)                     \
    X(INL_TOK, inl_data, sizeof(uint32_t), RAW_BYTES, 6)                         \
    X(INL_TOK, inl_kind, sizeof(uint8_t), RAW_BYTES, 6)                          \
    X(LATE, late_defs, sizeof(WfLateDef), TABLE, 6)                              \
    X(LATE_ROWS, late_rows, sizeof(uint32_t), TABLE, 6)                          \
    /* The identifiers, the macros and the relocations are the last in a unity unit's huge pages, where a heavy one gets more of them \
       in place (wf_promote_heavy_unity_cold, #5279). */                         \
    X(IDENT, ident_ty_extra, sizeof(uint16_t), TABLE, 6)                         \
    X(IDENT, ident_str_len, sizeof(uint16_t), TABLE, 6)                          \
    X(IDENT, ident_str_off, sizeof(uint32_t), TABLE, 6)                          \
    X(IDENT, ident_sym_idx, sizeof(uint32_t), TABLE, 6)                          \
    X(IDENT, tag_struct_id, sizeof(uint32_t), TABLE, 6)                          \
    X(IDENT, macro_of_ident, sizeof(uint16_t), TABLE, 6)                         \
    X(IDENT, ident_mac_ver, sizeof(uint32_t), TABLE, 6)                          \
    X(IDENT, binds, sizeof(WfBind), TABLE, 6)                                    \
    X(IDENT, mac_fast_id, sizeof(WfMacFast), TABLE, 6)                           \
    X(IDENT, ident_asm_off, sizeof(uint32_t), TABLE, 6)                          \
    X(IDENT, fn_proto_idx, sizeof(uint16_t), TABLE, 6)                           \
    X(MACRO, macro_def_hash, sizeof(uint64_t), TABLE, 6)                         \
    X(MACRO, macros, sizeof(WfMacro), TABLE, 6)                                  \
    X(MACRO, mac_fast, sizeof(WfMacFast), TABLE, 6)                              \
    X(MACRO, macro_flat_dep, sizeof(uint32_t), TABLE, 6)                         \
    X(MACRO, macro_ident_id, sizeof(uint32_t), TABLE, 6)                         \
    X(MACRO, macro_pdep, sizeof(uint32_t), TABLE, 6)                             \
    X(MACRO, macro_raw_span, sizeof(uint64_t), SLAB, 6)                          \
    X(RELOC, relocs, sizeof(WfObjReloc), TABLE, 6)                               \
    X(ENUM_CONST, enum_const_pool, sizeof(uint64_t), SLAB, 6)                    \
    X(F64, f64_ld_hi, sizeof(uint16_t), SLAB, 6)                                 \
    X(TYPES, types, 4096u, SLAB, 12)                                             \
    X(CONSTANTS, constants, 4096u, SLAB, 12)                                     \
    X(RO_STR, ro_str_memory, 1u, SLAB, 12)                                       \
    X(TILE_BLOCK, tile_block, 64u, SLAB, 6)                                      \
    X(SLICES, lazy_slices, 64u, SLAB, 6)                                         \
    X(ELF_WINDOW, elf_window, 1u, SLAB, 6)

typedef struct WfColumn WfColumn;
struct WfColumn
{
    uint16_t at; // the field's place in the engine, in eights
    uint16_t bytes;
    uint8_t table;
    WfClass class;
    uint8_t align;
    uint8_t pad;
};
_Static_assert(sizeof(WfColumn) == 8u, "eight columns in a cache line");

static const WfColumn wf_columns[] __attribute__((aligned(64))) = {
#define BUSTER_WF_X(table_, field, bytes_, class_, align_) \
    {                                                      \
        .at = (uint16_t)(offsetof(WfEngine, field) / 8u),  \
        .bytes = (uint16_t)(bytes_),                       \
        .table = WF_TABLE_##table_,                        \
        .class = WF_CLASS_##class_,                        \
        .align = (align_),                                 \
    },
    BUSTER_WF_COLUMNS(BUSTER_WF_X)
#undef BUSTER_WF_X
    // No table's, for a vector that reaches behind the last.
#define BUSTER_WF_NO_COLUMN { .table = WF_TABLE_COUNT }
    BUSTER_WF_NO_COLUMN,
    BUSTER_WF_NO_COLUMN,
    BUSTER_WF_NO_COLUMN,
    BUSTER_WF_NO_COLUMN,
    BUSTER_WF_NO_COLUMN,
    BUSTER_WF_NO_COLUMN,
    BUSTER_WF_NO_COLUMN,
};
#define BUSTER_WF_COLUMN_COUNT ((uint32_t)(sizeof(wf_columns) / sizeof(wf_columns[0])) - 7u)
_Static_assert(BUSTER_WF_COLUMN_COUNT <= 128u, "a bit each in wf_table_columns");
#define BUSTER_WF_X(table_, field, bytes_, class_, align_) \
    _Static_assert(offsetof(WfEngine, field) % 8u == 0u && offsetof(WfEngine, field) < 524288u && (bytes_) < 65536u, #field);
BUSTER_WF_COLUMNS(BUSTER_WF_X)
#undef BUSTER_WF_X

// How many entries each table starts with: X(table, small, medium, plain, large, large_4m, unity, batch), or the same under
// every plan. Those of the first two hold what nine in ten such files need: the c-testsuite's, musl's and Lua's.
#define BUSTER_WF_CAPS(X, EVERY) \
    X(IDENT, 512u, 3584u, 16384u, 10240u, 20480u, 36864u, 16384u) \
    X(MACRO, 320u, 2304u, 5632u, 4608u, 6144u, 10240u, 5632u) \
    /* The #defines that wait for their names (wf_late_define). A small unit has no headers, a batch keeps its headers' macros from file \
       to file, and a large unit uses so many of them that nothing is saved. */ \
    X(LATE, 4u, 2048u, 4096u, 4096u, 4096u, 16384u, 0u) \
    X(LATE_ROWS, 16u, 4096u, 8192u, 8192u, 8192u, 32768u, 0u) \
    X(STR_POOL, 8u << 10, 24u << 10, 196u << 10, 96u << 10, 128u << 10, 512u << 10, 196u << 10) \
    X(RELOC, 48u, 512u, 3072u, 8192u, 16384u, 24576u, 3072u) \
    X(DATA_RELOC, 16u, 128u, 512u, 1024u, 2048u, 10240u, 512u) \
    X(PATCH, 48u, 752u, 4096u, 4096u, 12288u, 12288u, 4096u) \
    X(SYM, 32u, 256u, 1024u, 2048u, 4096u, 4096u, 1024u) \
    X(FN_SIG, 8u, 64u, 512u, 512u, 1024u, 3584u, 512u) \
    X(LAZY_PROTO, 16u, 832u, 2048u, 2048u, 4096u, 12288u, 2048u) \
    X(STRUCT, 16u, 128u, 512u, 512u, 512u, 3072u, 512u) \
    X(STRUCT_FIELD, 32u, 384u, 1024u, 1024u, 4096u, 9216u, 1024u) \
    X(PP_TOK, 256u, 5120u, 16384u, 8192u, 16384u, 90112u, 16384u) \
    X(LAZY_TOK, 64u, 1024u, 8192u, 16384u, 40960u, 118784u, 8192u) \
    X(PP_TMPL, 8u, 128u, 256u, 256u, 512u, 1024u, 256u) \
    X(PP_BC, 32u, 1024u, 2048u, 2048u, 4096u, 8192u, 2048u) \
    X(PP_PLAN_DEP, 32u, 1024u, 2048u, 2048u, 4096u, 8192u, 2048u) \
    X(LABEL_OFF, 128u, 2048u, BUSTER_WF_LABEL_OFF_CAP, BUSTER_WF_LABEL_OFF_CAP, BUSTER_WF_LABEL_OFF_CAP, BUSTER_WF_LABEL_OFF_CAP, BUSTER_WF_LABEL_OFF_CAP) \
    X(INL_DEF, 8u, 64u, 256u, 256u, 256u, 8192u, 256u) \
    X(INL_TOK, 4194304u, 4194304u, 4096u, 4096u, 4096u, 4194304u, 4096u) \
    X(T1S, 64u, 1024u, 1u << 12, 1u << 12, 1u << 12, 1u << 13, 1u << 12) \
    X(T1, 64u, 2048u, 1u << 14, 1u << 14, 1u << 14, 1u << 15, 1u << 14) \
    X(T1_LONG, 64u, 128u, BUSTER_WF_T1L_SIZE, BUSTER_WF_T1L_SIZE, BUSTER_WF_T1L_SIZE, BUSTER_WF_T1L_UNITY_SIZE, BUSTER_WF_T1L_SIZE) \
    X(L2, 64u, 128u, BUSTER_WF_L2_SETS, BUSTER_WF_L2_SETS, BUSTER_WF_L2_SETS, BUSTER_WF_L2_SETS, BUSTER_WF_L2_SETS) \
    X(MEMBERS, 64u, 256u, BUSTER_WF_MEMB_SETS, BUSTER_WF_MEMB_SETS, BUSTER_WF_MEMB_SETS, BUSTER_WF_MEMB_SETS, BUSTER_WF_MEMB_SETS) \
    X(MEMBER_L1, 128u, 1024u, BUSTER_WF_MEMB_L1_SIZE, BUSTER_WF_MEMB_L1_SIZE, BUSTER_WF_MEMB_L1_SIZE, BUSTER_WF_MEMB_L1_SIZE, BUSTER_WF_MEMB_L1_SIZE) \
    X(VFS_HT, 64u, 512u, BUSTER_WF_VFS_HT_SIZE, BUSTER_WF_VFS_HT_SIZE, BUSTER_WF_VFS_HT_SIZE, BUSTER_WF_VFS_HT_SIZE, BUSTER_WF_VFS_HT_SIZE) \
    X(VFS, 16u, 160u, BUSTER_WF_MAX_VFS_HDRS, BUSTER_WF_MAX_VFS_HDRS, BUSTER_WF_MAX_VFS_HDRS, BUSTER_WF_MAX_VFS_HDRS, BUSTER_WF_MAX_VFS_HDRS) \
    X(HDR, 16u, 160u, BUSTER_WF_MAX_HDR_CACHE, BUSTER_WF_MAX_HDR_CACHE, BUSTER_WF_MAX_HDR_CACHE, BUSTER_WF_MAX_HDR_CACHE, BUSTER_WF_MAX_HDR_CACHE) \
    EVERY(HDR_HT, BUSTER_WF_HDR_HT_SIZE) \
    X(CUR_DIR, 8u, 32u, BUSTER_WF_CUR_DIR_SLOTS, BUSTER_WF_CUR_DIR_SLOTS, BUSTER_WF_CUR_DIR_SLOTS, BUSTER_WF_CUR_DIR_SLOTS, BUSTER_WF_CUR_DIR_SLOTS) \
    X(SWITCH_CASE, 16u, 128u, 2048u, 2048u, 2048u, 2048u, 2048u) \
    X(ARRAY, 16u, 128u, BUSTER_WF_MAX_ARRAYS, BUSTER_WF_MAX_ARRAYS, BUSTER_WF_MAX_ARRAYS, BUSTER_WF_MAX_ARRAYS, BUSTER_WF_MAX_ARRAYS) \
    EVERY(ARRAY_HT, BUSTER_WF_ARRAY_SLOTS) \
    X(IDENT_WORD, 8u, 56u, BUSTER_WF_MAX_IDENTS / 64u, BUSTER_WF_MAX_IDENTS / 64u, BUSTER_WF_MAX_IDENTS / 64u, BUSTER_WF_MAX_IDENTS / 64u, BUSTER_WF_MAX_IDENTS / 64u) /* one for 64 of IDENT's */ \
    EVERY(TMPL_BUF, 2u) \
    EVERY(TILE, sizeof(WfTileMemory) / 64u) \
    EVERY(TILE_RAW, BUSTER_WF_TILE_RAW_BYTES / 64u) \
    X(TILE_BLOCK, BUSTER_WF_TILE_BLOCK(BUSTER_WF_TILE_SMALL), BUSTER_WF_TILE_BLOCK(BUSTER_WF_TILE_MEDIUM), 0u, 0u, 0u, 0u, 0u) \
    X(SLICES, sizeof(WfTileSlices) / 64u, sizeof(WfTileSlices) / 64u, 0u, 0u, 0u, 0u, 0u) \
    X(ELF_WINDOW, 0u, 40u << 10, 0u, 0u, 0u, 0u, 0u) \
    X(QFN, 8u, 128u, BUSTER_WF_MAX_QFN, BUSTER_WF_MAX_QFN, BUSTER_WF_MAX_QFN, BUSTER_WF_MAX_QFN, BUSTER_WF_MAX_QFN) \
    X(QFN_PARAM, 256u, 1024u, BUSTER_WF_MAX_QFN_PARAMS, BUSTER_WF_MAX_QFN_PARAMS, BUSTER_WF_MAX_QFN_PARAMS, BUSTER_WF_MAX_QFN_PARAMS, BUSTER_WF_MAX_QFN_PARAMS) \
    X(I64, 32u, 64u, BUSTER_WF_MAX_I64_POOL, BUSTER_WF_MAX_I64_POOL, BUSTER_WF_MAX_I64_POOL, BUSTER_WF_MAX_I64_POOL, BUSTER_WF_MAX_I64_POOL) \
    X(F64, 24u, 32u, BUSTER_WF_MAX_F64_POOL, BUSTER_WF_MAX_F64_POOL, BUSTER_WF_MAX_F64_POOL, BUSTER_WF_MAX_F64_POOL, BUSTER_WF_MAX_F64_POOL) \
    X(ENUM_CONST, 16u, 64u, BUSTER_WF_MAX_ENUM_POOL, BUSTER_WF_MAX_ENUM_POOL, BUSTER_WF_MAX_ENUM_POOL, BUSTER_WF_MAX_ENUM_POOL, BUSTER_WF_MAX_ENUM_POOL) \
    X(SAVED_BIND, 16u, 128u, BUSTER_WF_SAVED_BINDS, BUSTER_WF_SAVED_BINDS, BUSTER_WF_SAVED_BINDS, BUSTER_WF_SAVED_BINDS, BUSTER_WF_SAVED_BINDS) \
    X(LINK_LOG, 8u, 192u, BUSTER_WF_LINK_LOG_CAP, BUSTER_WF_LINK_LOG_CAP, BUSTER_WF_LINK_LOG_CAP, BUSTER_WF_LINK_LOG_CAP, BUSTER_WF_LINK_LOG_CAP) \
    X(CONST_OBJECT, 4u, 32u, BUSTER_WF_MAX_CONST_OBJECTS, BUSTER_WF_MAX_CONST_OBJECTS, BUSTER_WF_MAX_CONST_OBJECTS, BUSTER_WF_MAX_CONST_OBJECTS, BUSTER_WF_MAX_CONST_OBJECTS) \
    X(FN_SIG_EXT, 32u, 320u, BUSTER_WF_FN_SIG_EXT_CAP, BUSTER_WF_FN_SIG_EXT_CAP, BUSTER_WF_FN_SIG_EXT_CAP, BUSTER_WF_FN_SIG_EXT_CAP, BUSTER_WF_FN_SIG_EXT_CAP) \
    EVERY(SYM_DIRTY, 2048u) \
    EVERY(TAG_DIRTY, 1024u) \
    EVERY(FS_DIRTY, 4098u) /* wf_fs_note_dirty writes the slot of a full list's count too, 4,096 or 4,097 */ \
    EVERY(PREDEF_SNAP, sizeof(WfPredefSnap) / 64u) \
    EVERY(TYPES, sizeof(WfTypeTables) / 4096u) \
    EVERY(CONSTANTS, sizeof(WfConstTables) / 4096u) \
    EVERY(RO_STR, BUSTER_WF_RO_STR_SLAB_BYTES) \
    EVERY(INL_PARAM, 262144u) \
    EVERY(PP_PARAM, 131072u) \
    EVERY(PP_HS, BUSTER_WF_PP_HS_CAP) \
    EVERY(PP_FLAT_DEP, 65536u) \
    EVERY(PP_WORK, BUSTER_WF_PP_WORK_CAP) \
    X(PP_SPILL, 2u * BUSTER_WF_PP_SPILL_CAP, 2u * BUSTER_WF_PP_SPILL_CAP, BUSTER_WF_PP_SPILL_CAP, BUSTER_WF_PP_SPILL_CAP, BUSTER_WF_PP_SPILL_CAP, BUSTER_WF_PP_SPILL_CAP, BUSTER_WF_PP_SPILL_CAP) \
    EVERY(DATA, BUSTER_WF_DATA_CAP) \
    EVERY(RODATA, BUSTER_WF_RODATA_BYTES) \
    EVERY(TDATA, 256u << 10) \
    EVERY(RAW_BYTES, 4096u) \
    EVERY(RAW_BYTE_BUF, 8u << 20) \
    /* A batch's lies behind its shared huge page (wf_engine_init_ex). */ \
    X(ELF_OUT, BUSTER_WF_ELF_OUT_BYTES, BUSTER_WF_ELF_OUT_BYTES, BUSTER_WF_ELF_OUT_BYTES, BUSTER_WF_ELF_OUT_BYTES, BUSTER_WF_ELF_OUT_BYTES, BUSTER_WF_ELF_OUT_BYTES, 0u)

enum
{
#define BUSTER_WF_X(table, small, medium, plain, large, large_4m, unity, batch) \
    WF_CAP_SMALL_##table = (small),                                                           \
    WF_CAP_MEDIUM_##table = (medium),
#define BUSTER_WF_EVERY(table, n) BUSTER_WF_X(table, n, n, n, n, n, n, n)
    BUSTER_WF_CAPS(BUSTER_WF_X, BUSTER_WF_EVERY)
#undef BUSTER_WF_X
};

static const uint32_t wf_plan_caps[WF_PLAN_COUNT][WF_TABLE_COUNT] = {
#define BUSTER_WF_X(table, small, medium, plain, large, large_4m, unity, batch) \
    [WF_PLAN_SMALL][WF_TABLE_##table] = (small),                                              \
    [WF_PLAN_MEDIUM][WF_TABLE_##table] = (medium),                                            \
    [WF_PLAN_PLAIN][WF_TABLE_##table] = (plain),                                              \
    [WF_PLAN_LARGE][WF_TABLE_##table] = (large),                                              \
    [WF_PLAN_LARGE_4M][WF_TABLE_##table] = (large_4m),                                        \
    [WF_PLAN_UNITY][WF_TABLE_##table] = (unity),                                              \
    [WF_PLAN_BATCH][WF_TABLE_##table] = (batch),
    BUSTER_WF_CAPS(BUSTER_WF_X, BUSTER_WF_EVERY)
#undef BUSTER_WF_EVERY
#undef BUSTER_WF_X
};

enum
{
#define BUSTER_WF_X(name, cap, used, from1, slack, shift, least, most) WF_SLACK_##name = (slack),
    BUSTER_WF_TABLES(BUSTER_WF_X)
#undef BUSTER_WF_X
#define BUSTER_WF_X(name) WF_SLACK_##name = 0,
    BUSTER_WF_FIXED_TABLES(BUSTER_WF_X)
#undef BUSTER_WF_X
#define BUSTER_WF_X(table, field, bytes, class, align) WF_BYTES_##field = (bytes),
    BUSTER_WF_COLUMNS(BUSTER_WF_X)
#undef BUSTER_WF_X
};

// What a unit that is compiled alone has side by side, in this order: first what each unit writes, then what the first macro asks for,
// then what is used here and there. So a small unit, whose pages are of 4 KiB, touches few of them.
#define BUSTER_WF_FRONT_COLUMNS(X) \
    X(STR_POOL, str_pool)            \
    X(IDENT, ident_str_off)          \
    X(IDENT, ident_str_len)          \
    X(IDENT, binds)                  \
    X(IDENT, ident_ty_extra)         \
    X(IDENT, ident_sym_idx)          \
    X(IDENT, ident_asm_off)          \
    X(IDENT, tag_struct_id)          \
    X(IDENT, fn_proto_idx)           \
    X(SYM, syms)                     \
    X(SYM, sym_remap)                \
    X(RELOC, relocs)                 \
    X(LABEL_OFF, label_off)          \
    X(PATCH, patches)                \
    X(STRUCT, structs)               \
    X(STRUCT, lazy_structs)          \
    X(STRUCT_FIELD, struct_fields)   \
    X(ARRAY, arr_info)               \
    X(ARRAY, arr_ht_slots)           \
    X(QFN, qfn)                      \
    X(QFN_PARAM, qfn_pids)           \
    X(QFN_PARAM, qfn_ptys)           \
    X(FN_SIG, fn_sigs)               \
    X(LAZY_PROTO, lazy_protos)       \
    X(INL_DEF, inl_defs)             \
    X(DATA_RELOC, data_relocs)       \
    X(ENUM_CONST, enum_const_pool)   \
    X(SWITCH_CASE, switch_cases)     \
    X(TILE_BLOCK, tile_block)        \
    X(T1S, t1s_sets)                 \
    X(ELF_WINDOW, elf_window)        \
    X(IDENT, macro_of_ident)         \
    X(IDENT, ident_mac_ver)          \
    X(IDENT, mac_fast_id)            \
    X(MACRO, macros)                 \
    X(MACRO, mac_fast)               \
    X(MACRO, macro_def_hash)         \
    X(MACRO, macro_ident_id)         \
    X(MACRO, macro_flat_dep)         \
    X(MACRO, macro_pdep)             \
    X(MACRO, macro_raw_span)         \
    X(LATE, late_defs)               \
    X(LATE_ROWS, late_rows)          \
    X(I64, i64_pool)                 \
    X(I64, i64_src)                  \
    X(I64, i64_type)                 \
    X(I64, i64_is_ll)                \
    X(F64, f64_pool)                 \
    X(F64, f64_src)                  \
    X(F64, f64_kind)                 \
    X(F64, f64_ld_hi)                \
    X(PP_TOK, pp_tok_kind)           \
    X(PP_TOK, pp_tok_len)            \
    X(PP_TOK, pp_tok_flags)          \
    X(PP_TOK, pp_tok_data)           \
    X(PP_PLAN_DEP, pp_plan_deps)     \
    X(PP_TMPL, pp_tmpls)             \
    X(PP_BC, pp_bc)                  \
    X(LAZY_TOK, lazy_tok_k)          \
    X(LAZY_TOK, lazy_tok_d)          \
    X(SLICES, lazy_slices)           \
    X(T1, t1_sets)                   \
    X(L2, l2_idents)                 \
    X(T1_LONG, t1_long)              \
    X(MEMBERS, members)              \
    X(MEMBER_L1, member_l1)          \
    X(ARRAY_HT, arr_ht)              \
    X(IDENT_WORD, pp_plan_dep_bits)  \
    X(TMPL_BUF, pp_tmpl_buf)         \
    X(VFS, vfs_entries)              \
    X(VFS_HT, vfs_ht)                \
    X(VFS_HT, vfs_ino_ht)            \
    X(HDR, hdr_cache)                \
    X(HDR_HT, hdr_ino_ht)            \
    X(HDR, hdr_ino_slots)            \
    X(HDR_HT, hdr_ang_ht)            \
    X(HDR, hdr_ang_slots)            \
    X(LINK_LOG, link_log)            \
    X(IDENT, ident_link)             \
    X(CONST_OBJECT, const_syms)      \
    X(CONST_OBJECT, const_objects)   \
    X(FN_SIG_EXT, fn_sig_ext_words)  \
    X(SAVED_BIND, saved_binds)       \
    X(CUR_DIR, cur_dir_blooms)       \
    X(CUR_DIR, cur_dir_paths)

// The rest of its columns. They start with room for everything, each in pages of its own.
#define BUSTER_WF_RESERVE_COLUMNS(X) \
    X(RODATA, rodata)                \
    X(DATA, data_sec)                \
    X(PP_WORK, pp_work_in)           \
    X(PP_WORK, pp_work_out)          \
    X(PP_HS, pp_hs_memory)           \
    X(PP_FLAT_DEP, pp_flat_deps)     \
    X(TYPES, types)                  \
    X(CONSTANTS, constants)          \
    X(TILE, tile_memory)             \
    X(PP_PARAM, pp_param_ids)        \
    X(PP_SPILL, pp_spill)            \
    X(TILE_RAW, tile_raw)            \
    X(RAW_BYTES, raw_bytes)          \
    X(RAW_BYTE_BUF, raw_byte_buf)    \
    X(TILE, lazy_tile_memory)        \
    X(SYM_DIRTY, sym_dirty_ids)      \
    X(TAG_DIRTY, tag_dirty_ids)      \
    X(FS_DIRTY, bind_dirty_ids)      \
    X(FS_DIRTY, ty_extra_dirty_ids)  \
    X(TAG_DIRTY, asm_dirty_ids)      \
    X(TDATA, tdata)                  \
    X(PREDEF_SNAP, predef_snap)      \
    X(ELF_OUT, elf_slab_out)         \
    X(INL_PARAM, inl_param_ids)      \
    X(INL_PARAM, inl_param_types)    \
    X(INL_TOK, inl_data)             \
    X(INL_TOK, inl_kind)             \
    X(RO_STR, ro_str_memory)

// Room for the deepest frames that most units have, those of a directive's expression with macros, and for the longest text that has its
// place in the front. The name of the main file comes behind it, and what more its strings need goes among the headers' text,
// BUSTER_WF_FRONT_TEXT_STEP at a time.
#define BUSTER_WF_FRONT_STACK_BYTES (112u << 10)
#define BUSTER_WF_FRONT_TEXT_BYTES (72u << 10)
#define BUSTER_WF_FRONT_TEXT_BEHIND (2u * BUSTER_WF_SRC_PAD + 1024u)
#define BUSTER_WF_FRONT_TEXT_STEP 8192u
#define BUSTER_WF_FRONT_TEXT_MORE 1536u // that a second look for an error adds to the text (wf_diag_compile)
#define BUSTER_WF_FRONT_TEXT_ROOM(size) (((uint32_t)(size) + BUSTER_WF_FRONT_TEXT_MORE + BUSTER_WF_FRONT_TEXT_BEHIND + 63u) & ~63u)
#define BUSTER_WF_FRONT_BYTES (UINT32_C(8) << 20)
#define BUSTER_WF_FRONT_SLAB_BYTES (UINT32_C(96) << 20)
// The two as the first two plans have them, so that the compiler adds up where each column lies.
#define BUSTER_WF_X(plan, table, field) _Alignas(64) uint8_t field[((size_t)WF_CAP_##plan##_##table + WF_SLACK_##table) * WF_BYTES_##field];
typedef struct WfFrontSmall WfFrontSmall;
struct WfFrontSmall
{
#define BUSTER_WF_Y(table, field) BUSTER_WF_X(SMALL, table, field)
    BUSTER_WF_FRONT_COLUMNS(BUSTER_WF_Y)
#undef BUSTER_WF_Y
};
typedef struct WfFrontMedium WfFrontMedium;
struct WfFrontMedium
{
#define BUSTER_WF_Y(table, field) BUSTER_WF_X(MEDIUM, table, field)
    BUSTER_WF_FRONT_COLUMNS(BUSTER_WF_Y)
#undef BUSTER_WF_Y
};
#undef BUSTER_WF_X
typedef struct WfReserve WfReserve;
struct WfReserve
{
#define BUSTER_WF_Y(table, field) _Alignas(4096) uint8_t field[((size_t)WF_CAP_SMALL_##table + WF_SLACK_##table) * WF_BYTES_##field];
    BUSTER_WF_RESERVE_COLUMNS(BUSTER_WF_Y)
#undef BUSTER_WF_Y
};
#define BUSTER_WF_Y(table, field) \
    _Static_assert(WF_CAP_SMALL_##table == WF_CAP_MEDIUM_##table, #field " is the same under each");
BUSTER_WF_RESERVE_COLUMNS(BUSTER_WF_Y)
#undef BUSTER_WF_Y

// Where the engine keeps the address of each, in eights, and where each is under each plan.
static const uint16_t wf_front_fields[] = {
#define BUSTER_WF_Y(table, field) (uint16_t)(offsetof(WfEngine, field) / 8u),
    BUSTER_WF_FRONT_COLUMNS(BUSTER_WF_Y)
};
static const uint16_t wf_reserve_fields[] = {
    BUSTER_WF_RESERVE_COLUMNS(BUSTER_WF_Y)
#undef BUSTER_WF_Y
};
#define BUSTER_WF_FRONT_COLUMN_COUNT ((uint32_t)(sizeof(wf_front_fields) / sizeof(wf_front_fields[0])))
#define BUSTER_WF_RESERVE_COLUMN_COUNT ((uint32_t)(sizeof(wf_reserve_fields) / sizeof(wf_reserve_fields[0])))
static const uint32_t wf_front_places[2][BUSTER_WF_FRONT_COLUMN_COUNT] = {
    [WF_PLAN_SMALL] = {
#define BUSTER_WF_Y(table, field) (uint32_t)offsetof(WfFrontSmall, field),
        BUSTER_WF_FRONT_COLUMNS(BUSTER_WF_Y)
#undef BUSTER_WF_Y
    },
    [WF_PLAN_MEDIUM] = {
#define BUSTER_WF_Y(table, field) (uint32_t)offsetof(WfFrontMedium, field),
        BUSTER_WF_FRONT_COLUMNS(BUSTER_WF_Y)
#undef BUSTER_WF_Y
    },
};
static const uint32_t wf_reserve_places[BUSTER_WF_RESERVE_COLUMN_COUNT] = {
#define BUSTER_WF_Y(table, field) (uint32_t)offsetof(WfReserve, field),
    BUSTER_WF_RESERVE_COLUMNS(BUSTER_WF_Y)
#undef BUSTER_WF_Y
};
// How much of the engine lies in the first 2 MiB: undo is the first array of which most units have only the start.
#define BUSTER_WF_ENGINE_HOT_BYTES ((offsetof(WfEngine, undo) + 6144u) & ~(size_t)4095)
_Static_assert(BUSTER_WF_ENGINE_HOT_BYTES >= offsetof(WfEngine, undo) + 2048u, "and the start of undo with it");

// The memory of a process that compiles one file, whose first 2 MiB have what it touches. They are one huge page if the unit has headers
// (wf_static_front_open_cold), else 4 KiB pages. The compile's stack is at the bottom, and goes on below it (WfFrontBelow) in a unit that
// needs more. In low stand the main file's text, if that has headers, and the tables as they start, and then, in the order in which the unit
// needs them, the text of its headers and what has outgrown its first place (wf_vfs_arena_alloc_cold), up to the engine. That
// stands across the end, so that its large arrays that few units write to take no room of the huge page. What more the unit needs comes
// behind the engine. The tables that start with room for everything are the end. So it maps nothing of its own.
typedef struct WfStaticFront WfStaticFront;
struct WfStaticFront
{
    uint8_t stack[BUSTER_WF_FRONT_STACK_BYTES];
    uint8_t low[BUSTER_WF_HUGE_PAGE - BUSTER_WF_FRONT_STACK_BYTES - BUSTER_WF_ENGINE_HOT_BYTES];
    _Alignas(4096) WfEngine eng;
    _Alignas(4096) uint8_t rest[BUSTER_WF_FRONT_BYTES - ((BUSTER_WF_HUGE_PAGE - BUSTER_WF_ENGINE_HOT_BYTES + sizeof(WfEngine) + 4095u) & ~(size_t)4095)];
    WfReserve reserve;
    uint8_t slab[BUSTER_WF_FRONT_SLAB_BYTES]; // for what few units ask for
};
_Static_assert(offsetof(WfStaticFront, eng) + BUSTER_WF_ENGINE_HOT_BYTES == BUSTER_WF_HUGE_PAGE, "the engine stands across the end");
_Static_assert(offsetof(WfStaticFront, reserve) == BUSTER_WF_FRONT_BYTES, "whole pages");
_Static_assert(sizeof(WfFrontSmall) <= sizeof(((WfStaticFront*)0)->low) && BUSTER_WF_FRONT_TEXT_BYTES + sizeof(WfFrontMedium) <= sizeof(((WfStaticFront*)0)->low), "the tables start in the huge page");

// How far behind its engine a unit goes on in 4 KiB pages. One that needs more has another 2 MiB of headers and tables to come more
// often than not, and gets huge pages for it: one costs as much as 43 small ones (wf_front_past_cold).
#define BUSTER_WF_FRONT_SMALL_BYTES (160u << 10)

// What lies right below WfStaticFront: where the first page of the file is read, and room for the stack, which costs nothing until it is
// used. As that page is mapped, .rodata gets it if the unit has headers, else the text stays there, and the object comes behind it. The
// stack has as much as wf_stack_room_cold gives a main thread whose limit can be raised. It is an object of its own because clang gives an
// address that is 16 MiB or more behind its symbol a register instead of a displacement: the engine has to be near the front of its object.
typedef struct WfFrontBelow WfFrontBelow;
struct WfFrontBelow
{
    uint8_t first[BUSTER_WF_RODATA_BYTES];
    uint8_t stack[BUSTER_WF_STACK_RAISED];
};
_Static_assert(sizeof(WfFrontBelow) % BUSTER_WF_HUGE_PAGE == 0u, "the front stands right behind it");

static inline WfStaticFront* wf_static_front_of(WfEngine* eng)
{
    return (WfStaticFront*)((uint8_t*)eng - offsetof(WfStaticFront, eng));
}

// Where PLACE of the front is, counted from its tables on, as vfs_used and the like are.
static inline uint32_t wf_front_offset(const WfEngine* eng, const void* place)
{
    return (uint32_t)((const uint8_t*)place - (eng->src_arena + eng->vfs_base));
}

// Of the plans with memory of their own for the different uses of tables.
static const WfRegion wf_plan_regions[WF_PLAN_COUNT][WF_CLASS_COUNT] = {
#define BUSTER_WF_X(class, plain, large, large_4m, unity, batch) \
    [WF_PLAN_PLAIN][WF_CLASS_##class] = WF_REGION_##plain,                                    \
    [WF_PLAN_LARGE][WF_CLASS_##class] = WF_REGION_##large,                                    \
    [WF_PLAN_LARGE_4M][WF_CLASS_##class] = WF_REGION_##large_4m,                              \
    [WF_PLAN_UNITY][WF_CLASS_##class] = WF_REGION_##unity,                                    \
    [WF_PLAN_BATCH][WF_CLASS_##class] = WF_REGION_##batch,
    // class, plain, large, large_4m, unity, batch
    BUSTER_WF_X(SLAB, SLAB, SLAB, SLAB, SLAB, SLAB)
    BUSTER_WF_X(HOT, HOT, HOT, HOT, HOT, HOT)
    BUSTER_WF_X(AUX, HOT, HOT, HOT, HOT, HOT)
    BUSTER_WF_X(L2, SLAB, SLAB, SLAB, HOT, SHARED)
    BUSTER_WF_X(T1_LONG, WORK, WORK, WORK, HOT, WORK)
    BUSTER_WF_X(HDR, WORK, WORK, WORK, WORK, WORK)
    BUSTER_WF_X(ARRAY, DENSE, DENSE, DENSE, DENSE, DENSE)
    BUSTER_WF_X(TILE, WORK, WORK, WORK, WORK, WORK)
    BUSTER_WF_X(TABLE, DENSE, DENSE, DENSE, DENSE, DENSE)
    BUSTER_WF_X(QFN, DENSE, DENSE, DENSE, DENSE, DENSE)
    BUSTER_WF_X(DIRTY, SLAB, SLAB, SLAB, SLAB, DENSE)
    BUSTER_WF_X(DENSE, DENSE, DENSE, DENSE, DENSE, DENSE)
    BUSTER_WF_X(RAW_BYTES, DENSE, DENSE, DENSE, SLAB, DENSE)
    BUSTER_WF_X(VFS, SLAB, SLAB, DENSE, SLAB, SLAB)
    BUSTER_WF_X(SNAP, DENSE, SLAB, SLAB, SLAB, SHARED)
#undef BUSTER_WF_X
};

_Static_assert(BUSTER_WF_FRONT_COLUMN_COUNT + BUSTER_WF_RESERVE_COLUMN_COUNT == BUSTER_WF_COLUMN_COUNT, "each column is in one of the lists");
_Static_assert(BUSTER_WF_CUR_DIR_PATH_MAX % 64u == 0u && sizeof(WfTileMemory) % 64u == 0u && BUSTER_WF_TILE_RAW_BYTES % 64u == 0u && sizeof(WfPredefSnap) % 64u == 0u &&
                   sizeof(WfTypeTables) % 4096u == 0u && sizeof(WfConstTables) % 4096u == 0u, "whole elements");

static inline uint32_t* wf_table_field(WfEngine* eng, uint16_t at)
{
    return (uint32_t*)((uint8_t*)eng + (size_t)at * 4u);
}

// The columns of TABLE, a bit each.
static inline __uint128_t wf_table_columns(uint32_t table)
{
    const __m512i want = _mm512_set1_epi64((int64_t)((uint64_t)table << (8u * offsetof(WfColumn, table))));
    const __mmask64 bytes = UINT64_C(0x0101010101010101) << offsetof(WfColumn, table);
    __uint128_t result = 0u;
    for (uint32_t i = 0u; i < BUSTER_WF_COLUMN_COUNT; i += 8u)
    {
        const uint64_t hit = _cvtmask64_u64(_mm512_mask_cmpeq_epi8_mask(bytes, _mm512_loadu_si512(&wf_columns[i]), want));
        result |= (__uint128_t)_pext_u64(hit, bytes) << i;
    }
    return result;
}

BUSTER_WF_WARM_FE static uint32_t wf_vfs_arena_alloc_cold(WfEngine* eng, uint32_t bytes, uint32_t align);

// Memory for something that has outgrown its place: that of the headers' text in a unit that is compiled alone, which is a huge page
// that it has anyway, or lies next to what it touches; or the engine's huge pages, where it has them.
BUSTER_WF_COLD
static void* wf_grow_alloc_cold(WfEngine* eng, uint64_t bytes)
{
    void* result = NULL;
    if (eng->grow_in_front && bytes <= BUSTER_WF_FRONT_BYTES / 4u)
    {
        const uint32_t at = wf_vfs_arena_alloc_cold(eng, (uint32_t)bytes, 64u);
        result = at != 0u ? eng->src_arena + at : NULL;
    }
    else if (eng->use_dense_huge)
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

// Places COLUMNS, a bit each, one behind the other from TO on with room for CAP entries, and moves their first LIVE entries there.
// Returns the end. Without a place it only counts.
static inline uint64_t wf_place_columns(WfEngine* eng, __uint128_t columns, uint64_t cap, uint8_t* to, uint64_t live)
{
    uint64_t end = 0u;
    for (uint32_t half = 0u; half < 2u; half += 1u)
    {
        for (uint64_t left = (uint64_t)(columns >> (64u * half)); left != 0u; left &= left - 1u)
        {
            const WfColumn* const c = &wf_columns[64u * half + (uint32_t)_tzcnt_u64(left)];
            if (to != NULL)
            {
                void* from;
                uint8_t* const field = (uint8_t*)eng + (size_t)c->at * 8u;
                void* const at = to + end;
                memcpy(&from, field, sizeof(from));
                memcpy(at, from, (size_t)(live * c->bytes));
                memcpy(field, &at, sizeof(at));
            }
            end += (cap * c->bytes + 63u) & ~UINT64_C(63);
        }
    }
    return end;
}

// Gives TABLE room for NEED entries and at least twice what it had. False, with nothing changed, if it can't have that many. Its
// columns move, so no address into one may be kept across this; an entry's number stays valid.
BUSTER_WF_PRESERVE_COLD
static bool wf_grow_cold(WfEngine* eng, WfTableId table, uint32_t need)
{
    const WfTable* const t = &wf_tables[table];
    uint32_t* const cap = wf_table_field(eng, t->cap);
    const uint32_t old_cap = *cap;
    bool ok = old_cap < t->most && need <= t->most && !(table == WF_TABLE_STR_POOL && eng->pipe_active);
    if (ok)
    {
        // Where a unit has one huge page for everything, by half: it holds more of them then.
        const uint32_t part = old_cap < 64u ? 16u : 64u;
        const uint32_t least = eng->grow_in_front ? 16u : t->least;
        uint32_t new_cap = eng->grow_in_front ? (old_cap + old_cap / 2u + part - 1u) & ~(part - 1u) : old_cap << t->shift;
        new_cap = new_cap < least ? least : new_cap;
        while (new_cap < need)
        {
            new_cap *= 2u;
        }
        new_cap = new_cap < t->most ? new_cap : t->most;
        uint32_t live = *wf_table_field(eng, t->used) + t->from1;
        if (table == WF_TABLE_INL_TOK && live < eng->inl_data_used)
        {
            live = eng->inl_data_used;
        }
        if (table == WF_TABLE_HDR && live < eng->hdr_ang_count)
        {
            live = eng->hdr_ang_count;
        }
        const bool labels = table == WF_TABLE_STR_POOL && new_cap == BUSTER_WF_STR_POOL_MOST;
        const __uint128_t columns = wf_table_columns(table);
        const uint64_t room = (uint64_t)new_cap + t->slack;
        uint8_t* const to = (uint8_t*)wf_grow_alloc_cold(eng, wf_place_columns(eng, columns, room, NULL, 0u) + (labels ? BUSTER_WF_STR_POOL_LABELS : 0u));
        ok = to != NULL;
        if (ok)
        {
            (void)wf_place_columns(eng, columns, room, to, live);
            *cap = new_cap;
            if (labels)
            {
                eng->asm_str_top = BUSTER_WF_STR_POOL_MOST + BUSTER_WF_STR_POOL_LABELS - 64u;
            }
#if BUSTER_WF_CHECK_LABELS
            if (table == WF_TABLE_LABEL_OFF)
            {
                memset(eng->label_off + old_cap, 0xff, (size_t)(new_cap + 1u - old_cap) * sizeof(uint32_t));
            }
#endif
        }
    }
    return ok;
}

// The same for the identifiers, whose bits stand 64 in a word.
BUSTER_WF_PRESERVE_COLD
static bool wf_grow_ident_cold(WfEngine* eng, uint32_t need)
{
    const bool ok = wf_grow_cold(eng, WF_TABLE_IDENT, need);
    const uint32_t words = (eng->ident_cap + 63u) / 64u;
    return ok && (words <= eng->ident_word_cap || wf_grow_cold(eng, WF_TABLE_IDENT_WORD, words));
}

// For engine.h's functions.
static bool wf_grow_link_log_cold(WfEngine* eng)
{
    return wf_grow_cold(eng, WF_TABLE_LINK_LOG, eng->link_log_count + 1u);
}

static bool wf_grow_fn_sig_ext_cold(WfEngine* eng, uint32_t need)
{
    return wf_grow_cold(eng, WF_TABLE_FN_SIG_EXT, need);
}

// Whether arr_info has room for one more type of an array or a function. Its number has 11 bits.
static inline bool wf_array_has_room(WfEngine* eng)
{
    return BUSTER_LIKELY(eng->arr_count + 1u < 2047u) &&
           (BUSTER_LIKELY(eng->arr_count + 1u < eng->arr_cap) || wf_grow_cold(eng, WF_TABLE_ARRAY, eng->arr_count + 2u));
}

// Whether the unit's headers have room for one more, as many as they may be.
static inline bool wf_hdr_has_room(WfEngine* eng)
{
    return BUSTER_LIKELY(eng->hdr_cache_count < eng->hdr_cap) || wf_grow_cold(eng, WF_TABLE_HDR, eng->hdr_cache_count + 1u);
}

// The same for the tables of the functions that are held back.
BUSTER_WF_PRESERVE_COLD
static bool wf_grow_inl_cold(WfEngine* eng, uint32_t min_defs, uint32_t min_toks)
{
    bool ok = min_defs <= eng->inl_def_cap || wf_grow_cold(eng, WF_TABLE_INL_DEF, min_defs);
    if (ok && min_toks > eng->inl_tok_cap)
    {
        ok = wf_grow_cold(eng, WF_TABLE_INL_TOK, min_toks);
        if (ok && eng->inl_data_used + 16u <= eng->inl_tok_cap)
        {
            memset(eng->inl_data + eng->inl_data_used, 0, 16u * sizeof(uint32_t));
        }
    }
    return ok;
}

// Room in the queue of functions for one more with as many parameters as any has, or false when it is full and has to be emptied.
BUSTER_WF_PRESERVE_COLD
static bool wf_grow_qfn_cold(WfEngine* eng)
{
    return (eng->qfn_count < eng->qfn_cap || wf_grow_cold(eng, WF_TABLE_QFN, eng->qfn_count + 1u)) &&
           (eng->qfn_pused + BUSTER_WF_MAX_PARAMS <= eng->qfn_param_cap || wf_grow_cold(eng, WF_TABLE_QFN_PARAM, eng->qfn_pused + BUSTER_WF_MAX_PARAMS));
}

// The columns of the engine's own tile in a unit compiled alone are one block: the masks, the kinds, the lengths or depths of braces, the
// depths of parentheses or raw kinds, and the data, for ROOM tokens each, a multiple of 512.
static inline uint32_t wf_plan_tile_tokens(WfPlan plan)
{
    return plan == WF_PLAN_SMALL ? BUSTER_WF_TILE_SMALL : BUSTER_WF_TILE_MEDIUM;
}

static inline uint64_t wf_tile_block_bytes(uint32_t room)
{
    return (uint64_t)BUSTER_WF_TILE_BLOCK(room) * 64u;
}

// Moves the columns of TILE, for whichever use each is in now, to a block or, without one, to those of MEMORY.
static void wf_tile_move(WfTile* tile, uint32_t room, uint8_t* block, WfTileMemory* memory)
{
    const uint64_t mask_bytes = (uint64_t)room / 8u + 64u;
    const uint64_t column = (uint64_t)room + BUSTER_WF_TILE_SLACK;
    uint8_t* const kinds = block != NULL ? block + 2u * mask_bytes : memory->kind;
    uint8_t* const lengths = block != NULL ? kinds + column : memory->tok_len;
    uint8_t* const parens = block != NULL ? lengths + column : memory->paren;
    uint32_t* const data = block != NULL ? (uint32_t*)(void*)(parens + column) : memory->data;
    if (tile->cap != 0u)
    {
        const size_t old = (size_t)tile->cap + BUSTER_WF_TILE_SLACK;
        memcpy(kinds, tile->kind_buf0, old);
        memcpy(lengths, tile->tok_len_buf0, old);
        memcpy(parens, tile->paren_buf0, old);
        memcpy(data, tile->base_data, old * sizeof(uint32_t));
    }
    const bool raw = tile->cap != 0u && tile->kind == tile->paren_buf0;
    const bool raw_data = tile->cap != 0u && tile->data == tile->buf1_data;
    tile->semi_buf0 = block != NULL ? (uint64_t*)(void*)block : memory->backing.semis;
    tile->end_buf0 = block != NULL ? (uint64_t*)(void*)(block + mask_bytes) : memory->backing.ends;
    tile->semi_mask = tile->semi_buf0;
    tile->top_end_mask = tile->end_buf0;
    tile->kind_buf0 = kinds;
    tile->tok_len_buf0 = lengths;
    tile->paren_buf0 = parens;
    tile->base_data = data;
    tile->kind = raw ? parens : kinds;
    tile->tok_len = lengths;
    tile->data = raw_data ? tile->buf1_data : data;
    tile->buf1_kind = parens;
    tile->alt_kind = parens;
    tile->cap = room < BUSTER_WF_TILE_FULL ? room : BUSTER_WF_TILE_FULL;
}

// An expansion may leave over as much more as the tile has less room, so that the limit is the same for each unit.
static inline void wf_tile_set_spill(WfEngine* eng)
{
    eng->pp_spill_cap = BUSTER_WF_PP_SPILL_CAP + (BUSTER_WF_TILE_FULL - eng->main_tile->cap);
}

// Gives the columns of the engine's own tile room for NEED tokens. They move with everything in them, so that a caller has to read
// their addresses again.
BUSTER_WF_PRESERVE_FE_COLD
static void wf_tile_grow_cold(WfEngine* eng, uint32_t need)
{
    WfTile* const tile = eng->main_tile;
    if (need > tile->cap && tile->cap < BUSTER_WF_TILE_FULL)
    {
        const uint32_t twice = tile->cap < BUSTER_WF_TILE_MEDIUM ? tile->cap * 2u : 0u;
        const uint32_t room = ((need + need / 4u > twice ? need + need / 4u : twice) + 511u) & ~511u;
        uint8_t* const block = room < BUSTER_WF_TILE_MAX ? (uint8_t*)wf_grow_alloc_cold(eng, wf_tile_block_bytes(room)) : NULL;
        wf_tile_move(tile, block != NULL ? room : BUSTER_WF_TILE_MAX, block, eng->tile_memory);
        wf_tile_set_spill(eng);
    }
}

// The block of the engine's own tile, which nothing reads any more once the whole unit is lowered, and its BYTES: none if it isn't one.
static inline uint8_t* wf_tile_dead_block(const WfEngine* eng, uint64_t* bytes)
{
    const WfTile* const tile = eng->main_tile;
    const bool block = eng->static_front && tile->cap < BUSTER_WF_TILE_FULL;
    *bytes = block ? wf_tile_block_bytes(tile->cap & ~511u) : 0u;
    return block ? (uint8_t*)tile->semi_mask : NULL;
}

static inline void wf_tile_need(WfEngine* eng, uint32_t need)
{
    if (BUSTER_UNLIKELY(need > eng->tile->cap))
    {
        wf_tile_grow_cold(eng, need);
    }
}

// The same for the data of the raw tokens.
BUSTER_WF_PRESERVE_FE_COLD
static void wf_tile_raw_grow_cold(WfEngine* eng, uint32_t need)
{
    WfTile* const tile = eng->main_tile;
    if (need > tile->raw_cap && tile->raw_cap < BUSTER_WF_TILE_FULL)
    {
        uint32_t cap = tile->raw_cap * 2u;
        while (cap < need)
        {
            cap *= 2u;
        }
        uint32_t* to = cap < BUSTER_WF_TILE_MAX ? (uint32_t*)wf_grow_alloc_cold(eng, ((uint64_t)cap + BUSTER_WF_TILE_SLACK) * sizeof(uint32_t)) : NULL;
        if (to == NULL)
        {
            to = (uint32_t*)(void*)(eng->tile_raw + BUSTER_WF_TILE_RAW_SKEW);
            cap = BUSTER_WF_TILE_FULL;
        }
        const bool in_use = tile->data == tile->buf1_data;
        memcpy(to, tile->buf1_data, ((size_t)tile->raw_cap + BUSTER_WF_TILE_SLACK) * sizeof(uint32_t));
        tile->buf1_data = to;
        tile->alt_data = to;
        tile->data = in_use ? to : tile->data;
        tile->raw_cap = cap;
    }
}

// Where the lexer has to stop on its way from COUNT tokens to LIMIT: where the columns that it writes end. They get longer first if
// they are full.
BUSTER_WF_PRESERVE_FE_COLD
static uint32_t wf_tile_lex_room_cold(WfEngine* eng, uint32_t count, uint32_t limit)
{
    const WfTile* const tile = eng->tile;
    const bool raw = tile->data == tile->buf1_data;
    if (count + 64u >= tile->cap)
    {
        wf_tile_grow_cold(eng, limit);
    }
    if (raw && count + 64u >= tile->raw_cap)
    {
        wf_tile_raw_grow_cold(eng, limit);
    }
    const uint32_t room = raw && tile->raw_cap < tile->cap ? tile->raw_cap : tile->cap;
    return limit < room ? limit : room;
}

BUSTER_WF_COLD static bool wf_l2_grow_cold(WfEngine* eng);
BUSTER_WF_COLD static bool wf_member_grow_cold(WfEngine* eng);

// Every table as large as it gets: two threads use them in the pipe, where none may move. Its string pool has the labels at the end.
BUSTER_WF_COLD
static bool wf_promote_all_for_pipe_cold(WfEngine* eng)
{
    bool ok = true;
    while (ok && eng->l2_mask < BUSTER_WF_L2_SETS - 1u)
    {
        ok = wf_l2_grow_cold(eng);
    }
    while (ok && eng->memb_mask < BUSTER_WF_MEMB_MASK)
    {
        ok = wf_member_grow_cold(eng);
    }
    for (uint32_t i = 0u; ok && i < WF_TABLE_KEPT; i += 1u)
    {
        ok = *wf_table_field(eng, wf_tables[i].cap) >= wf_tables[i].most || wf_grow_cold(eng, (WfTableId)i, wf_tables[i].most);
    }
    return ok;
}

static WfPlan wf_plan_of(uint32_t init_flags)
{
    WfPlan plan = WF_PLAN_PLAIN;
    if ((init_flags & BUSTER_WF_INIT_SMALL_UNIT) != 0u)
    {
        plan = WF_PLAN_SMALL;
    }
    else if ((init_flags & BUSTER_WF_INIT_MEDIUM_UNIT) != 0u)
    {
        plan = WF_PLAN_MEDIUM;
    }
    else if ((init_flags & BUSTER_WF_INIT_UNITY) != 0u)
    {
        plan = WF_PLAN_UNITY;
    }
    else if ((init_flags & BUSTER_WF_INIT_LARGE_4M) != 0u)
    {
        plan = WF_PLAN_LARGE_4M;
    }
    else if ((init_flags & BUSTER_WF_INIT_LARGE_SINGLE) != 0u)
    {
        plan = WF_PLAN_LARGE;
    }
    else if ((init_flags & BUSTER_WF_INIT_BATCH) != 0u)
    {
        plan = WF_PLAN_BATCH;
    }
    return plan;
}

// The bytes of the columns that PLAN has in REGION.
static uint64_t wf_region_bytes(WfPlan plan, WfRegion region)
{
    uint64_t bytes = 0u;
    for (uint32_t i = 0u; i < BUSTER_WF_COLUMN_COUNT; i += 1u)
    {
        const WfColumn* const c = &wf_columns[i];
        const uint32_t slack = c->table < WF_TABLE_KEPT ? wf_tables[c->table].slack : 0u;
        bytes += wf_plan_regions[plan][c->class] == region ? ((uint64_t)wf_plan_caps[plan][c->table] + slack) * c->bytes : 0u;
    }
    return bytes;
}

// Its alignment in bytes: a large unit's object and a unity unit's held-back functions start huge pages of their own.
static inline uint64_t wf_column_align(WfPlan plan, const WfColumn* c)
{
    const bool own = c->table == WF_TABLE_ELF_OUT ||
                     (c->table == WF_TABLE_INL_TOK && c->bytes == sizeof(uint32_t) && plan == WF_PLAN_UNITY);
    return own ? BUSTER_WF_HUGE_PAGE : UINT64_C(1) << c->align;
}

static inline void wf_keep_caps(WfEngine* eng, WfPlan plan)
{
    for (uint32_t i = 0u; i < WF_TABLE_KEPT; i += 1u)
    {
        *wf_table_field(eng, wf_tables[i].cap) = wf_plan_caps[plan][i];
    }
}

// Allocates every column as PLAN, one with memory of its own for the uses of tables, says.
static bool wf_allocate_columns(WfEngine* eng, WfPlan plan, WfSlab* const* regions)
{
    bool ok = true;
    wf_keep_caps(eng, plan);
    for (uint32_t i = 0u; i < BUSTER_WF_COLUMN_COUNT; i += 1u)
    {
        const WfColumn* const c = &wf_columns[i];
        const uint32_t slack = c->table < WF_TABLE_KEPT ? wf_tables[c->table].slack : 0u;
        const uint64_t bytes = ((uint64_t)wf_plan_caps[plan][c->table] + slack) * c->bytes;
        void* const at = wf_slab_alloc(regions[wf_plan_regions[plan][c->class]], bytes, bytes != 0u ? wf_column_align(plan, c) : 1u);
        memcpy((uint8_t*)eng + (size_t)c->at * 8u, &at, sizeof(at));
        ok = ok && at != NULL;
    }
    return ok;
}

static inline void wf_place_fields(WfEngine* eng, const uint16_t* fields, const uint32_t* places, uint32_t count, uint8_t* base)
{
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        uint8_t* const at = base + places[i];
        memcpy((uint8_t*)eng + (size_t)fields[i] * 8u, &at, sizeof(at));
    }
}

// Places the columns of a unit that is compiled alone. Returns the bytes at FRONT that they take.
static uint32_t wf_place_front(WfEngine* eng, WfPlan plan, uint8_t* front, uint8_t* reserve)
{
    static const uint32_t bytes[2] = {
        [WF_PLAN_SMALL] = sizeof(WfFrontSmall),
        [WF_PLAN_MEDIUM] = sizeof(WfFrontMedium),
    };
    wf_keep_caps(eng, plan);
    wf_place_fields(eng, wf_front_fields, wf_front_places[plan], BUSTER_WF_FRONT_COLUMN_COUNT, front);
    wf_place_fields(eng, wf_reserve_fields, wf_reserve_places, BUSTER_WF_RESERVE_COLUMN_COUNT, reserve);
    return bytes[plan];
}
