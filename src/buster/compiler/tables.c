// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The engine's tables: what each has, how large it starts for an input and where it lies. memory.c makes them grow.
//
// A table is one or more columns with the same capacity. BUSTER_WF_TABLES has those that the engine keeps the capacity of, and says
// how they grow. BUSTER_WF_COLUMNS has every column in the order in which they are allocated. wf_plan_caps says how large a table starts
// under each plan (wf_plan_of chooses one by the input), and wf_plan_regions where a column lies, by its class.
#pragma once

#define BUSTER_WF_MAX_SWITCH_CASES 2048u
#define BUSTER_WF_RODATA_BYTES (8u << 20)

// NAME, the fields with its capacity and with how many entries are in use, once more the latter or another that can be larger, whether these are numbered from 1 on, the entries behind the
// capacity that a vector store may reach, how many doublings a step has, and the least and the most that it grows to. A table whose
// most is 0 has the room that it starts with.
#define BUSTER_WF_TABLES(X) \
    X(IDENT, ident_cap, ident_count, ident_count, 1u, 0u, 1u, 0u, BUSTER_WF_MAX_IDENTS) \
    X(IDENT_WORD, ident_word_cap, ident_word_cap, ident_word_cap, 0u, 0u, 1u, 0u, BUSTER_WF_MAX_IDENTS / 64u) \
    X(MACRO, macro_cap, macro_count, macro_count, 1u, 0u, 1u, 16384u, BUSTER_WF_MAX_MACROS) \
    X(STR_POOL, str_pool_cap, str_pool_used, str_pool_used, 0u, 0u, 1u, 512u << 10, BUSTER_WF_STR_POOL_MOST) \
    X(RELOC, reloc_cap, reloc_count, reloc_count, 0u, 16u, 1u, 0u, BUSTER_WF_MAX_RELOCS) \
    X(DATA_RELOC, data_reloc_cap, data_reloc_count, data_reloc_count, 0u, 0u, 1u, 256u, BUSTER_WF_DATA_RELOC_MAX) \
    X(PATCH, patch_cap, patch_count, patch_count, 0u, 16u, 2u, 32768u, BUSTER_WF_MAX_PATCHES) \
    X(SYM, sym_cap, sym_count, sym_count, 0u, 0u, 2u, 16384u, BUSTER_WF_MAX_SYMS) \
    X(FN_SIG, fn_sig_cap, fn_sig_count, fn_sig_count, 1u, 0u, 1u, 0u, BUSTER_WF_MAX_FN_SIGS) \
    X(LAZY_PROTO, lazy_proto_cap, lazy_proto_count, lazy_proto_count, 1u, 0u, 1u, BUSTER_WF_MAX_FN_SIGS, BUSTER_WF_MAX_FN_SIGS) \
    X(STRUCT, struct_cap, struct_count, struct_count, 1u, 0u, 1u, 0u, BUSTER_WF_MAX_STRUCTS) \
    X(STRUCT_FIELD, struct_field_cap, struct_field_count, struct_field_count, 1u, 0u, 1u, 0u, 65536u) \
    X(PP_TOK, pp_tok_cap, pp_tok_used, pp_tok_used, 0u, 64u, 1u, 0u, 1048576u) \
    X(LAZY_TOK, lazy_tok_cap, lazy_tok_used, lazy_tok_used, 0u, 64u, 1u, 0u, 524288u) \
    X(PP_TMPL, pp_tmpl_cap, pp_tmpl_used, pp_tmpl_used, 0u, 0u, 2u, 4096u, 16384u) \
    X(PP_BC, pp_bc_cap, pp_bc_used, pp_bc_used, 0u, 0u, 2u, 16384u, 131072u) \
    X(PP_PLAN_DEP, pp_plan_dep_cap, pp_plan_dep_used, pp_plan_dep_used, 0u, 0u, 2u, 16384u, 131072u) \
    X(LABEL_OFF, label_off_cap, label_off_cap, label_off_cap, 0u, 1u, 1u, 0u, BUSTER_WF_LABEL_OFF_CAP) \
    X(I64, i64_cap, i64_count, i64_count, 0u, 0u, 1u, 0u, BUSTER_WF_MAX_I64_POOL) \
    X(F64, f64_cap, f64_count, f64_count, 0u, 0u, 1u, 0u, BUSTER_WF_F64_POOL_MAX) \
    X(ARRAY, arr_cap, arr_count, arr_count, 1u, 0u, 1u, 0u, BUSTER_WF_MAX_ARRAYS) \
    X(SWITCH_CASE, switch_case_cap, switch_case_count, switch_case_count, 0u, 0u, 1u, 0u, BUSTER_WF_MAX_SWITCH_CASES) \
    X(ENUM_CONST, enum_const_cap, enum_const_count, enum_const_count, 0u, 0u, 1u, 0u, BUSTER_WF_MAX_ENUM_POOL) \
    X(QFN, qfn_cap, qfn_count, qfn_count, 0u, 0u, 1u, 0u, BUSTER_WF_MAX_QFN) \
    X(QFN_PARAM, qfn_param_cap, qfn_pused, qfn_pused, 0u, 0u, 1u, 0u, BUSTER_WF_MAX_QFN_PARAMS) \
    X(LATE_NAME, late_name_cap, late_name_count, late_name_count, 0u, 64u, 1u, 0u, 2u * BUSTER_WF_MAX_IDENTS) \
    X(VFS, vfs_cap, vfs_count, vfs_count, 0u, 0u, 1u, 0u, BUSTER_WF_MAX_VFS_HDRS) \
    X(HDR, hdr_cap, hdr_cache_count, hdr_ang_count, 0u, 0u, 1u, 0u, BUSTER_WF_MAX_HDR_CACHE) \
    X(LINK_LOG, link_log_cap, link_log_count, link_log_count, 0u, 0u, 1u, 0u, BUSTER_WF_LINK_LOG_CAP) \
    X(CONST_OBJECT, const_object_cap, const_object_count, const_object_count, 0u, 0u, 1u, 0u, BUSTER_WF_MAX_CONST_OBJECTS) \
    X(FN_SIG_EXT, fn_sig_ext_cap, fn_sig_ext_used, fn_sig_ext_used, 0u, 8u, 1u, 0u, BUSTER_WF_FN_SIG_EXT_CAP) \
    X(HIDDEN_NAME, hidden_name_cap, hidden_name_count, hidden_name_count, 0u, 0u, 1u, 0u, BUSTER_WF_MAX_HIDDEN) \
    X(HIDDEN_TAG, hidden_tag_cap, hidden_tag_count, hidden_tag_count, 0u, 0u, 1u, 0u, BUSTER_WF_MAX_HIDDEN) \
    X(INL_DEF, inl_def_cap, inl_def_count, inl_def_count, 0u, 0u, 2u, 16384u, 65536u) \
    X(INL_TOK, inl_tok_cap, inl_tok_used, inl_data_used, 0u, 0u, 1u, 524288u, 4194304u) \
    X(INL_KIND, inl_kind_cap, inl_tok_used, inl_tok_used, 0u, 0u, 1u, 524288u, 4194304u) \
    X(INL_PARAM, inl_param_cap, inl_param_used, inl_param_used, 0u, 0u, 0u, 0u, 0u) \
    X(PP_PARAM, pp_param_cap, pp_param_used, pp_param_used, 0u, 0u, 0u, 0u, 0u) \
    X(PP_WORK, pp_work_cap, pp_work_cap, pp_work_cap, 0u, 0u, 0u, 0u, 0u) \
    X(PP_SPILL, pp_spill_cap, pp_spill_tail, pp_spill_tail, 0u, 0u, 0u, 0u, 0u) \
    X(DATA, data_cap, data_used, data_used, 0u, 0u, 0u, 0u, 0u) \
    X(RODATA, rodata_cap, rodata_used, rodata_used, 0u, 0u, 0u, 0u, 0u) \
    X(TDATA, tdata_cap, tdata_used, tdata_used, 0u, 0u, 0u, 0u, 0u) \
    X(RAW_BYTES, raw_bytes_cap, raw_bytes_count, raw_bytes_count, 0u, 0u, 0u, 0u, 0u) \
    X(RAW_BYTE_BUF, raw_byte_buf_cap, raw_byte_buf_used, raw_byte_buf_used, 0u, 0u, 0u, 0u, 0u) \
    X(ELF_WINDOW, elf_window_cap, elf_window_cap, elf_window_cap, 0u, 0u, 0u, 0u, 0u) \
    X(ELF_OUT, elf_out_cap, elf_out_size, elf_out_size, 0u, 0u, 0u, 0u, 0u)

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
    X(INIT_STACK) \
    X(RO_STR)

