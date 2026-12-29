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
    X(LABEL_OFF, label_off_cap, label_off_cap, 0u, 1u, 1u, BUSTER_WF_LABEL_OFF_CAP, BUSTER_WF_LABEL_OFF_CAP) \
    X(INL_DEF, inl_def_cap, inl_def_count, 0u, 0u, 2u, 16384u, 65536u)                               \
    X(INL_TOK, inl_tok_cap, inl_tok_used, 0u, 0u, 1u, 524288u, 4194304u)                             \
    X(INL_PARAM, inl_param_cap, inl_param_used, 0u, 0u, 0u, 0u, 0u)                                  \
    X(PP_PARAM, pp_param_cap, pp_param_used, 0u, 0u, 0u, 0u, 0u)                                     \
    X(PP_HS, pp_hs_cap, pp_hs_used, 0u, 0u, 0u, 0u, 0u)                                              \
    X(PP_FLAT_DEP, pp_flat_dep_cap, pp_flat_dep_used, 0u, 0u, 0u, 0u, 0u)                            \
    X(PP_WORK, pp_work_cap, pp_work_cap, 0u, 0u, 0u, 0u, 0u)                                         \
    X(PP_SPILL, pp_spill_cap, pp_spill_tail, 0u, 0u, 0u, 0u, 0u)                                     \
    X(DATA, data_cap, data_used, 0u, 0u, 0u, 0u, 0u)                                                 \
    X(RODATA, rodata_cap, rodata_used, 0u, 0u, 0u, 0u, 0u)                                           \
    X(TDATA, tdata_cap, tdata_used, 0u, 0u, 0u, 0u, 0u)                                              \
    X(RAW_BYTES, raw_bytes_cap, raw_bytes_count, 0u, 0u, 0u, 0u, 0u)                                 \
    X(RAW_BYTE_BUF, raw_byte_buf_cap, raw_byte_buf_used, 0u, 0u, 0u, 0u, 0u)                         \
    X(ELF_OUT, elf_out_cap, elf_out_size, 0u, 0u, 0u, 0u, 0u)

// The bytes of the last string pool, behind which the pipe writes labels down from the top of 8 MiB.
#define BUSTER_WF_STR_POOL_MOST (7u << 20)
#define BUSTER_WF_STR_POOL_LABELS (1u << 20)

#define BUSTER_WF_ELF_OUT_BYTES (64u << 20)
// The second data buffer of the tile, for the raw tokens: it starts 192 bytes behind the start of this.
#define BUSTER_WF_TILE_RAW_BYTES ((BUSTER_WF_TILE_MAX + BUSTER_WF_TILE_PAD) * 4u + 704u)
#define BUSTER_WF_TILE_RAW_SKEW 192u