static const WfTable wf_tables[WF_TABLE_KEPT] = {
#define BUSTER_WF_X(name, cap_field, used_field, also_field, from1_, slack_, shift_, least_, most_) \
    [WF_TABLE_##name] = {                                                               \
        .least = (least_),                                                              \
        .most = (most_),                                                                \
        .cap = (uint16_t)(offsetof(WfEngine, cap_field) / 4u),                          \
        .used = (uint16_t)(offsetof(WfEngine, used_field) / 4u),                        \
        .also = (uint16_t)(offsetof(WfEngine, also_field) / 4u),                        \
        .from1 = (from1_),                                                              \
        .slack = (slack_),                                                              \
        .shift = (shift_),                                                              \
    },
    BUSTER_WF_TABLES(BUSTER_WF_X)
#undef BUSTER_WF_X
};
#define BUSTER_WF_X(name, cap_field, used_field, also_field, from1_, slack_, shift_, least_, most_)                                       \
    _Static_assert(offsetof(WfEngine, cap_field) < 262144u && offsetof(WfEngine, used_field) < 262144u && offsetof(WfEngine, also_field) < 262144u &&                     \
                       sizeof(((WfEngine*)0)->cap_field) == 4u && sizeof(((WfEngine*)0)->used_field) == 4u, #name " fields"); \
    _Static_assert((slack_) < 256u, #name " slack");
BUSTER_WF_TABLES(BUSTER_WF_X)
#undef BUSTER_WF_X

// Where a column can lie.
typedef enum WfRegion : uint8_t
{
    WF_REGION_SLAB,   // 4 KiB pages that are there once they are touched
    WF_REGION_SHARED, // the huge pages in front of the headers' text, which goes on behind the tables
    WF_REGION_FIRST,  // the first huge page of the static front, which has the stack and the engine too, or one of its own without a front
    WF_REGION_COUNT,
} WfRegion;

// What decides where a column lies.
typedef enum WfClass : uint8_t
{
    WF_CLASS_SLAB,    // what has room for more than a unit will touch
    WF_CLASS_HOT,     // the hash tables of names, which are twice as large in a unity unit
    WF_CLASS_FIRST,
    WF_CLASS_MEMBERS, // and L2: of these the first huge page has room for either
    WF_CLASS_DENSE,
    WF_CLASS_DIRTY,   // the lists of what a batch has to clear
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
    WF_PLAN_UNITY_LARGE,
    WF_PLAN_BATCH,
    WF_PLAN_BATCH_LARGE,  // of BUSTER_WF_BATCH_LARGE files or more
    WF_PLAN_COUNT,
} WfPlan;

// TABLE, the engine's field, its element's bytes, the class and log2 of the alignment. In the order of the allocations.
#define BUSTER_WF_COLUMNS(X)                                                     \
    X(T1S, t1s_sets, sizeof(WfT1Set8), HOT, 6)                                   \
    X(T1, t1_sets, sizeof(WfT1Set), HOT, 6)                                      \
    X(MEMBER_L1, member_l1, sizeof(WfMemberCache), FIRST, 6)                     \
    X(L2, l2_idents, sizeof(WfL2Set), MEMBERS, 6)                                \
    X(MEMBERS, members, sizeof(WfMemberSet), MEMBERS, 6)                         \
    X(VFS_HT, vfs_ht, sizeof(uint16_t), FIRST, 6)                                \
    X(LABEL_OFF, label_off, sizeof(uint32_t), FIRST, 6)                          \
    X(T1_LONG, t1_long, sizeof(WfT1LongEntry), FIRST, 6)                         \
    X(HDR, hdr_cache, sizeof(WfHdrCacheEntry), DENSE, 6)                         \
    X(HDR_HT, hdr_ino_ht, sizeof(uint16_t), DENSE, 6)                            \
    X(HDR, hdr_ino_slots, sizeof(uint16_t), DENSE, 6)                            \
    X(HDR_HT, hdr_ang_ht, sizeof(uint16_t), DENSE, 6)                            \
    X(HDR, hdr_ang_slots, sizeof(uint16_t), DENSE, 6)                            \
    X(VFS_HT, vfs_ino_ht, sizeof(uint16_t), DENSE, 6)                            \
    X(CUR_DIR, cur_dir_blooms, sizeof(WfCurDirBloom), DENSE, 6)                  \
    X(CUR_DIR, cur_dir_paths, BUSTER_WF_CUR_DIR_PATH_MAX, DENSE, 6)              \
    X(SWITCH_CASE, switch_cases, sizeof(WfSwitchCase), DENSE, 6)                 \
    X(ARRAY, arr_info, sizeof(WfArrayInfo), DENSE, 6)                            \
    X(ARRAY_HT, arr_ht, sizeof(uint16_t), DENSE, 6)                              \
    X(ARRAY, arr_ht_slots, sizeof(uint16_t), DENSE, 6)                           \
    X(IDENT_WORD, pp_plan_dep_bits, sizeof(uint64_t), DENSE, 6)                  \
    X(TILE, tile_memory, 64u, SLAB, 6)                                           \
    X(FN_SIG, fn_sigs, sizeof(WfFnSig), DENSE, 6)                                \
    X(QFN, qfn, sizeof(WfFnJob), DENSE, 6)                                       \
    X(QFN_PARAM, qfn_pids, sizeof(uint32_t), DENSE, 6)                           \
    X(QFN_PARAM, qfn_ptys, sizeof(uint32_t), DENSE, 6)                           \
    X(STRUCT, structs, sizeof(WfStructInfo), DENSE, 6)                           \
    X(F64, f64_pool, sizeof(uint64_t), DENSE, 6)                                 \
    X(F64, f64_src, sizeof(uint64_t), DENSE, 6)                                  \
    X(F64, f64_kind, sizeof(uint8_t), DENSE, 6)                                  \
    X(F64, f64_ld_hi, sizeof(uint16_t), DENSE, 6)                                \
    X(PATCH, patches, sizeof(WfBranchPatch), DENSE, 6)                           \
    X(SYM, syms, sizeof(WfObjSym), DENSE, 6)                                     \
    X(SYM, sym_remap, sizeof(uint32_t), DENSE, 6)                                \
    X(STRUCT_FIELD, struct_fields, sizeof(WfStructField), DENSE, 6)              \
    X(I64, i64_pool, sizeof(uint64_t), DENSE, 6)                                 \
    X(I64, i64_src, sizeof(uint64_t), DENSE, 6)                                  \
    X(I64, i64_type, sizeof(uint32_t), DENSE, 6)                                 \
    X(I64, i64_is_ll, sizeof(uint8_t), DENSE, 6)                                 \
    X(STR_POOL, str_pool, 1u, DENSE, 6)                                          \
    X(PP_TOK, pp_tok_kind, sizeof(uint8_t), DENSE, 6)                            \
    X(PP_TOK, pp_tok_len, sizeof(uint8_t), DENSE, 6)                             \
    X(PP_TOK, pp_tok_flags, sizeof(uint8_t), DENSE, 6)                           \
    X(PP_TOK, pp_tok_data, sizeof(uint32_t), DENSE, 6)                           \
    X(PP_PARAM, pp_param_ids, sizeof(uint32_t), SLAB, 6)                         \
    X(PP_HS, pp_hs_memory, sizeof(uint32_t), SLAB, 6)                            \
    X(PP_PLAN_DEP, pp_plan_deps, sizeof(WfPlanDep), DENSE, 6)                    \
    X(PP_TMPL, pp_tmpls, sizeof(WfPpTmpl), DENSE, 6)                             \
    X(PP_BC, pp_bc, sizeof(uint32_t), DENSE, 6)                                  \
    X(PP_WORK, pp_work_in, sizeof(WfPpTok), SLAB, 6)                             \
    X(PP_WORK, pp_work_out, sizeof(WfPpTok), SLAB, 6)                            \
    X(PP_SPILL, pp_spill, sizeof(WfPpTok), SLAB, 6)                              \
    X(TILE_RAW, tile_raw, 64u, SLAB, 6)                                          \
    X(DATA, data_sec, 1u, SLAB, 21)                                              \
    X(RAW_BYTES, raw_bytes, sizeof(WfRawBytes), DENSE, 6)                        \
    X(RAW_BYTE_BUF, raw_byte_buf, 1u, SLAB, 21)                                  \
    X(STRUCT, lazy_structs, sizeof(WfLazyStruct), DENSE, 6)                      \
    X(LAZY_PROTO, lazy_protos, sizeof(WfLazyProto), DENSE, 6)                    \
    X(LAZY_TOK, lazy_tok_k, sizeof(uint8_t), DENSE, 6)                           \
    X(LAZY_TOK, lazy_tok_d, sizeof(uint32_t), DENSE, 6)                          \
    X(TILE, lazy_tile_memory, 64u, SLAB, 12)                                     \
    X(HIDDEN_NAME, hidden_names, sizeof(WfUndo), DENSE, 6)                       \
    X(HIDDEN_NAME, hidden_at, sizeof(uint32_t), DENSE, 6)                        \
    X(HIDDEN_TAG, hidden_tags, sizeof(WfTagUndo), DENSE, 6)                      \
    X(LINK_LOG, link_log, sizeof(uint32_t), DENSE, 6)                            \
    X(IDENT, ident_link, sizeof(uint16_t), DENSE, 6)                             \
    X(CONST_OBJECT, const_syms, sizeof(uint32_t), DENSE, 6)                      \
    X(CONST_OBJECT, const_objects, sizeof(WfConstObject), DENSE, 6)              \
    X(FN_SIG_EXT, fn_sig_ext_words, sizeof(uint32_t), DENSE, 6)                  \
    X(SYM_DIRTY, sym_dirty_ids, sizeof(uint32_t), DIRTY, 6)                      \
    X(TAG_DIRTY, tag_dirty_ids, sizeof(uint32_t), DIRTY, 6)                      \
    X(FS_DIRTY, bind_dirty_ids, sizeof(uint32_t), DIRTY, 6)                      \
    X(FS_DIRTY, ty_extra_dirty_ids, sizeof(uint32_t), DIRTY, 6)                  \
    X(TAG_DIRTY, asm_dirty_ids, sizeof(uint32_t), DIRTY, 6)                      \
    X(TDATA, tdata, 1u, SLAB, 6)                                                 \
    X(DATA_RELOC, data_relocs, sizeof(WfObjReloc), DENSE, 6)                     \
    X(VFS, vfs_entries, sizeof(WfVfsEntry), DENSE, 6)                            \
    X(PREDEF_SNAP, predef_snap, 64u, DIRTY, 6)                                   \
    X(RODATA, rodata, 1u, SLAB, 6)                                               \
    X(ELF_OUT, elf_slab_out, 1u, SLAB, 12)                                       \
    X(INL_DEF, inl_defs, sizeof(WfDeferredInline), DENSE, 6)                     \
    X(INL_DEF, inl_names, sizeof(uint32_t), DENSE, 6)                            \
    X(INL_PARAM, inl_param_ids, sizeof(uint32_t), SLAB, 6)                       \
    X(INL_PARAM, inl_param_types, sizeof(uint32_t), SLAB, 6)                     \
    X(INL_TOK, inl_data, sizeof(uint32_t), DENSE, 6)                             \
    X(INL_KIND, inl_kind, sizeof(uint8_t), DENSE, 6)                             \
    X(TILE_BLOCK, tile_block, 64u, DENSE, 6)                                     \
    X(SLICES, lazy_slices, 64u, DENSE, 6)                                        \
    X(IDENT, ident_ty_extra, sizeof(uint16_t), DENSE, 6)                         \
    X(IDENT, ident_str_len, sizeof(uint16_t), DENSE, 6)                          \
    X(IDENT, ident_str_off, sizeof(uint32_t), DENSE, 6)                          \
    X(IDENT, ident_sym_idx, sizeof(uint32_t), DENSE, 6)                          \
    X(IDENT, tag_struct_id, sizeof(uint32_t), DENSE, 6)                          \
    X(IDENT, macro_of_ident, sizeof(uint16_t), DENSE, 6)                         \
    X(IDENT, ident_mac_ver, sizeof(uint32_t), DENSE, 6)                          \
    X(IDENT, binds, sizeof(WfBind), DENSE, 6)                                    \
    X(IDENT, mac_fast_id, sizeof(WfMacFast), DENSE, 6)                           \
    X(IDENT, ident_asm_off, sizeof(uint32_t), DENSE, 6)                          \
    X(IDENT, fn_proto_idx, sizeof(uint16_t), DENSE, 6)                           \
    X(MACRO, macro_def_hash, sizeof(uint64_t), DENSE, 6)                         \
    X(MACRO, macros, sizeof(WfMacro), DENSE, 6)                                  \
    X(MACRO, mac_fast, sizeof(WfMacFast), DENSE, 6)                              \
    X(MACRO, macro_ident_id, sizeof(uint32_t), DENSE, 6)                         \
    X(MACRO, macro_pdep, sizeof(uint32_t), DENSE, 6)                             \
    X(MACRO, macro_raw_span, sizeof(uint64_t), SLAB, 6)                          \
    X(LATE, late_defs, sizeof(WfLateDef), DENSE, 6)                              \
    X(LATE_ROWS, late_rows, sizeof(uint32_t), DENSE, 6)                          \
    X(RELOC, relocs, sizeof(WfObjReloc), DENSE, 6)                               \
    X(ENUM_CONST, enum_const_pool, sizeof(uint64_t), SLAB, 6)                    \
    X(TYPES, types, 4096u, SLAB, 12)                                             \
    X(CONSTANTS, constants, 4096u, SLAB, 12)                                     \
    X(INIT_STACK, init_stack, 4096u, SLAB, 12)                                   \
    X(RO_STR, ro_str_memory, 1u, SLAB, 12)                                       \
    X(ELF_WINDOW, elf_window, 1u, SLAB, 6)                                       \
    X(LATE_NAME, late_names, sizeof(WfLateName), DENSE, 6)                       \
    X(LATE_NAME, late_ids, sizeof(uint32_t), DENSE, 6)                           \
    X(LATE_NAME, late_behind, sizeof(uint32_t), DENSE, 6)                        \
    X(LATE_NAME, late_hidden, sizeof(uint32_t), DENSE, 6)                        \
    X(LATE_NAME, late_least, sizeof(uint8_t), DENSE, 6)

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

static const WfMemoryMap wf_memory_map = {
    .tables = wf_tables,
    .columns = wf_columns,
    .column_count = BUSTER_WF_COLUMN_COUNT,
};

// How many entries each table starts with: X(table, small, medium, plain, large, large_4m, unity, batch), or the same under
// every plan. Those of the first two hold what nine in ten such files need: the c-testsuite's, musl's and Lua's.
#define BUSTER_WF_CAPS(X, EVERY) \
    X(IDENT, 512u, 2560u, 16384u, 10240u, 16384u, 36864u, 73728u, 4096u, 15360u) \
    X(MACRO, 320u, 960u, 5632u, 4608u, 5632u, 9216u, 24576u, 1536u, 4928u) \
    /* The #defines that wait for their names (wf_late_define). A small unit has no headers, a batch keeps its headers' macros from file \
       to file, and a large unit uses so many of them that nothing is saved. */ \
    X(LATE, 4u, 2048u, 0u, 0u, 0u, 0u, 0u, 0u, 0u) \
    X(LATE_ROWS, 16u, 4096u, 0u, 0u, 0u, 0u, 0u, 0u, 0u) \
    X(STR_POOL, 8u << 10, 24u << 10, 196u << 10, 49152u, 49152u, 229376u, 540672u, 56u << 10, 184u << 10) \
    X(RELOC, 48u, 512u, 3072u, 8192u, 16384u, 13824u, 71680u, 1024u, 1024u) \
    X(DATA_RELOC, 16u, 128u, 512u, 1024u, 2048u, 1024u, 9216u, 256u, 256u) \
    X(PATCH, 48u, 752u, 4096u, 4096u, 6144u, 4096u, 4096u, 1536u, 1536u) \
    X(SYM, 32u, 256u, 1024u, 2048u, 3072u, 2176u, 4096u, 512u, 512u) \
    X(FN_SIG, 8u, 64u, 512u, 512u, 768u, 2304u, 3840u, 256u, 256u) \
    X(LAZY_PROTO, 16u, 832u, 2048u, 2048u, 3584u, 10240u, 12288u, 1024u, 1024u) \
    X(STRUCT, 16u, 128u, 512u, 512u, 512u, 1536u, 2560u, 256u, 256u) \
    X(STRUCT_FIELD, 32u, 384u, 1024u, 1024u, 2560u, 4352u, 9216u, 512u, 512u) \
    X(PP_TOK, 256u, 5120u, 16384u, 8192u, 14336u, 62464u, 90112u, 8192u, 32768u) \
    X(LAZY_TOK, 64u, 1024u, 8192u, 16384u, 36864u, 86016u, 122880u, 4096u, 5120u) \
    X(PP_TMPL, 8u, 128u, 256u, 256u, 384u, 768u, 1152u, 256u, 1664u) \
    X(PP_BC, 32u, 1024u, 2048u, 2304u, 6144u, 19456u, 25600u, 2560u, 7168u) \
    X(PP_PLAN_DEP, 32u, 1024u, 2048u, 2048u, 3072u, 7936u, 11776u, 1024u, 7936u) \
    X(LABEL_OFF, 128u, 2048u, BUSTER_WF_LABEL_OFF_CAP, BUSTER_WF_LABEL_OFF_CAP, BUSTER_WF_LABEL_OFF_CAP, BUSTER_WF_LABEL_OFF_CAP, BUSTER_WF_LABEL_OFF_CAP, BUSTER_WF_LABEL_OFF_CAP, BUSTER_WF_LABEL_OFF_CAP) \
    X(INL_DEF, 8u, 64u, 256u, 256u, 256u, 8192u, 9216u, 64u, 64u) \
    X(INL_TOK, 4194304u, 4194304u, 4096u, 4096u, 4096u, 524288u, 1097728u, 1280u, 1280u) \
    X(INL_KIND, 4194304u, 4194304u, 4096u, 4096u, 4096u, 0u, 0u, 1280u, 1280u) \
    X(T1S, 64u, 1024u, 1u << 12, 1u << 12, 1u << 12, 1u << 13, 1u << 13, 1u << 12, 1u << 12) \
    X(T1, 64u, 2048u, 1u << 14, 1u << 14, 1u << 14, 1u << 15, 1u << 15, 1u << 13, 1u << 14) \
    X(T1_LONG, 64u, 128u, BUSTER_WF_T1L_SIZE, BUSTER_WF_T1L_SIZE, BUSTER_WF_T1L_SIZE, BUSTER_WF_T1L_UNITY_SIZE, BUSTER_WF_T1L_UNITY_SIZE, BUSTER_WF_T1L_SIZE, BUSTER_WF_T1L_SIZE) \
    X(L2, 64u, 128u, BUSTER_WF_L2_SETS, BUSTER_WF_L2_SETS, BUSTER_WF_L2_SETS, BUSTER_WF_L2_SETS, BUSTER_WF_L2_SETS, BUSTER_WF_L2_SETS, BUSTER_WF_L2_SETS) \
    X(MEMBERS, 64u, 256u, 1024u, 1024u, 2048u, BUSTER_WF_MEMB_START_SETS, BUSTER_WF_MEMB_START_SETS, 1024u, 1024u) \
    X(MEMBER_L1, 128u, 1024u, BUSTER_WF_MEMB_L1_SIZE, BUSTER_WF_MEMB_L1_SIZE, BUSTER_WF_MEMB_L1_SIZE, BUSTER_WF_MEMB_L1_SIZE, BUSTER_WF_MEMB_L1_SIZE, BUSTER_WF_MEMB_L1_SIZE, BUSTER_WF_MEMB_L1_SIZE) \
    X(VFS_HT, 64u, 512u, BUSTER_WF_VFS_HT_SIZE, BUSTER_WF_VFS_HT_SIZE, BUSTER_WF_VFS_HT_SIZE, BUSTER_WF_VFS_HT_SIZE, BUSTER_WF_VFS_HT_SIZE, BUSTER_WF_VFS_HT_SIZE, BUSTER_WF_VFS_HT_SIZE) \
    X(VFS, 16u, 160u, 512u, 256u, 256u, 704u, 1024u, 160u, 400u) \
    X(HDR, 16u, 160u, 512u, 256u, 256u, 704u, BUSTER_WF_MAX_HDR_CACHE, 160u, 160u) \
    EVERY(HDR_HT, BUSTER_WF_HDR_HT_SIZE) \
    X(CUR_DIR, 8u, 32u, BUSTER_WF_CUR_DIR_SLOTS, BUSTER_WF_CUR_DIR_SLOTS, BUSTER_WF_CUR_DIR_SLOTS, BUSTER_WF_CUR_DIR_SLOTS, BUSTER_WF_CUR_DIR_SLOTS, BUSTER_WF_CUR_DIR_SLOTS, BUSTER_WF_CUR_DIR_SLOTS) \
    X(SWITCH_CASE, 16u, 128u, 512u, 512u, 512u, 768u, 768u, 256u, 256u) \
    X(ARRAY, 16u, 128u, BUSTER_WF_MAX_ARRAYS, BUSTER_WF_MAX_ARRAYS, BUSTER_WF_MAX_ARRAYS, 512u, BUSTER_WF_MAX_ARRAYS, 512u, 512u) \
    EVERY(ARRAY_HT, BUSTER_WF_ARRAY_SLOTS) \
    X(IDENT_WORD, 8u, 40u, BUSTER_WF_MAX_IDENTS / 64u, BUSTER_WF_MAX_IDENTS / 64u, BUSTER_WF_MAX_IDENTS / 64u, BUSTER_WF_MAX_IDENTS / 64u, BUSTER_WF_MAX_IDENTS / 64u, BUSTER_WF_MAX_IDENTS / 64u, BUSTER_WF_MAX_IDENTS / 64u) /* one for 64 of IDENT's */ \
    EVERY(TILE, sizeof(WfTileMemory) / 64u) \
    EVERY(TILE_RAW, BUSTER_WF_TILE_RAW_BYTES / 64u) \
    X(TILE_BLOCK, BUSTER_WF_TILE_BLOCK(BUSTER_WF_TILE_SMALL), BUSTER_WF_TILE_BLOCK(BUSTER_WF_TILE_MEDIUM), BUSTER_WF_TILE_BLOCK(BUSTER_WF_TILE_LARGE), BUSTER_WF_TILE_BLOCK(BUSTER_WF_TILE_LARGE), BUSTER_WF_TILE_BLOCK(BUSTER_WF_TILE_LARGE), BUSTER_WF_TILE_BLOCK(BUSTER_WF_TILE_UNITY), BUSTER_WF_TILE_BLOCK(BUSTER_WF_TILE_UNITY_LARGE), BUSTER_WF_TILE_BLOCK(BUSTER_WF_TILE_BATCH), BUSTER_WF_TILE_BLOCK(BUSTER_WF_TILE_BATCH_LARGE)) \
    X(SLICES, sizeof(WfTileSlices) / 64u, sizeof(WfTileSlices) / 64u, sizeof(WfTileSlices) / 64u, sizeof(WfTileSlices) / 64u, sizeof(WfTileSlices) / 64u, sizeof(WfTileSlices) / 64u, sizeof(WfTileSlices) / 64u, sizeof(WfTileSlices) / 64u, sizeof(WfTileSlices) / 64u) \
    X(ELF_WINDOW, 0u, 40u << 10, 0u, 0u, 0u, 0u, 0u, 0u, 0u) \
    X(QFN, 8u, 128u, BUSTER_WF_MAX_QFN, BUSTER_WF_MAX_QFN, BUSTER_WF_MAX_QFN, BUSTER_WF_MAX_QFN, BUSTER_WF_MAX_QFN, 256u, 256u) \
    X(QFN_PARAM, 256u, 1024u, BUSTER_WF_MAX_QFN_PARAMS, BUSTER_WF_MAX_QFN_PARAMS, BUSTER_WF_MAX_QFN_PARAMS, BUSTER_WF_MAX_QFN_PARAMS, BUSTER_WF_MAX_QFN_PARAMS, BUSTER_WF_MAX_QFN_PARAMS, BUSTER_WF_MAX_QFN_PARAMS) \
    X(LATE_NAME, 16u, 128u, 512u, 512u, 512u, 2048u, 4096u, 256u, 256u) \
    X(I64, 32u, 64u, 1024u, 512u, 512u, 1024u, 1024u, 512u, 1024u) \
    X(F64, 24u, 32u, 256u, 256u, 256u, 512u, 1792u, 128u, 1024u) \
    X(ENUM_CONST, 16u, 64u, BUSTER_WF_MAX_ENUM_POOL, BUSTER_WF_MAX_ENUM_POOL, BUSTER_WF_MAX_ENUM_POOL, BUSTER_WF_MAX_ENUM_POOL, BUSTER_WF_MAX_ENUM_POOL, BUSTER_WF_MAX_ENUM_POOL, BUSTER_WF_MAX_ENUM_POOL) \
    X(HIDDEN_NAME, 16u, 128u, 512u, 512u, 512u, 512u, 512u, 256u, 256u) \
    X(HIDDEN_TAG, 8u, 16u, 64u, 64u, 64u, 64u, 64u, 64u, 64u) \
    X(LINK_LOG, 8u, 192u, 1024u, 512u, 1024u, 1024u, 1024u, 1024u, 1024u) \
    X(CONST_OBJECT, 4u, 32u, 256u, 256u, 256u, 512u, 640u, 128u, 128u) \
    X(FN_SIG_EXT, 32u, 320u, 2048u, 2048u, 6144u, 1024u, 2048u, 1024u, 1024u) \
    EVERY(SYM_DIRTY, 2048u) \
    EVERY(TAG_DIRTY, 1024u) \
    EVERY(FS_DIRTY, 4098u) /* wf_fs_note_dirty writes the slot of a full list's count too, 4,096 or 4,097 */ \
    EVERY(PREDEF_SNAP, sizeof(WfPredefSnap) / 64u) \
    EVERY(TYPES, sizeof(WfTypeTables) / 4096u) \
    EVERY(CONSTANTS, sizeof(WfConstTables) / 4096u) \
    EVERY(INIT_STACK, sizeof(WfInitStack) / 4096u) \
    EVERY(RO_STR, BUSTER_WF_RO_STR_SLAB_BYTES) \
    EVERY(INL_PARAM, 262144u) \
    EVERY(PP_PARAM, 131072u) \
    EVERY(PP_HS, BUSTER_WF_PP_HS_CAP) \
    EVERY(PP_WORK, BUSTER_WF_PP_WORK_CAP) \
    EVERY(PP_SPILL, 262144u) \
    EVERY(DATA, BUSTER_WF_DATA_CAP) \
    EVERY(RODATA, BUSTER_WF_RODATA_BYTES) \
    EVERY(TDATA, 256u << 10) \
    EVERY(RAW_BYTES, 4096u) \
    EVERY(RAW_BYTE_BUF, 8u << 20) \
    /* A batch's lies behind its shared huge page (wf_engine_init_ex). */ \
    X(ELF_OUT, BUSTER_WF_ELF_OUT_BYTES, BUSTER_WF_ELF_OUT_BYTES, BUSTER_WF_ELF_OUT_BYTES, BUSTER_WF_ELF_OUT_BYTES, BUSTER_WF_ELF_OUT_BYTES, BUSTER_WF_ELF_OUT_BYTES, BUSTER_WF_ELF_OUT_BYTES, 0u, 0u)

enum
{
#define BUSTER_WF_X(table, small, medium, plain, large, large_4m, unity, unity_large, batch, batch_large) \
    WF_CAP_SMALL_##table = (small),                                                           \
    WF_CAP_MEDIUM_##table = (medium),
#define BUSTER_WF_EVERY(table, n) BUSTER_WF_X(table, n, n, n, n, n, n, n, n, n)
    BUSTER_WF_CAPS(BUSTER_WF_X, BUSTER_WF_EVERY)
#undef BUSTER_WF_X
};

static const uint32_t wf_plan_caps[WF_PLAN_COUNT][WF_TABLE_COUNT] = {
#define BUSTER_WF_X(table, small, medium, plain, large, large_4m, unity, unity_large, batch, batch_large) \
    [WF_PLAN_SMALL][WF_TABLE_##table] = (small),                                              \
    [WF_PLAN_MEDIUM][WF_TABLE_##table] = (medium),                                            \
    [WF_PLAN_PLAIN][WF_TABLE_##table] = (plain),                                              \
    [WF_PLAN_LARGE][WF_TABLE_##table] = (large),                                              \
    [WF_PLAN_LARGE_4M][WF_TABLE_##table] = (large_4m),                                        \
    [WF_PLAN_UNITY][WF_TABLE_##table] = (unity),                                              \
    [WF_PLAN_UNITY_LARGE][WF_TABLE_##table] = (unity_large),                                  \
    [WF_PLAN_BATCH][WF_TABLE_##table] = (batch),                                              \
    [WF_PLAN_BATCH_LARGE][WF_TABLE_##table] = (batch_large),
    BUSTER_WF_CAPS(BUSTER_WF_X, BUSTER_WF_EVERY)
#undef BUSTER_WF_EVERY
#undef BUSTER_WF_X
};

enum
{
#define BUSTER_WF_X(name, cap, used, also, from1, slack, shift, least, most) WF_SLACK_##name = (slack),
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
    X(LATE_NAME, late_names)         \
    X(LATE_NAME, late_ids)           \
    X(LATE_NAME, late_behind)        \
    X(LATE_NAME, late_hidden)        \
    X(LATE_NAME, late_least)         \
    X(FN_SIG, fn_sigs)               \
    X(LAZY_PROTO, lazy_protos)       \
    X(INL_DEF, inl_defs)             \
    X(INL_DEF, inl_names)            \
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
    X(HIDDEN_NAME, hidden_names)     \
    X(HIDDEN_NAME, hidden_at)        \
    X(HIDDEN_TAG, hidden_tags)       \
    X(CUR_DIR, cur_dir_blooms)       \
    X(CUR_DIR, cur_dir_paths)

// The rest of its columns. They start with room for everything, each in pages of its own.
#define BUSTER_WF_RESERVE_COLUMNS(X) \
    X(RODATA, rodata)                \
    X(DATA, data_sec)                \
    X(PP_WORK, pp_work_in)           \
    X(PP_WORK, pp_work_out)          \
    X(PP_HS, pp_hs_memory)           \
    X(TYPES, types)                  \
    X(CONSTANTS, constants)          \
    X(INIT_STACK, init_stack)        \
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
    X(INL_KIND, inl_kind)            \
    X(RO_STR, ro_str_memory)

// The two as the first two plans have them, so that the compiler adds up where each column lies.
#define BUSTER_WF_X(plan, table, field) _Alignas(64) uint8_t field[((size_t)WF_CAP_##plan##_##table + WF_SLACK_##table) * WF_BYTES_##field + BUSTER_WF_TABLE_ZONE];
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
#define BUSTER_WF_Y(table, field) _Alignas(4096) uint8_t field[((size_t)WF_CAP_SMALL_##table + WF_SLACK_##table) * WF_BYTES_##field + BUSTER_WF_TABLE_ZONE];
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

// The first byte of the WfFrontBelow under FRONT.
static inline uint8_t* wf_front_below(const WfStaticFront* front)
{
    return (uint8_t*)((uintptr_t)front - sizeof(WfFrontBelow));
}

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
#define BUSTER_WF_X(class, plain, large, large_4m, unity, batch, batch_large) \
    [WF_PLAN_PLAIN][WF_CLASS_##class] = WF_REGION_##plain,                                    \
    [WF_PLAN_LARGE][WF_CLASS_##class] = WF_REGION_##large,                                    \
    [WF_PLAN_LARGE_4M][WF_CLASS_##class] = WF_REGION_##large_4m,                              \
    [WF_PLAN_UNITY][WF_CLASS_##class] = WF_REGION_##unity,                                    \
    [WF_PLAN_UNITY_LARGE][WF_CLASS_##class] = WF_REGION_##unity,                              \
    [WF_PLAN_BATCH][WF_CLASS_##class] = WF_REGION_##batch,                                    \
    [WF_PLAN_BATCH_LARGE][WF_CLASS_##class] = WF_REGION_##batch_large,
    // class, plain, large, large_4m, unity, batch, batch_large
    BUSTER_WF_X(SLAB, SLAB, SLAB, SLAB, SLAB, SLAB, SLAB)
    BUSTER_WF_X(HOT, FIRST, FIRST, FIRST, SHARED, FIRST, FIRST)
    BUSTER_WF_X(FIRST, FIRST, FIRST, FIRST, FIRST, FIRST, FIRST)
    BUSTER_WF_X(MEMBERS, SHARED, SHARED, SHARED, FIRST, FIRST, SHARED)
    BUSTER_WF_X(DENSE, SHARED, SHARED, SHARED, SHARED, SHARED, SHARED)
    BUSTER_WF_X(DIRTY, SLAB, SLAB, SLAB, SLAB, SHARED, SHARED)
#undef BUSTER_WF_X
};

_Static_assert(BUSTER_WF_FRONT_COLUMN_COUNT + BUSTER_WF_RESERVE_COLUMN_COUNT == BUSTER_WF_COLUMN_COUNT, "each column is in one of the lists");
_Static_assert(BUSTER_WF_CUR_DIR_PATH_MAX % 64u == 0u && sizeof(WfTileMemory) % 64u == 0u && BUSTER_WF_TILE_RAW_BYTES % 64u == 0u && sizeof(WfPredefSnap) % 64u == 0u &&
                   sizeof(WfTypeTables) % 4096u == 0u && sizeof(WfConstTables) % 4096u == 0u && sizeof(WfInitStack) % 4096u == 0u, "whole elements");

static inline uint32_t wf_plan_tile_tokens(WfPlan plan)
{
    static const uint32_t tokens[WF_PLAN_COUNT] = {
        [WF_PLAN_SMALL] = BUSTER_WF_TILE_SMALL,
        [WF_PLAN_MEDIUM] = BUSTER_WF_TILE_MEDIUM,
        [WF_PLAN_PLAIN] = BUSTER_WF_TILE_LARGE,
        [WF_PLAN_LARGE] = BUSTER_WF_TILE_LARGE,
        [WF_PLAN_LARGE_4M] = BUSTER_WF_TILE_LARGE,
        [WF_PLAN_UNITY] = BUSTER_WF_TILE_UNITY,
        [WF_PLAN_UNITY_LARGE] = BUSTER_WF_TILE_UNITY_LARGE,
        [WF_PLAN_BATCH] = BUSTER_WF_TILE_BATCH,
        [WF_PLAN_BATCH_LARGE] = BUSTER_WF_TILE_BATCH_LARGE,
    };
    return tokens[BUSTER_WF_CHECK_TABLES ? WF_PLAN_SMALL : plan];
}

// Every table and the tile as large as they get: two threads use them in the pipe, where none may move. Its string pool has the labels at
// the end.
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
    wf_tile_grow_cold(eng, BUSTER_WF_TILE_FULL);
    for (uint32_t i = 0u; ok && i < WF_TABLE_KEPT; i += 1u)
    {
        const uint32_t most = wf_tables[i].most;
        if (*wf_table_field(eng, wf_tables[i].cap) < most)
        {
            ok = i == WF_TABLE_STR_POOL ? wf_grow_str_pool_cold(eng, most)
                                        : (i == WF_TABLE_LABEL_OFF ? wf_grow_label_off_cold(eng, most) : wf_grow_cold(eng, (WfTableId)i, most));
        }
    }
    // The binary128 literals have memory of their own (wf_f128_lit_put_cold). Each has a place among the f64 literals, too, so there are no more of them.
    const uint32_t f128_most = BUSTER_WF_F64_POOL_MAX * 2u;
    if (ok && eng->f128_lit_cap < f128_most)
    {
        WfF128* const pool = (WfF128*)realloc(eng->f128_lit_pool, (size_t)f128_most * sizeof(WfF128));
        ok = pool != NULL;
        eng->f128_lit_pool = ok ? pool : eng->f128_lit_pool;
        eng->f128_lit_cap = ok ? f128_most : eng->f128_lit_cap;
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
        plan = (init_flags & BUSTER_WF_INIT_UNITY_LARGE) != 0u ? WF_PLAN_UNITY_LARGE : WF_PLAN_UNITY;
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
        plan = (init_flags & BUSTER_WF_INIT_BATCH_LARGE) != 0u ? WF_PLAN_BATCH_LARGE : WF_PLAN_BATCH;
    }
    return plan;
}

// How many entries TABLE starts with under PLAN.
static inline uint32_t wf_plan_cap(WfPlan plan, uint32_t table)
{
    uint32_t cap = wf_plan_caps[plan][table];
#if BUSTER_WF_CHECK_TABLES
    const uint32_t small = wf_plan_caps[WF_PLAN_SMALL][table];
    cap = table < WF_TABLE_KEPT && wf_tables[table].most != 0u && small < cap ? small : cap;
#endif
    return cap;
}

#if BUSTER_WF_CHECK_TABLES
// Marks the zones behind the columns of the tables that can grow, or without START looks whether anybody wrote there.
static void wf_check_tables(WfEngine* eng, bool start)
{
    for (uint32_t i = 0u; i < BUSTER_WF_COLUMN_COUNT; i += 1u)
    {
        const WfColumn* const c = &wf_columns[i];
        const WfTable* const t = c->table < WF_TABLE_KEPT ? &wf_tables[c->table] : NULL;
        if (t != NULL && t->most != 0u && *wf_table_field(eng, t->cap) != 0u)
        {
            const uint64_t room = (uint64_t)*wf_table_field(eng, t->cap) + t->slack;
            uint8_t* place;
            memcpy(&place, (uint8_t*)eng + (size_t)c->at * 8u, sizeof(place));
            if (start && place != NULL)
            {
                memset(place + room * c->bytes, BUSTER_WF_TABLE_MARK, BUSTER_WF_TABLE_ZONE);
            }
            wf_check_zone(eng, c, room);
        }
    }
}
#endif

// The bytes of the columns that PLAN has in REGION.
static uint64_t wf_region_bytes(WfPlan plan, WfRegion region)
{
    uint64_t bytes = 0u;
    for (uint32_t i = 0u; i < BUSTER_WF_COLUMN_COUNT; i += 1u)
    {
        const WfColumn* const c = &wf_columns[i];
        const uint32_t slack = c->table < WF_TABLE_KEPT ? wf_tables[c->table].slack : 0u;
        bytes += wf_plan_regions[plan][c->class] == region ? ((uint64_t)wf_plan_cap(plan, c->table) + slack) * c->bytes + 2u * BUSTER_WF_TABLE_ZONE : 0u;
    }
    return bytes;
}

static inline void wf_keep_caps(WfEngine* eng, WfPlan plan)
{
    for (uint32_t i = 0u; i < WF_TABLE_KEPT; i += 1u)
    {
        *wf_table_field(eng, wf_tables[i].cap) = wf_plan_cap(plan, i);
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
        const uint64_t entries = (uint64_t)wf_plan_cap(plan, c->table) + slack;
        const uint64_t bytes = entries != 0u ? entries * c->bytes + BUSTER_WF_TABLE_ZONE : 0u;
        void* const at = wf_slab_alloc(regions[wf_plan_regions[plan][c->class]], bytes, bytes != 0u ? (c->table == WF_TABLE_ELF_OUT ? BUSTER_WF_HUGE_PAGE : UINT64_C(1) << c->align) : 1u);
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