typedef enum WfTableId
{
#define BUSTER_WF_X(name, cap, used, from1, slack, shift, least, most) WF_TABLE_##name,
    BUSTER_WF_TABLES(BUSTER_WF_X)
#undef BUSTER_WF_X
    // The capacity of these isn't kept, or is kept in another form.
    WF_TABLE_KEPT,
    WF_TABLE_T1S = WF_TABLE_KEPT,
    WF_TABLE_T1,
    WF_TABLE_T1_LONG,
    WF_TABLE_L2,
    WF_TABLE_MEMBER_L1,
    WF_TABLE_MEMBERS,
    WF_TABLE_VFS_HT,
    WF_TABLE_VFS,
    WF_TABLE_HDR,
    WF_TABLE_HDR_HT,
    WF_TABLE_CUR_DIR,
    WF_TABLE_CUR_DIR_PATH,
    WF_TABLE_SWITCH_CASE,
    WF_TABLE_ARRAY,
    WF_TABLE_ARRAY_HT,
    WF_TABLE_IDENT_BITS,
    WF_TABLE_TMPL_BUF,
    WF_TABLE_TILE,
    WF_TABLE_TILE_RAW,
    WF_TABLE_QFN,
    WF_TABLE_QFN_PARAM,
    WF_TABLE_I64,
    WF_TABLE_F64,
    WF_TABLE_ENUM_CONST,
    WF_TABLE_UNDO,
    WF_TABLE_SYM_DIRTY,
    WF_TABLE_TAG_DIRTY,
    WF_TABLE_FS_DIRTY,
    WF_TABLE_PREDEF_SNAP,
    WF_TABLE_TYPES,
    WF_TABLE_CONSTANTS,
    WF_TABLE_RO_STR,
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
    WF_REGION_SLAB,  // 4 KiB pages that are there once they are touched
    WF_REGION_SMALL,  // the slab's first pages, for the small tables of a small unit
    WF_REGION_SHARED, // the huge page behind the source text, which a medium unit and a batch share with their headers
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
    WF_CLASS_FS_DIRTY,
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
    WF_PLAN_MEDIUM_DENSE, // the same from 16 KiB on: it fills enough of the tile for a huge page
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
    X(CUR_DIR_PATH, cur_dir_paths, 1u, HDR, 6)                                   \
    X(SWITCH_CASE, switch_cases, sizeof(WfSwitchCase), HDR, 6)                   \
    X(ARRAY, arr_info, sizeof(WfArrayInfo), ARRAY, 6)                            \
    X(ARRAY_HT, arr_ht, sizeof(uint16_t), ARRAY, 6)                              \
    X(ARRAY, arr_ht_slots, sizeof(uint16_t), ARRAY, 6)                           \
    X(IDENT_BITS, pp_plan_dep_bits, sizeof(uint64_t), ARRAY, 6)                  \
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
    X(PP_HS, pp_hs_pool, sizeof(uint32_t), SLAB, 6)                              \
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
    X(UNDO, lazy_saved_locals, sizeof(WfBind), SLAB, 6)                          \
    X(SYM_DIRTY, sym_dirty_ids, sizeof(uint32_t), DIRTY, 6)                      \
    X(TAG_DIRTY, tag_dirty_ids, sizeof(uint32_t), DIRTY, 6)                      \
    X(FS_DIRTY, bind_dirty_ids, sizeof(uint32_t), FS_DIRTY, 6)                   \
    X(FS_DIRTY, ty_extra_dirty_ids, sizeof(uint32_t), FS_DIRTY, 6)               \
    X(TAG_DIRTY, asm_dirty_ids, sizeof(uint32_t), DIRTY, 6)                      \
    X(TDATA, tdata, 1u, SLAB, 6)                                                 \
    X(DATA_RELOC, data_relocs, sizeof(WfObjReloc), DENSE, 6)                     \
    X(VFS, vfs_entries, sizeof(WfVfsEntry), VFS, 6)                              \
    X(PREDEF_SNAP, predef_snap, 64u, SNAP, 6)                                    \
    X(RODATA, rodata, 1u, SLAB, 6)                                               \
    X(ELF_OUT, elf_out, 1u, SLAB, 12)                                            \
    X(INL_DEF, inl_defs, sizeof(WfDeferredInline), DENSE, 6)                     \
    X(INL_PARAM, inl_param_ids, sizeof(uint32_t), SLAB, 6)                       \
    X(INL_PARAM, inl_param_types, sizeof(uint32_t), SLAB, 6)                     \
    X(INL_TOK, inl_data, sizeof(uint32_t), RAW_BYTES, 6)                         \
    X(INL_TOK, inl_kind, sizeof(uint8_t), RAW_BYTES, 6)                          \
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
    X(RELOC, relocs, sizeof(WfObjReloc), TABLE, 6)                               \
    X(ENUM_CONST, enum_const_pool, sizeof(uint64_t), SLAB, 6)                    \
    X(F64, f64_ld_hi, sizeof(uint16_t), SLAB, 6)                                 \
    X(TYPES, types, 4096u, SLAB, 12)                                             \
    X(CONSTANTS, constants, 4096u, SLAB, 12)                                     \
    X(RO_STR, ro_str.slab_ctrl, 1u, SLAB, 12)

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

static const WfRegion wf_plan_regions[WF_PLAN_COUNT][WF_CLASS_COUNT] = {
#define BUSTER_WF_X(class, small, medium, medium_dense, plain, large, large_4m, unity, batch) \
    [WF_PLAN_SMALL][WF_CLASS_##class] = WF_REGION_##small,                                    \
    [WF_PLAN_MEDIUM][WF_CLASS_##class] = WF_REGION_##medium,                                  \
    [WF_PLAN_MEDIUM_DENSE][WF_CLASS_##class] = WF_REGION_##medium_dense,                      \
    [WF_PLAN_PLAIN][WF_CLASS_##class] = WF_REGION_##plain,                                    \
    [WF_PLAN_LARGE][WF_CLASS_##class] = WF_REGION_##large,                                    \
    [WF_PLAN_LARGE_4M][WF_CLASS_##class] = WF_REGION_##large_4m,                              \
    [WF_PLAN_UNITY][WF_CLASS_##class] = WF_REGION_##unity,                                    \
    [WF_PLAN_BATCH][WF_CLASS_##class] = WF_REGION_##batch,
    // class, small, medium, medium_dense, plain, large, large_4m, unity, batch
    BUSTER_WF_X(SLAB, SLAB, SLAB, SLAB, SLAB, SLAB, SLAB, SLAB, SLAB)
    BUSTER_WF_X(HOT, SLAB, SHARED, SHARED, HOT, HOT, HOT, HOT, HOT)
    BUSTER_WF_X(AUX, SLAB, SHARED, SHARED, HOT, HOT, HOT, HOT, HOT)
    BUSTER_WF_X(L2, SLAB, SHARED, SHARED, SLAB, SLAB, SLAB, HOT, SHARED)
    BUSTER_WF_X(T1_LONG, SLAB, SHARED, WORK, WORK, WORK, WORK, HOT, WORK)
    BUSTER_WF_X(HDR, SLAB, SHARED, WORK, WORK, WORK, WORK, WORK, WORK)
    BUSTER_WF_X(ARRAY, SLAB, SHARED, WORK, DENSE, DENSE, DENSE, DENSE, DENSE)
    BUSTER_WF_X(TILE, SLAB, SLAB, WORK, WORK, WORK, WORK, WORK, WORK)
    BUSTER_WF_X(TABLE, SMALL, SHARED, SHARED, DENSE, DENSE, DENSE, DENSE, DENSE)
    BUSTER_WF_X(QFN, SLAB, SHARED, SHARED, DENSE, DENSE, DENSE, DENSE, DENSE)
    BUSTER_WF_X(DIRTY, SLAB, SLAB, SLAB, SLAB, SLAB, SLAB, SLAB, DENSE)
    BUSTER_WF_X(FS_DIRTY, SLAB, SHARED, SLAB, SLAB, SLAB, SLAB, SLAB, DENSE)
    BUSTER_WF_X(DENSE, SLAB, SLAB, SLAB, DENSE, DENSE, DENSE, DENSE, DENSE)
    BUSTER_WF_X(RAW_BYTES, SLAB, SLAB, SLAB, DENSE, DENSE, DENSE, SLAB, DENSE)
    BUSTER_WF_X(VFS, SLAB, SLAB, SLAB, SLAB, SLAB, DENSE, SLAB, SLAB)
    BUSTER_WF_X(SNAP, SLAB, SLAB, SLAB, DENSE, SLAB, SLAB, SLAB, SHARED)
#undef BUSTER_WF_X
};

static const uint32_t wf_plan_caps[WF_PLAN_COUNT][WF_TABLE_COUNT] = {
#define BUSTER_WF_X(table, small, medium, medium_dense, plain, large, large_4m, unity, batch) \
    [WF_PLAN_SMALL][WF_TABLE_##table] = (small),                                              \
    [WF_PLAN_MEDIUM][WF_TABLE_##table] = (medium),                                            \
    [WF_PLAN_MEDIUM_DENSE][WF_TABLE_##table] = (medium_dense),                                \
    [WF_PLAN_PLAIN][WF_TABLE_##table] = (plain),                                              \
    [WF_PLAN_LARGE][WF_TABLE_##table] = (large),                                              \
    [WF_PLAN_LARGE_4M][WF_TABLE_##table] = (large_4m),                                        \
    [WF_PLAN_UNITY][WF_TABLE_##table] = (unity),                                              \
    [WF_PLAN_BATCH][WF_TABLE_##table] = (batch),
    // table, small, medium, medium_dense, plain, large, large_4m, unity, batch
    BUSTER_WF_X(IDENT, 1024u, 4096u, 4608u, 16384u, 10240u, 20480u, 36864u, 16384u)
    BUSTER_WF_X(MACRO, 512u, 2048u, 2560u, 5632u, 4608u, 6144u, 10240u, 5632u)
    BUSTER_WF_X(STR_POOL, 16u << 10, 32u << 10, 48u << 10, 196u << 10, 96u << 10, 128u << 10, 512u << 10, 196u << 10)
    BUSTER_WF_X(RELOC, 512u, 1024u, 1024u, 3072u, 8192u, 16384u, 24576u, 3072u)
    BUSTER_WF_X(DATA_RELOC, 131072u, 131072u, 131072u, 512u, 1024u, 2048u, 10240u, 512u)
    BUSTER_WF_X(PATCH, 512u, 1024u, 1024u, 4096u, 4096u, 12288u, 12288u, 4096u)
    BUSTER_WF_X(SYM, 256u, 512u, 512u, 1024u, 2048u, 4096u, 4096u, 1024u)
    BUSTER_WF_X(FN_SIG, 128u, 256u, 256u, 512u, 512u, 1024u, 3584u, 512u)
    BUSTER_WF_X(LAZY_PROTO, 256u, 512u, 512u, 2048u, 2048u, 4096u, 12288u, 2048u)
    BUSTER_WF_X(STRUCT, 128u, 256u, 256u, 512u, 512u, 512u, 3072u, 512u)
    BUSTER_WF_X(STRUCT_FIELD, 256u, 512u, 512u, 1024u, 1024u, 4096u, 9216u, 1024u)
    BUSTER_WF_X(PP_TOK, 2048u, 4096u, 16384u, 16384u, 8192u, 16384u, 90112u, 16384u)
    BUSTER_WF_X(LAZY_TOK, 2048u, 4096u, 8192u, 8192u, 16384u, 40960u, 118784u, 8192u)
    BUSTER_WF_X(PP_TMPL, 256u, 512u, 1024u, 256u, 256u, 512u, 1024u, 256u)
    BUSTER_WF_X(PP_BC, 1024u, 4096u, 8192u, 2048u, 2048u, 4096u, 8192u, 2048u)
    BUSTER_WF_X(PP_PLAN_DEP, 1024u, 2048u, 4096u, 2048u, 2048u, 4096u, 8192u, 2048u)
    BUSTER_WF_X(LABEL_OFF, 4096u, 4096u, 4096u, BUSTER_WF_LABEL_OFF_CAP, BUSTER_WF_LABEL_OFF_CAP, BUSTER_WF_LABEL_OFF_CAP, BUSTER_WF_LABEL_OFF_CAP, BUSTER_WF_LABEL_OFF_CAP)
    BUSTER_WF_X(INL_DEF, 65536u, 65536u, 65536u, 256u, 256u, 256u, 8192u, 256u)
    BUSTER_WF_X(INL_TOK, 4194304u, 4194304u, 4194304u, 4096u, 4096u, 4096u, 4194304u, 4096u)
    // 1 KiB of sets each cost a small unit less than their conflicts; a tile of 49,152 tokens needs the large ones.
    BUSTER_WF_X(T1S, 1u << 10, 1u << 11, 1u << 11, 1u << 12, 1u << 12, 1u << 12, 1u << 13, 1u << 12)
    BUSTER_WF_X(T1, 1u << 9, 1u << 11, 1u << 11, 1u << 14, 1u << 14, 1u << 14, 1u << 15, 1u << 14)
    BUSTER_WF_X(T1_LONG, 512u, 512u, 512u, BUSTER_WF_T1L_SIZE, BUSTER_WF_T1L_SIZE, BUSTER_WF_T1L_SIZE, BUSTER_WF_T1L_UNITY_SIZE, BUSTER_WF_T1L_SIZE)
    BUSTER_WF_X(L2, 512u, 512u, 512u, BUSTER_WF_L2_SETS, BUSTER_WF_L2_SETS, BUSTER_WF_L2_SETS, BUSTER_WF_L2_SETS, BUSTER_WF_L2_SETS)
    BUSTER_WF_X(MEMBERS, 1024u, 1024u, 1024u, BUSTER_WF_MEMB_SETS, BUSTER_WF_MEMB_SETS, BUSTER_WF_MEMB_SETS, BUSTER_WF_MEMB_SETS, BUSTER_WF_MEMB_SETS)
#define BUSTER_WF_EVERY(table, n) BUSTER_WF_X(table, n, n, n, n, n, n, n, n)
    BUSTER_WF_EVERY(MEMBER_L1, BUSTER_WF_MEMB_L1_SIZE)
    BUSTER_WF_EVERY(VFS_HT, BUSTER_WF_VFS_HT_SIZE)
    BUSTER_WF_EVERY(VFS, BUSTER_WF_MAX_VFS_HDRS)
    BUSTER_WF_EVERY(HDR, BUSTER_WF_MAX_HDR_CACHE)
    BUSTER_WF_EVERY(HDR_HT, BUSTER_WF_HDR_HT_SIZE)
    BUSTER_WF_EVERY(CUR_DIR, BUSTER_WF_CUR_DIR_SLOTS)
    BUSTER_WF_EVERY(CUR_DIR_PATH, BUSTER_WF_CUR_DIR_SLOTS * BUSTER_WF_CUR_DIR_PATH_MAX)
    BUSTER_WF_EVERY(SWITCH_CASE, 2048u)
    BUSTER_WF_EVERY(ARRAY, BUSTER_WF_MAX_ARRAYS)
    BUSTER_WF_EVERY(ARRAY_HT, BUSTER_WF_ARRAY_SLOTS)
    BUSTER_WF_EVERY(IDENT_BITS, BUSTER_WF_MAX_IDENTS / 64u)
    BUSTER_WF_EVERY(TMPL_BUF, 2u)
    BUSTER_WF_EVERY(TILE, sizeof(WfTileMemory) / 64u)
    BUSTER_WF_EVERY(TILE_RAW, BUSTER_WF_TILE_RAW_BYTES / 64u)
    BUSTER_WF_EVERY(QFN, BUSTER_WF_MAX_QFN)
    BUSTER_WF_EVERY(QFN_PARAM, BUSTER_WF_MAX_QFN_PARAMS)
    BUSTER_WF_EVERY(I64, BUSTER_WF_MAX_I64_POOL)
    BUSTER_WF_EVERY(F64, BUSTER_WF_MAX_F64_POOL)
    BUSTER_WF_EVERY(ENUM_CONST, BUSTER_WF_MAX_ENUM_POOL)
    BUSTER_WF_EVERY(UNDO, BUSTER_WF_MAX_UNDO + BUSTER_WF_MAX_TAG_UNDO)
    BUSTER_WF_EVERY(SYM_DIRTY, 2048u)
    BUSTER_WF_EVERY(TAG_DIRTY, 1024u)
    BUSTER_WF_EVERY(FS_DIRTY, 4098u) // wf_fs_note_dirty writes the slot of a full list's count too, 4,096 or 4,097
    BUSTER_WF_EVERY(PREDEF_SNAP, sizeof(WfPredefSnap) / 64u)
    BUSTER_WF_EVERY(TYPES, sizeof(WfTypeTables) / 4096u)
    BUSTER_WF_EVERY(CONSTANTS, sizeof(WfConstTables) / 4096u)
    BUSTER_WF_EVERY(RO_STR, BUSTER_WF_RO_STR_SLAB_BYTES)
    BUSTER_WF_EVERY(INL_PARAM, 262144u)
    BUSTER_WF_EVERY(PP_PARAM, 131072u)
    BUSTER_WF_EVERY(PP_HS, BUSTER_WF_PP_HS_CAP)
    BUSTER_WF_EVERY(PP_FLAT_DEP, 65536u)
    BUSTER_WF_EVERY(PP_WORK, BUSTER_WF_PP_WORK_CAP)
    BUSTER_WF_EVERY(PP_SPILL, 262144u)
    BUSTER_WF_EVERY(DATA, BUSTER_WF_DATA_CAP)
    BUSTER_WF_EVERY(RODATA, 8u << 20)
    BUSTER_WF_EVERY(TDATA, 256u << 10)
    BUSTER_WF_EVERY(RAW_BYTES, 4096u)
    BUSTER_WF_EVERY(RAW_BYTE_BUF, 8u << 20)
    // A batch's lies behind its shared huge page (wf_engine_init_ex).
    BUSTER_WF_X(ELF_OUT, BUSTER_WF_ELF_OUT_BYTES, BUSTER_WF_ELF_OUT_BYTES, BUSTER_WF_ELF_OUT_BYTES, BUSTER_WF_ELF_OUT_BYTES, BUSTER_WF_ELF_OUT_BYTES, BUSTER_WF_ELF_OUT_BYTES, BUSTER_WF_ELF_OUT_BYTES, 0u)
#undef BUSTER_WF_EVERY
#undef BUSTER_WF_X
};
_Static_assert(sizeof(WfTileMemory) % 64u == 0u && BUSTER_WF_TILE_RAW_BYTES % 64u == 0u && sizeof(WfPredefSnap) % 64u == 0u &&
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

// Memory for something that has outgrown its place: in huge pages where the engine has them.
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
BUSTER_WF_COLD
static bool wf_grow_cold(WfEngine* eng, WfTableId table, uint32_t need)
{
    const WfTable* const t = &wf_tables[table];
    uint32_t* const cap = wf_table_field(eng, t->cap);
    const uint32_t old_cap = *cap;
    bool ok = old_cap < t->most && need <= t->most && !(table == WF_TABLE_STR_POOL && eng->pipe_active);
    if (ok)
    {
        uint32_t new_cap = old_cap << t->shift;
        new_cap = new_cap < t->least ? t->least : new_cap;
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

// The same for the tables of the functions that are held back.
BUSTER_WF_COLD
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
    ok = ok && (eng->memb_mask >= BUSTER_WF_MEMB_MASK || wf_member_grow_cold(eng));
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
        plan = (init_flags & BUSTER_WF_INIT_DENSE_TILE) != 0u ? WF_PLAN_MEDIUM_DENSE : WF_PLAN_MEDIUM;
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
    const bool own = (c->table == WF_TABLE_ELF_OUT && plan > WF_PLAN_MEDIUM_DENSE) ||
                     (c->table == WF_TABLE_INL_TOK && c->bytes == sizeof(uint32_t) && plan == WF_PLAN_UNITY);
    return own ? BUSTER_WF_HUGE_PAGE : UINT64_C(1) << c->align;
}

// Allocates every column as PLAN says, and keeps the capacities.
static bool wf_allocate_columns(WfEngine* eng, WfPlan plan, WfSlab* const* regions)
{
    const uint32_t* const caps = wf_plan_caps[plan];
    bool ok = true;
    for (uint32_t i = 0u; i < WF_TABLE_KEPT; i += 1u)
    {
        *wf_table_field(eng, wf_tables[i].cap) = caps[i];
    }
    for (uint32_t i = 0u; i < BUSTER_WF_COLUMN_COUNT; i += 1u)
    {
        const WfColumn* const c = &wf_columns[i];
        const uint32_t slack = c->table < WF_TABLE_KEPT ? wf_tables[c->table].slack : 0u;
        const uint64_t bytes = ((uint64_t)caps[c->table] + slack) * c->bytes;
        void* const at = wf_slab_alloc(regions[wf_plan_regions[plan][c->class]], bytes, bytes != 0u ? wf_column_align(plan, c) : 1u);
        memcpy((uint8_t*)eng + (size_t)c->at * 8u, &at, sizeof(at));
        ok = ok && at != NULL;
    }
    return ok;
}
