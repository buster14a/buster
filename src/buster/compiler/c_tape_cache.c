// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Per-lane persistent cache for multi-file tape-path compiles (--lanes):
//   Layer 1: Persistent 16 GB TapeArena + pre-mapped TapeLaneSpans (zero mmap/munmap/page-faults per unit).
//   Layer 2: Cached lazy predefines index (FrontPredefSlot + bloom + eager/push lists).
//   Layer 3: Persistent directory FDs/listings + zero-copy header text pool ([2 MB..34 MB) in front_span) + include map.
//   Layer 4: Sound leading-#include/#define preamble snapshot trie with unread-local-define stripping and
//            128-bit missing-query bloom verification for 100% byte-identical .o output.
//
// Included by c_tape.c alone when !BUSTER_TAPE_VARIANT.

#ifndef BUSTER_C_TAPE_CACHE_C
#define BUSTER_C_TAPE_CACHE_C

#if BUSTER_TAPE_CACHE

#include <sys/stat.h>

// Cache virtual memory layout.
#define BUSTER_TAPE_CACHE_META_BYTES   (UINT64_C(1) << 28) // 256 MB virtual (only touched pages fault in)
#define BUSTER_TAPE_CACHE_MAIN_OFFSET  BUSTER_TAPE_PAGE    // 4 KB
#define BUSTER_TAPE_CACHE_MAIN_MAX     ((UINT64_C(1) << 21) - BUSTER_TAPE_PAGE - 256u)
#define BUSTER_TAPE_CACHE_TEXT_START   (UINT64_C(1) << 21) // 2 MB: start of persistent read-only header/define text pool
#define BUSTER_TAPE_CACHE_TEXT_END     (UINT64_C(34) << 20) // 34 MB: end of persistent text pool (32 MB capacity)
#define BUSTER_TAPE_CACHE_HEAP_START   (UINT64_C(34) << 20) // 34 MB: start of warm 2 MB huge-page slab (persistent front tables + unit heap)
#define BUSTER_TAPE_CACHE_UNIT_HEAP    (UINT64_C(35) << 20) // 35 MB: start of per-unit front_heap inside the same 2 MB huge page
#define BUSTER_TAPE_CACHE_HEAP_HUGE    (UINT64_C(2) << 20)  // 2 MB warm huge-page slab [34 MB .. 36 MB)

#define BUSTER_TAPE_CACHE_FILES_MAX    4096u
#define BUSTER_TAPE_CACHE_FILE_SLOTS   8192u
#define BUSTER_TAPE_CACHE_INC_SLOTS    16384u
#define BUSTER_TAPE_CACHE_NAME_BYTES   (UINT32_C(8) << 20) // 8 MB for interned/cached paths/names/dir strings
#define BUSTER_TAPE_CACHE_NAME_SLOTS   65536u
#define BUSTER_TAPE_CACHE_SYM_MAX      32768u
#define BUSTER_TAPE_CACHE_DIRS_MAX     128u                // matches BUSTER_FRONT_DIRECTORIES
#define BUSTER_TAPE_CACHE_SNAPS_MAX    1024u
#define BUSTER_TAPE_CACHE_SNAP_SLOTS   2048u
#define BUSTER_TAPE_CACHE_PREAMBLE_MAX 16u
#define BUSTER_TAPE_CACHE_DEFERRED_MAX 4u
#define BUSTER_TAPE_CACHE_PREDEF_SLOTS     1024u
#define BUSTER_TAPE_CACHE_PERM_IDS_MAX     65536u
#define BUSTER_TAPE_CACHE_CC_DIRTY_MAX     32768u
#define BUSTER_TAPE_CACHE_PERM_PREDEFS_MAX 128u

// Layer 5: sound compositional slice-based per-header preprocessed cache bounds.
#define BUSTER_TAPE_CACHE_HEADERS_MAX      3072u
#define BUSTER_TAPE_CACHE_SLICE_SLOTS      4096u
#define BUSTER_TAPE_CACHE_MACRO_HASHES     16384u
#define BUSTER_TAPE_CACHE_HEADER_VARIANTS  6u
#define BUSTER_TAPE_HREC_DEPS_MAX          256u
#define BUSTER_TAPE_HREC_DEP_HASH_SLOTS    512u
#define BUSTER_TAPE_HREC_WRITES_MAX        2048u
#define BUSTER_TAPE_HREC_WRITE_HASH_SLOTS  4096u
#define BUSTER_TAPE_HREC_SUBS_MAX          64u
#define BUSTER_TAPE_HREC_IDENTS_MAX        4096u
#define BUSTER_TAPE_HREC_TOKS_MAX          16384u
#define BUSTER_TAPE_HOP_UNDEF              0u
#define BUSTER_TAPE_HOP_LAZY               1u
#define BUSTER_TAPE_HOP_BODY               2u
#define BUSTER_TAPE_HEND_EOF               0u
#define BUSTER_TAPE_HEND_INCLUDE           1u
#define BUSTER_TAPE_HREPLAY_NONE           0u
#define BUSTER_TAPE_HREPLAY_EOF            1u
#define BUSTER_TAPE_HREPLAY_INCLUDE        2u
#define BUSTER_TAPE_HREPLAY_CONTINUE       3u

// Layer 5/6 identifier flags & Layer 6 declaration delta cache bounds.
#define BUSTER_HIDENT_TOKEN                0x01u
#define BUSTER_HIDENT_OP_NOCOLLIDE         0x02u
#define BUSTER_HIDENT_MAY_PREDEF           0x04u
#define BUSTER_HIDENT_OP_NEED              0x08u
#define BUSTER_HIDENT_DECL_NEED            0x10u
#define BUSTER_HIDENT_EXT_TD               0x20u
#define BUSTER_TAPE_HDECL_UNTRIED          0u
#define BUSTER_TAPE_HDECL_READY            1u
#define BUSTER_TAPE_HDECL_DISABLED         2u
#define BUSTER_TAPE_HDECL_IN_PROGRESS      3u
#define BUSTER_TAPE_CACHE_DECLS_MAX        1024u
#define BUSTER_TAPE_CACHE_DECL_REPLAYS_MAX 4096u
#define BUSTER_TAPE_CACHE_DECL_IDS_MAX     131072u
#define BUSTER_TAPE_CACHE_CONDS_MAX        16u
#define BUSTER_TAPE_CH_ITEMS_MAX           256u
#define BUSTER_TAPE_CH_CONDS_MAX           192u
#define BUSTER_TAPE_CH_SPAN                0u
#define BUSTER_TAPE_CH_DEF_NOTDEF          1u
#define BUSTER_TAPE_DECL_EXT_MAX           512u
#define BUSTER_TAPE_DECL_TYPES_MAX         2048u
#define BUSTER_TAPE_DECL_ENUMS_MAX         256u
#define BUSTER_TAPE_DECL_MEMBERS_MAX       2048u
#define BUSTER_TAPE_DECL_PARAMS_MAX        4096u
#define BUSTER_TAPE_DECL_SYMS_MAX          1024u
#define BUSTER_TAPE_DECL_WRITES_MAX        2048u

// Preamble step kinds discovered by the pure-byte scanner.
#define BUSTER_TAPE_SNAP_STEP_ROOT    0u
#define BUSTER_TAPE_SNAP_STEP_INCLUDE 1u
#define BUSTER_TAPE_SNAP_STEP_DEFINE  2u

// Cached header file (Layer 3): bytes live permanently in front_span + [TEXT_START .. TEXT_END).
typedef struct TapeCacheFile TapeCacheFile;
struct TapeCacheFile
{
    uint32_t path_off;      // offset in cache->names (NUL-terminated)
    uint32_t path_len;
    uint32_t text_offset;   // offset in front_span (0 if not loaded into text pool)
    uint32_t text_length;
    uint32_t directory;     // search directory index or UINT32_MAX
    uint32_t name_offset;   // where spelled name begins inside path
    uint64_t device;
    uint64_t inode;
    uint8_t system;
    uint8_t loaded;
};

// Cached include resolution (Layer 3): maps (context, name) -> file_index + 1 (0 = negative miss).
typedef struct TapeCacheIncEntry TapeCacheIncEntry;
struct TapeCacheIncEntry
{
    uint64_t hash;          // 0 = empty slot
    uint32_t dir_off;       // includer dir path in cache->names (when quoted && !next), else 0
    uint32_t dir_len;
    uint32_t name_off;      // spelled include name in cache->names
    uint32_t name_len;
    uint32_t flags;         // bit 30: angled, bit 31: next, bits 0..29: next_from_dir + 1
    uint32_t file_plus1;    // 0 = negative miss, else index + 1 in cache->files
    uint32_t way;           // search directory that found it (UINT32_MAX for local/abs)
};

// Cached -MD dependency entry inside a snapshot.
typedef struct TapeCacheSnapDep TapeCacheSnapDep;
struct TapeCacheSnapDep
{
    uint32_t info_index;    // index in snap's infos[]
    uint8_t system;
};

// Sparse active TapeSlot + macro_of entry inside a Layer 4 snapshot (persistent monotonic lane TapeIdents, #4638).
typedef struct TapeSnapSlot TapeSnapSlot;
struct TapeSnapSlot
{
    uint32_t id;
    uint32_t data;
    uint32_t macro_idx;
    uint8_t kind;
    uint8_t flags;
    uint16_t pad;
};

// Sparse file-scope TapeCC binding/tag/global entries inside a Layer 4 snapshot (#4638).
typedef struct TapeSnapCCBind TapeSnapCCBind;
struct TapeSnapCCBind
{
    uint32_t id;
    uint32_t pad;
    uint64_t val[2];        // sizeof(TapeValue) == 16
};

typedef struct TapeSnapCCTag TapeSnapCCTag;
struct TapeSnapCCTag
{
    uint32_t id;
    uint32_t tag;
    uint32_t mark;
};

typedef struct TapeSnapCCGlobal TapeSnapCCGlobal;
struct TapeSnapCCGlobal
{
    uint32_t id;
    uint32_t sym;
};

// Lane-persistent lazy predefine activation record (O(actually-used) instead of binding all ~450 predefines, #4638).
typedef struct TapePermPredef TapePermPredef;
struct TapePermPredef
{
    uint32_t id;
    uint32_t rel_off;       // UINT32_MAX for __FLT_EVAL_METHOD__
    uint32_t length;
};

typedef struct TapePermPredefSlot TapePermPredefSlot;
struct TapePermPredefSlot
{
    uint32_t hash;
    uint32_t info;
};

// One node of the Layer 4 preamble snapshot trie.
typedef struct TapePreambleSnap TapePreambleSnap;
struct TapePreambleSnap
{
    uint32_t parent;
    uint8_t step_kind;      // BUSTER_TAPE_SNAP_STEP_*
    uint8_t angled;
    uint8_t way_system;
    uint8_t valid;
    uint64_t step_hash;
    uint64_t step_dev;
    uint64_t step_ino;
    uint32_t step_str_off;  // in cache->names: name[\0]val[\0] for DEFINE
    uint32_t step_name_len;
    uint32_t step_val_len;
    // 128-bit bloom filter of every undefined identifier queried via #ifdef/#ifndef/defined() up through this snap.
    uint64_t missing_bloom[2];
    // 8192-bit 3-hash bloom filter of every identifier referenced as token/macro/binding/tag up through this snap.
    uint64_t seen_ident_bloom[128];

    // Blob base inside cache->blob_pool.
    uint64_t blob_offset;
    uint64_t blob_bytes;

    // Sparse active TapeSlot/macro_of snapshot summary (#4638).
    uint32_t id_count;
    uint32_t snap_slot_count;
    uint32_t snap_slots_off;
    uint32_t perm_predef_count;

    // TapeFront summary.
    uint32_t keyword_count;
    uint32_t id_defined;
    uint32_t id_va_args;
    uint32_t id_va_opt;
    uint32_t macro_count;
    uint32_t body_count;
    uint32_t parameter_count;
    uint32_t info_count;
    uint32_t names_used;
    uint32_t once_count;
    uint32_t dep_count;
    uint32_t number_count;
    uint32_t string_count;
    uint32_t string_bytes_used;
    uint32_t epoch;
    uint32_t pack;
    uint32_t pack_depth;
    uint8_t pack_stack[16];
    uint32_t predef_active;
    uint32_t predef_flt_eval;
    uint32_t predef_info;
    uint32_t loc_macro_count;
    uint32_t loc_checked_to;
    uint8_t loc_lut_fallback;
    uint64_t bytes_included;
    uint64_t tokens_emitted;
    uint8_t any_once;
    uint8_t nonnull_open;
    uint32_t loc_macro_ids[64];
    uint8_t loc_macro_c0[64];
    uint8_t loc_macro_c1[64];
    uint8_t loc_lut_c0[64];
    uint8_t loc_lut_c1[64];
    uint8_t loc_lut_c2[64];
    uint32_t front_macros_off;
    uint32_t front_macro_of_off;
    uint32_t front_body_kinds_off;
    uint32_t front_body_flags_off;
    uint32_t front_body_data_off;
    uint32_t front_body_spell_off;
    uint32_t front_param_ids_off;
    uint32_t front_infos_off;
    uint32_t front_names_off;
    uint32_t front_once_infos_off;
    uint32_t pushed_count;
    uint32_t front_pushed_off;
    uint32_t front_deps_off;
    uint32_t front_numbers_off;
    uint32_t front_strings_off;
    uint32_t front_string_bytes_off;
    uint32_t front_predef_slots_off;
    uint32_t front_predef_bloom_off;
    uint32_t front_info_to_cache_off;
    uint32_t front_info_path_cap;
    uint32_t front_info_paths_off;

    // TapeCC summary.
    uint32_t cc_type_count;
    uint32_t cc_enum_type_count;
    uint32_t cc_enum_value_count;
    uint32_t cc_member_count;
    uint32_t cc_member_bucket_mask;
    uint32_t cc_member_slot_count;
    uint32_t cc_member_bucket_count;
    uint32_t cc_deferred_count;
    uint32_t cc_deferred_used;
    uint32_t cc_deferred_names_used;
    uint32_t cc_param_count;
    uint32_t cc_static_counter;
    uint32_t cc_local_static_count;
    uint32_t cc_dotted_label_count;
    uint32_t cc_forward_enum_count;
    uint32_t cc_forward_typedef_count;
    uint32_t cc_format_count;
    uint32_t cc_transparent_count;
    uint32_t cc_transparent_types[4];
    uint32_t cc_transparent_unions[4];
    uint32_t cc_transparent_names[4];
    uint32_t cc_declared_alignment;
    uint32_t cc_atomic_alignment_limit;
    uint32_t cc_underaligned_members;
    uint32_t cc_packed_records;
    uint32_t cc_packed_view_count;
    uint32_t cc_packed_view_bases[8];
    uint32_t cc_packed_views[8];
    uint32_t cc_pack;
    uint32_t cc_symbol_hooks;
    uint32_t cc_fp_depth;
    uint8_t cc_fp_stack[16];
    uint8_t cc_fp_used;
    uint8_t cc_nonnull;
    uint8_t cc_visibility;
    uint8_t cc_visibility_used;
    uint32_t cc_visibility_depth;
    uint8_t cc_visibility_stack[16];
    uint32_t cc_census_ready;
    uint32_t cc_seq_mods;
    uint32_t cc_calls;
    uint32_t cc_last;
    uint32_t cc_last_sizeof_type;
    uint32_t cc_bind_count;
    uint32_t cc_binds_off;
    uint32_t cc_tag_count;
    uint32_t cc_tags_off;
    uint32_t cc_global_count;
    uint32_t cc_globals_off;
    uint32_t cc_types_off;
    uint32_t cc_type_classes_off;
    uint32_t cc_enum_types_off;
    uint32_t cc_enum_type_classes_off;
    uint32_t cc_enum_values_off;
    uint32_t cc_members_off;
    uint32_t cc_member_bucket_idx_off;
    uint32_t cc_member_buckets_off;
    uint32_t cc_member_indexes_off;
    uint32_t cc_deferred_off;
    uint32_t cc_deferred_kinds_off;
    uint32_t cc_deferred_data_off;
    uint32_t cc_deferred_names_off;
    uint32_t cc_params_off;
    uint32_t cc_local_statics_off;
    uint32_t cc_dotted_labels_off;
    uint32_t cc_forward_enums_off;
    uint32_t cc_forward_typedefs_off;
    uint32_t cc_format_off;
    uint32_t cc_literal_sets_off;
    uint32_t cc_census_off;

    // TapeCompiled summary.
    uint32_t obj_sym_count;
    uint32_t obj_names_used;
    uint32_t obj_fixup_count;
    uint32_t obj_function_count;
    uint32_t obj_return_count;
    uint32_t obj_alias_count;
    uint32_t obj_labels;
    uint32_t obj_labeled[64];  // TapeCompiled.labeled
    uint8_t obj_tls;
    uint32_t obj_section_align[9];
    uint32_t obj_section_syms[9];
    uint32_t obj_sec_used[9];
    uint32_t obj_reloc_counts[9];
    uint32_t obj_syms_off;
    uint32_t obj_sym_calls_off;
    uint32_t obj_names_off;
    uint32_t obj_fixups_off;
    uint32_t obj_functions_off;
    uint32_t obj_returns_off;
    uint32_t obj_aliases_off;
    uint32_t obj_sec_off[9];
    uint32_t obj_reloc_off[9];

    // Reporting variant (c_tape_r) warning suffix after "In file included from <main>:<line>:\n".
    uint32_t report_suffix_off;
    uint32_t report_suffix_len;
    uint32_t report_warnings;
    uint8_t report_only;
    uint8_t report_pad[3];

    // Layer 5/6 L1D monotonic bloom filters saved across preamble snapshots.
    uint64_t active_macro_bloom[256];
    uint64_t active_macro_bloom256[4];
    uint64_t kw_macro_bits[4];
    uint64_t cc_typedef_bloom[64];
};

// One leading directive parsed from a main file by the pure-byte preamble scanner.
typedef struct TapePreambleStep TapePreambleStep;
struct TapePreambleStep
{
    uint8_t kind;           // BUSTER_TAPE_SNAP_STEP_INCLUDE or _DEFINE
    uint8_t angled;
    uint32_t name_off;      // offset from main file start
    uint32_t name_len;
    uint32_t val_off;       // offset from main file start (for DEFINE)
    uint32_t val_len;
    uint32_t after_offset;  // byte offset from main file start right after '\n'
    uint32_t resolved_file; // Layer 3 cache->files index (UINT32_MAX if unresolved)
    uint32_t resolved_way;
};

// Per-compile preamble plan computed before entering front/cc.
typedef struct TapePreamblePlan TapePreamblePlan;
struct TapePreamblePlan
{
    TapePreambleStep steps[BUSTER_TAPE_CACHE_PREAMBLE_MAX];
    uint32_t step_count;
    uint32_t restore_snap;       // index in cache->snaps (UINT32_MAX if none)
    uint32_t resume_step;        // first uncached step index (0..step_count)
    uint32_t resume_offset;      // byte offset in main file where lexing resumes
    uint32_t report_inc_step;    // step index that transitioned report_warnings 0 -> >0 (UINT32_MAX if none)
    uint32_t deferred_steps[BUSTER_TAPE_CACHE_DEFERRED_MAX]; // step indices of leading empty #defines skipped over trie
    uint32_t deferred_count;
    uint32_t main_size;
    struct stat main_stat;
    bool active;                 // true if running on cache->arena
};

// Cached lazy predefines table (Layer 2).
typedef struct TapeCachePredef TapeCachePredef;
struct TapeCachePredef
{
    uint64_t text_hash;
    uint32_t text_len;
    uint32_t flt_eval_method;
    uint32_t src_pool_offset;    // persistent copy in front_span if from predefines_path, else 0
    uint32_t src_pool_len;
    uint32_t eager_off[16];
    uint8_t eager_len[16];
    uint32_t eager_count;
    uint32_t push_off[8];
    uint8_t push_len[8];
    uint32_t push_count;
    uint64_t bloom[64];
    uint32_t slots_hash[BUSTER_TAPE_CACHE_PREDEF_SLOTS];
    uint32_t slots_info[BUSTER_TAPE_CACHE_PREDEF_SLOTS];
    bool valid;
    bool from_path;
};

// Layer 5: external macro dependency of a cached preprocessed header (prehashed for 2-cycle TapeSlot lookup).
typedef struct TapeHeaderDep TapeHeaderDep;
struct TapeHeaderDep
{
    uint64_t expected_hash; // 0: must be undefined; != 0: defined (and match canonical hash when exact != 0)
    uint8_t name16[16];     // zero-padded first 16 bytes (matches TapeSlot.name directly)
    uint32_t name_hash;     // precomputed tape_ident_name_hash
    uint32_t name_off;      // offset in cache->names
    uint32_t perm_id;       // permanent lane TapeIdents id (direct O(1) macro_of[perm_id], #4638)
    uint16_t name_len;
    uint8_t exact;          // 0: existence only (#ifdef/#ifndef/defined/guard); 1: exact macro definition hash
    uint8_t flags;          // bit 0: MAY_PREDEF (name_len >= 2 && name[0] == '_')
};

// Layer 5: unique identifier spelling referenced by a cached header's tokens, macro ops, or guards.
typedef struct TapeHeaderIdent TapeHeaderIdent;
struct TapeHeaderIdent
{
    uint8_t name16[16];     // zero-padded first 16 bytes (matches TapeSlot.name directly)
    uint32_t name_hash;     // precomputed tape_ident_name_hash
    uint32_t name_off;      // offset in cache->names
    uint32_t perm_id;       // permanent lane TapeIdents id (#4638)
    uint16_t name_len;
    uint8_t flags;          // BUSTER_HIDENT_*
    uint8_t pad;
};

// Per-unit cached macro definition hash (keyed by generation to avoid per-unit memset).
typedef struct TapeCacheMacroHash TapeCacheMacroHash;
struct TapeCacheMacroHash
{
    uint64_t hash;
    uint32_t gen;
    uint32_t pad;
};

// Layer 5: header or nested header touched by a cached header (for guards, #pragma once, and LAZY macro info).
typedef struct TapeHeaderSubFile TapeHeaderSubFile;
struct TapeHeaderSubFile
{
    uint32_t cache_file;     // index in cache->files
    uint32_t guard_id;       // permanent lane ident id (0 if no guard)
    uint8_t system;
    uint8_t once;
    uint8_t pad[2];
};

// Layer 5: -MD dependency observation replayed for a cached header.
typedef struct TapeHeaderSubDep TapeHeaderSubDep;
struct TapeHeaderSubDep
{
    uint32_t cache_file;
    uint8_t system;
    uint8_t pad[3];
};

// Layer 5: net macro mutation produced by a cached header.
typedef struct TapeHeaderMacroOp TapeHeaderMacroOp;
struct TapeHeaderMacroOp
{
    uint32_t name_id;       // permanent lane ident id (#4638)
    uint32_t name_hash;     // precomputed tape_ident_name_hash
    uint32_t a;             // LAZY: text offset in front_span; BODY: offset in entry body arrays
    uint32_t b;             // LAZY: index in entry->sub_files; BODY: body_count
    uint32_t param_off;     // BODY: offset in entry param_ids
    uint32_t plain;         // BODY: FrontMacro.plain
    uint32_t used;          // BODY: FrontMacro.used
    uint8_t op_kind;        // BUSTER_TAPE_HOP_*
    uint8_t flags;          // FrontMacro.flags (without DISABLED/SIMPLE/CACHED)
    uint8_t param_count;    // BODY: FrontMacro.parameter_count
    uint8_t extra;          // bit 0: was_existing; bit 1: undef_first
};

// Layer 5: one cached preprocessed slice of (cache_file, system, start_offset, start_cond_sig).
typedef struct TapeHeaderEntry TapeHeaderEntry;
struct TapeHeaderEntry
{
    uint32_t cache_file;
    uint32_t start_offset;      // canonical byte offset inside header file (past leading whitespace)
    uint32_t end_offset;        // END_INCLUDE: byte offset of '#' of #include; END_EOF: 0
    uint32_t start_cond_sig;    // packed conditional depth + else_seen + guard_state + guard_depth_rel
    uint32_t end_cond_sig;      // END_INCLUDE: packed conditional/guard state at end_offset
    uint32_t end_guard_id;      // END_INCLUDE: permanent ident id of file->guard_candidate (0 if none)
    uint8_t system;
    uint8_t valid;
    uint8_t end_kind;           // BUSTER_TAPE_HEND_EOF or BUSTER_TAPE_HEND_INCLUDE
    uint8_t decl_state;         // BUSTER_TAPE_HDECL_*
    uint32_t decl_index;        // index in cache->decls[] when decl_state == READY
    uint32_t root_dir_way;      // info->directory when has_include_next != 0
    uint8_t has_include_next;
    uint8_t decl_fallbacks;
    uint16_t decl_hits;
    uint64_t kw_used_bits[4];
    uint64_t req_bloom256[4];   // 256-bit AVX2 pre-filter over non-predef positive macro deps
    uint64_t add_bloom256[4];   // 256-bit AVX2 union of all non-UNDEF ops' bloom256 bits (#4638)
    uint64_t bytes_included;

    // Direct literal #include chaining metadata for HEND_INCLUDE slices (UINT32_MAX if ineligible).
    uint32_t inc_cache_file;
    uint32_t inc_after_offset;      // byte offset right after #include line
    uint32_t inc_next_start_offset; // canonical next slice start_offset past whitespace
    uint32_t inc_dir_way;           // info->directory for "..." quotes, UINT32_MAX for <...>
    uint8_t inc_system;
    uint8_t inc_edge_only;          // 1: 0-byte immediate #include edge (no blob payload)
    uint8_t op_flags;               // bit0: UNDEF, bit1: BODY, bit2: kw-id, bit3: undef_first (#4638)
    uint8_t pad_inc;
    uint32_t fail_neg_id;           // CDCL watched literal: permanent ident id of a negative dep / non-colliding ident

    uint64_t blob_offset;
    uint32_t dep_count;
    uint32_t pos_dep_count;         // prefix of deps[] with expected_hash != 0 || flags != 0
    uint32_t ident_count;
    uint32_t sub_file_count;
    uint32_t sub_dep_count;
    uint32_t op_count;
    uint32_t body_tok_count;
    uint32_t param_id_count;
    uint32_t tok_count;
    uint32_t number_count;
    uint32_t string_count;
    uint32_t string_bytes_len;

    uint32_t deps_off;
    uint32_t idents_off;
    uint32_t sub_files_off;
    uint32_t sub_deps_off;
    uint32_t ops_off;
    uint32_t body_kinds_off;
    uint32_t body_flags_off;
    uint32_t body_data_off;
    uint32_t body_spell_off;
    uint32_t param_ids_off;
    uint32_t tok_kinds_off;
    uint32_t tok_data_off;
    uint32_t numbers_off;
    uint32_t strings_off;
    uint32_t string_bytes_off;
    uint32_t nc_bloom_count;        // merged count of negative deps + (TOKEN | OP_NOCOLLIDE) idents (#4638)
    uint32_t nc_hashes_off;         // uint32_t[nc_bloom_count]
    uint32_t nc_ids_off;            // uint32_t[nc_bloom_count] permanent lane ident ids (#4638)
};

// Layer 5b: AVX-512 bloom-indexed conditional-dispatch header (for unguarded multi-include headers).
#define BUSTER_TAPE_CH_DU_MAX              16u

typedef struct TapeCondBlock TapeCondBlock;
struct TapeCondBlock
{
    uint32_t pos_hash;
    uint32_t pos_id;                // permanent lane ident id (#4638)
    uint32_t neg_hash;
    uint32_t neg_id;                // permanent lane ident id (0 if no neg)
    uint32_t body_start;
    uint32_t body_end;
    uint8_t has_neg;
    uint8_t item_slot;
    uint16_t pad;
};

typedef struct TapeCondItem TapeCondItem;
struct TapeCondItem
{
    uint8_t kind;
    uint8_t pad[3];
    uint32_t a;
    uint32_t b;
};

typedef struct TapeCondHeader TapeCondHeader;
struct TapeCondHeader
{
    uint32_t item_count;
    uint32_t cond_count;
    uint32_t items_off;
    uint32_t blocks_off;
    uint32_t pos_hashes_off;
    uint64_t blob_offset;
    uint32_t du_count;              // >0: every CH_SPAN contains only simple #define/#undef over these symbols
    uint32_t du_ids[BUSTER_TAPE_CH_DU_MAX];
};

// Layer 5: per-lane transient recorder state active while recording one header.
typedef struct TapeHeaderRecWrite TapeHeaderRecWrite;
struct TapeHeaderRecWrite
{
    uint32_t id;
    uint8_t was_existing;
    uint8_t undef_first;
    uint8_t pad[2];
};

typedef struct TapeHeaderRec TapeHeaderRec;
struct TapeHeaderRec
{
    uint32_t cache_file;
    uint32_t root_info;
    uint32_t depth;
    uint32_t start_offset;
    uint32_t start_cond_sig;
    uint32_t start_tok;
    uint32_t start_num;
    uint32_t start_str;
    uint32_t start_str_bytes;
    uint32_t start_dep;
    uint32_t start_diag_depth;
    uint64_t start_bytes;
    uint32_t root_dir_way;
    uint8_t system;
    bool tainted;
    bool whole;
    bool has_include_next;
    uint64_t kw_used_bits[4];
    uint32_t rec_gen;
    uint32_t dep_count;
    TapeHeaderDep deps[BUSTER_TAPE_HREC_DEPS_MAX];
    uint32_t dep_hash[BUSTER_TAPE_HREC_DEP_HASH_SLOTS];
    uint32_t write_count;
    TapeHeaderRecWrite writes[BUSTER_TAPE_HREC_WRITES_MAX];
    uint32_t write_hash[BUSTER_TAPE_HREC_WRITE_HASH_SLOTS];
    uint32_t sub_count;
    uint32_t sub_infos[BUSTER_TAPE_HREC_SUBS_MAX];
    uint32_t sub_guards[BUSTER_TAPE_HREC_SUBS_MAX];
};

// Layer 6: per-slice TapeCC file-scope declaration delta cache.
typedef struct TapeDeclExtType TapeDeclExtType;
struct TapeDeclExtType
{
    uint32_t slot;          // index in decl's need_lids[]
    uint32_t size;
    uint32_t align;
    uint32_t type_deco;     // for typedef: expected low decoration bits of pre_binding.type
    uint64_t layout_hash;   // member layout hash for complete STRUCT/UNION when compiled code is cached
    uint8_t is_tag;         // 0: cc->bindings[id] (TYPEDEF); 1: cc->tags[id]
    uint8_t kind;
    uint8_t flags;
    uint8_t abi;
    uint8_t cls;
    uint8_t qualified;
    uint8_t marks;
    uint8_t vector_state;
};

typedef struct TapeDeclExtVal TapeDeclExtVal;
struct TapeDeclExtVal
{
    uint32_t slot;          // index in decl's need_lids[]
    uint32_t type_ref;      // relocated type handle of expected constant
    int64_t imm;
    uint8_t flags;
    uint8_t pad[7];
};

typedef struct TapeDeclExtGlobal TapeDeclExtGlobal;
struct TapeDeclExtGlobal
{
    uint32_t slot;          // index in decl's need_lids[]
    uint32_t sym_flags;     // expected (flags & ~REFERENCED) | (extra_flags << 8)
    uint32_t post_sym_flags; // resulting (flags & ~REFERENCED) | (extra_flags << 8) after slice
    uint32_t pad;
    uint64_t val_type_sig;  // 64-bit structural fingerprint of TapeValue.type
    uint64_t sym_type_sig;  // 64-bit structural fingerprint of TapeObjSym.type
    uint8_t val_kind;       // TAPE_VALUE_GLOBAL / GLOBAL_GOT / TLS
    uint8_t val_flags;      // expected TapeValue.flags
    uint8_t sym_calls;      // expected obj->sym_calls[sym]
    uint8_t mark_referenced; // 1 if slice referenced this external sym
    uint32_t pad2;
};

typedef struct TapeDeclTextReloc TapeDeclTextReloc;
struct TapeDeclTextReloc
{
    uint32_t rel_offset;    // byte offset relative to first_fn_start
    uint32_t target;        // 0x00000000|rel_new_sym, 0x40000000|ext_glob_idx, 0x80000000|section_idx
    int64_t addend;         // for section_syms[TEXT/RODATA], relative to slice section start
    uint32_t type;          // ELF relocation type
    uint32_t pad;
};

typedef struct TapeDeclBucketEntry TapeDeclBucketEntry;
struct TapeDeclBucketEntry
{
    uint32_t rec_rel;       // relative record index in decl's types[]
    uint32_t slot;          // member name index in decl's need_lids[]
    uint32_t type_ref;      // relocated member type handle
    uint32_t offset;
    uint32_t member_index;  // per-way member index in its record (#4387)
};

typedef struct TapeDeclFormat TapeDeclFormat;
struct TapeDeclFormat
{
    uint32_t rel_sym;
    uint32_t mark;
    uint32_t nonnull;
    uint32_t pad;
};

typedef struct TapeDeclBinding TapeDeclBinding;
struct TapeDeclBinding
{
    uint32_t slot;          // index in decl's need_lids[]
    uint32_t type_ref;      // relocated type handle
    uint32_t rel_sym;       // relative sym index (for GLOBAL / GLOBAL_GOT / TLS)
    int32_t disp;
    int64_t imm;
    uint8_t kind;
    uint8_t flags;
    uint8_t reg;
    uint8_t index;
    uint8_t pad[4];
};

typedef struct TapeDeclTag TapeDeclTag;
struct TapeDeclTag
{
    uint32_t slot;          // index in decl's need_lids[]
    uint32_t type_ref;      // relocated type handle
    uint32_t tag_mark;
};

typedef struct TapeDeclGlobal TapeDeclGlobal;
struct TapeDeclGlobal
{
    uint32_t slot;          // index in decl's need_lids[]
    uint32_t rel_sym;
};

typedef struct TapeDeclTagComplete TapeDeclTagComplete;
struct TapeDeclTagComplete
{
    uint32_t ext_idx;       // index in decl's ext_types[]
    uint32_t size;
    uint32_t align;
    uint32_t rel_first;     // relative member index in decl's members[]
    uint32_t count;
    uint32_t tag_slot_p1;   // need_lids slot + 1, or 0
    uint8_t kind;
    uint8_t flags;
    uint8_t abi;
    uint8_t cls;
    uint8_t qualified;
    uint8_t marks;
    uint8_t vector_state;
    uint8_t pad;
};

typedef struct TapeHeaderDecl TapeHeaderDecl;
struct TapeHeaderDecl
{
    uint64_t blob_offset;
    uint32_t entry_idx;
    uint32_t need_count;
    uint32_t ext_type_count;
    uint32_t ext_val_count;
    uint32_t ext_glob_count;
    uint32_t type_count;
    uint32_t enum_type_count;
    uint32_t enum_value_count;
    uint32_t member_count;
    uint32_t bucket_entry_count;
    uint32_t param_count;
    uint32_t sym_count;
    uint32_t obj_names_bytes;
    uint32_t format_count;
    uint32_t binding_write_count;
    uint32_t tag_write_count;
    uint32_t global_write_count;
    uint32_t tag_complete_count;
    uint32_t func_count;
    uint32_t return_count;
    uint32_t text_len;
    uint32_t text_reloc_count;
    uint32_t rodata_len;
    uint32_t no_tag_count;
    uint32_t fn_target_unit;
    uint32_t text_align;
    uint32_t rodata_align;

    uint32_t need_lids_off;
    uint32_t ext_types_off;
    uint32_t ext_vals_off;
    uint32_t ext_globs_off;
    uint32_t types_off;
    uint32_t type_classes_off;
    uint32_t enum_types_off;
    uint32_t enum_type_classes_off;
    uint32_t enum_values_off;
    uint32_t members_off;
    uint32_t bucket_entries_off;
    uint32_t params_off;
    uint32_t syms_off;
    uint32_t sym_calls_off;
    uint32_t obj_names_off;
    uint32_t formats_off;
    uint32_t bindings_off;
    uint32_t tags_off;
    uint32_t globals_off;
    uint32_t tag_completes_off;
    uint32_t functions_off;
    uint32_t returns_off;
    uint32_t text_off;
    uint32_t text_relocs_off;
    uint32_t rodata_off;
    uint32_t no_tag_slots_off;

    // Compact direct-perm_id replay tables for zero-translation Layer 6 replay (#4638).
    uint32_t td_check_count;
    uint32_t need_ids_off;          // uint32_t[need_count] permanent lane ident ids
    uint32_t td_check_hashes_off;
    uint32_t td_check_ids_off;      // uint32_t[td_check_count] permanent lane ident ids

    uint8_t declared_alignment;
    uint8_t underaligned_members;
    uint8_t packed_records;
    uint8_t symbol_hooks;
    uint8_t obj_tls;
    uint8_t fn_flags;
    uint8_t rodata_align_mod;
    uint8_t pad;
};

typedef struct TapeDeclReplaySlot TapeDeclReplaySlot;
struct TapeDeclReplaySlot
{
    uint32_t entry_idx;
    uint32_t id_off;        // offset in cache->decl_replay_ids
    uint32_t id_count;
    uint32_t pad;
};

// Transient Layer 6 recording scratch buffer (allocated once in cache mmap).
typedef struct TapeDeclRec TapeDeclRec;
struct TapeDeclRec
{
    uint32_t entry_idx;
    uint32_t id_off;
    uint32_t id_count;
    uint32_t type_start;
    uint32_t enum_type_start;
    uint32_t enum_val_start;
    uint32_t member_start;
    uint32_t param_start;
    uint32_t sym_start;
    uint32_t obj_names_start;
    uint32_t deferred_start;
    uint32_t inline_start;
    uint32_t tentative_start;
    uint32_t weak_name_start;
    uint32_t weak_alias_start;
    uint32_t discarded_start;
    uint32_t format_start;
    uint32_t transparent_start;
    uint32_t packed_view_start;
    uint32_t fwd_enum_start;
    uint32_t fwd_td_start;
    uint32_t vec_made_start;
    uint32_t vec_pend_start;
    uint32_t f80_start;
    uint32_t wide_start;
    uint32_t fixup_start;
    uint32_t func_start;
    uint32_t return_start;
    uint32_t alias_start;
    uint32_t static_cnt_start;
    uint32_t local_stat_start;
    uint32_t dotted_start;
    uint32_t placed_start;     // #4252's placed symbols and named sections, and the bytes and relocations the latter hold
    uint32_t extra_start;
    uint64_t extra_used_start;
    uint32_t sec_used_start[9];
    uint32_t reloc_start[9];
    uint32_t sec_align_start[9];
    uint8_t decl_align_start;
    uint8_t underaligned_start;
    uint8_t packed_rec_start;
    uint8_t symbol_hooks_start;
    uint8_t obj_tls_start;
    uint8_t pad[3];
    // Pre-slice snapshots for each e->idents[0..id_count-1]:
    uint64_t pre_bindings[BUSTER_TAPE_HREC_IDENTS_MAX * 2u]; // sizeof(TapeValue) == 16
    uint32_t pre_tags[BUSTER_TAPE_HREC_IDENTS_MAX];
    uint32_t pre_tag_marks[BUSTER_TAPE_HREC_IDENTS_MAX];
    uint32_t pre_globals[BUSTER_TAPE_HREC_IDENTS_MAX];
    uint32_t pre_sym_flags[BUSTER_TAPE_HREC_IDENTS_MAX];
    uint32_t pre_sym_type[BUSTER_TAPE_HREC_IDENTS_MAX];
    uint8_t pre_sym_calls[BUSTER_TAPE_HREC_IDENTS_MAX];
    uint64_t pre_tag_types[BUSTER_TAPE_HREC_IDENTS_MAX * 4u]; // sizeof(TapeType) == 32
    uint32_t lid_to_slot[BUSTER_TAPE_HREC_IDENTS_MAX];
    uint32_t need_lids[BUSTER_TAPE_HREC_IDENTS_MAX];
    TapeDeclExtType ext_types[BUSTER_TAPE_DECL_EXT_MAX];
    uint32_t ext_type_bases[BUSTER_TAPE_DECL_EXT_MAX];
    TapeDeclExtVal ext_vals[BUSTER_TAPE_DECL_EXT_MAX];
    TapeDeclExtGlobal ext_globs[BUSTER_TAPE_DECL_EXT_MAX];
    uint32_t ext_glob_syms[BUSTER_TAPE_DECL_EXT_MAX];
    TapeDeclTextReloc text_relocs[256];
    uint32_t no_tag_slots[BUSTER_TAPE_DECL_EXT_MAX];
    TapeDeclBucketEntry bucket_entries[BUSTER_TAPE_DECL_MEMBERS_MAX];
    TapeDeclFormat formats[256];
    TapeDeclBinding binding_writes[BUSTER_TAPE_DECL_WRITES_MAX];
    TapeDeclTag tag_writes[BUSTER_TAPE_DECL_WRITES_MAX];
    TapeDeclGlobal global_writes[BUSTER_TAPE_DECL_WRITES_MAX];
    TapeDeclTagComplete tag_completes[64];
    uint32_t tag_complete_bases[64];
    uint32_t need_perm_ids[BUSTER_TAPE_HREC_IDENTS_MAX];
    uint32_t td_check_hashes[BUSTER_TAPE_HREC_IDENTS_MAX];
    uint32_t td_check_ids[BUSTER_TAPE_HREC_IDENTS_MAX];
};

typedef struct TapeCacheNameSlot TapeCacheNameSlot;
struct TapeCacheNameSlot
{
    uint32_t off;
    uint16_t len;
    uint16_t sym;
};

struct CTapeLaneCache
{
    // Layer 1: persistent 16 GB arena + pre-mapped spans.
    TapeArena arena;
    TapeLaneSpans spans;
    uint64_t meta_size;

    // Persistent read-only text pool cursor inside spans.front_span ([TEXT_START .. TEXT_END)).
    uint32_t text_pool_used;

    // Options fingerprint governing Layer 2 + Layer 4 validity.
    uint64_t opt_hash;
    uint32_t opt_dir_count;
    uint32_t opt_angled_first;
    uint32_t opt_macro_count;
    uint32_t opt_flt_eval;
    uint32_t opt_predef_len;
    uint64_t opt_predef_hash;
    uint32_t opt_flags;          // packed boolean request flags
    bool opt_valid;

    // Persistent command-line -D/-U synthetic text in text pool.
    uint32_t cmdline_text_off;
    uint32_t cmdline_text_len;

    // Layer 2: cached predefines index.
    TapeCachePredef predef;

    // Layer 3: persistent directory FDs, listings, header files, and include resolution cache.
    uint64_t dir_key_hash;
    uint32_t dir_count;
    uint32_t dir_angled_first;
    uint32_t dir_path_off[BUSTER_TAPE_CACHE_DIRS_MAX];
    uint32_t dir_path_len[BUSTER_TAPE_CACHE_DIRS_MAX];
    int dir_fds[BUSTER_TAPE_CACHE_DIRS_MAX];
    uint8_t dir_system[BUSTER_TAPE_CACHE_DIRS_MAX];
    uint8_t dir_listed[BUSTER_TAPE_CACHE_DIRS_MAX];
    uint8_t dir_misses[BUSTER_TAPE_CACHE_DIRS_MAX];
    const uint64_t* dir_names[BUSTER_TAPE_CACHE_DIRS_MAX];
    uint32_t dir_name_masks[BUSTER_TAPE_CACHE_DIRS_MAX];
    bool dirs_valid;

    uint32_t file_count;
    TapeCacheFile files[BUSTER_TAPE_CACHE_FILES_MAX];
    uint32_t file_by_path[BUSTER_TAPE_CACHE_FILE_SLOTS]; // file_index + 1, open-addressed by path hash
    uint32_t inc_count;
    TapeCacheIncEntry inc_map[BUSTER_TAPE_CACHE_INC_SLOTS];

    // Layer 4: preamble snapshot trie + blob pool.
    uint32_t snap_count;
    uint32_t snap_table[BUSTER_TAPE_CACHE_SNAP_SLOTS];   // snap_index + 1, open-addressed by (parent, step_kind, step_hash)
    uint64_t seen_edges[4096];                           // 2-hit promotion filter for preamble edges
    TapePreambleSnap snaps[BUSTER_TAPE_CACHE_SNAPS_MAX];
    uint8_t cc_builtin_ids[1024];                        // saved TapeCC id_va_start..mode_ids block from snap[0]
    uint32_t cc_builtin_ids_len;

    // Layer 5: order-independent compositional slice per-header preprocessed cache.
    uint32_t header_count;
    uint32_t unit_gen;
    uint32_t hrec_ident_gen;
    uint32_t hrec_ident_pad;
    uint32_t header_slice_head[BUSTER_TAPE_CACHE_SLICE_SLOTS]; // entry_index + 1 bucket head by (cf_idx, start_offset, start_cond_sig)
    uint8_t header_taints[BUSTER_TAPE_CACHE_FILES_MAX];        // slice taints per cache_file (255 = dead/thrashing)
    uint8_t header_whole_taints[BUSTER_TAPE_CACHE_FILES_MAX];  // whole-header taints per cache_file (>= 2 falls back to slices)
    uint16_t header_hits_cf[BUSTER_TAPE_CACHE_FILES_MAX];
    uint16_t header_misses_cf[BUSTER_TAPE_CACHE_FILES_MAX];
    uint32_t file_guard_id[BUSTER_TAPE_CACHE_FILES_MAX];       // permanent lane ident id of file's include guard (0: unknown)
    uint8_t header_route[BUSTER_TAPE_CACHE_FILES_MAX];         // 0: normal, 1: step-0 reportable bail, 2: step-0 non-reportable bail
    uint8_t header_route_way_sys[BUSTER_TAPE_CACHE_FILES_MAX];
    const char* header_route_reason[BUSTER_TAPE_CACHE_FILES_MAX];
    uint32_t header_next[BUSTER_TAPE_CACHE_HEADERS_MAX];       // entry_index + 1 next in bucket
    TapeHeaderEntry headers[BUSTER_TAPE_CACHE_HEADERS_MAX];
    TapeHeaderRec* hrec;
    uint32_t* hrec_id_map;                                     // scratch [BUSTER_TAPE_HREC_IDENTS_MAX]
    uint32_t* hrec_ident_hash;                                 // scratch [8192] for commit-time ident dedup (gen<<16 | (local+1))
    TapeCacheMacroHash* macro_hashes;                          // [BUSTER_TAPE_CACHE_MACRO_HASHES] per-unit cached macro hashes
    uint64_t* unit_cf_to_info;                                 // [BUSTER_TAPE_CACHE_FILES_MAX] ((uint64_t)unit_gen << 32) | info_idx

    // Layer 6: TapeCC file-scope declaration delta cache.
    uint32_t decl_count;
    uint32_t decl_replay_count;
    uint32_t decl_replay_ids_used;
    uint32_t decl_pad;
    TapeHeaderDecl decls[BUSTER_TAPE_CACHE_DECLS_MAX];
    TapeDeclRec* decl_rec;
    TapeDeclReplaySlot* decl_replays;
    uint32_t* decl_replay_ids;

    // Layer 5b: bloom-indexed conditional-dispatch headers (#4638).
    _Alignas(64) uint64_t active_macro_bloom[256];    // 16384-bit (2 KB) L1D monotonic bloom filter of active macro hashes
    _Alignas(32) uint64_t active_macro_bloom256[4];   // 256-bit AVX2 monotonic bloom filter for 1-instruction slice pre-filtering
    uint32_t cond_header_count;
    uint8_t file_cond_idx[BUSTER_TAPE_CACHE_FILES_MAX];        // 0: untried, 1..CONDS_MAX: index+1, 255: ineligible
    TapeCondHeader cond_headers[BUSTER_TAPE_CACHE_CONDS_MAX];
    uint32_t cond_span_starts[BUSTER_TAPE_CH_ITEMS_MAX];
    uint32_t cond_span_ends[BUSTER_TAPE_CH_ITEMS_MAX];
    uint32_t cond_span_pos;
    uint32_t cond_span_count;
    uint32_t cond_span_cidx;
    uint32_t cond_ran_mask;
    uint32_t cond_ran_du_m[BUSTER_TAPE_CACHE_CONDS_MAX][BUSTER_TAPE_CH_DU_MAX];

    // Persistent string/name arena inside cache mmap (with packed 1-cache-line O(1) intern hash table).
    uint32_t names_used;
    uint32_t name_intern_count;
    uint8_t* names;
    TapeCacheNameSlot name_slots[BUSTER_TAPE_CACHE_NAME_SLOTS];

    // Persistent listing hashes arena inside cache mmap (1 MB).
    uint32_t listing_used;
    uint32_t listing_cap;
    uint64_t* listing_pool;

    // Persistent snapshot blob pool inside cache mmap.
    uint64_t blob_used;
    uint64_t blob_cap;
    uint8_t* blob_pool;

    // Persistent lane-private inline assembly template cache (zero pages faulted when unused, #4637).
    TapeAsmCache* asm_cache;

    // Persistent monotonic lane TapeIdents + sparse TapeCC dirty tracking (#4638).
    TapeIdents perm_idents;
    bool perm_ready;
    bool perm_need_reset;
    bool perm_snap_mutated;
    bool cc_dirty_overflow;
    uint32_t perm_keyword_count;
    uint32_t perm_id_defined;
    uint32_t perm_id_va_args;
    uint32_t perm_id_va_opt;
    uint32_t perm_dirty_count;
    uint32_t perm_active_snap;
    uint32_t perm_snap_dirty_mark;
    uint32_t perm_snap_macro_count;
    uint32_t perm_predef_count;
    uint8_t perm_kw_kinds[256];
    TapePermPredef perm_predefs[BUSTER_TAPE_CACHE_PERM_PREDEFS_MAX];
    TapePermPredefSlot perm_predef_slots[BUSTER_TAPE_CACHE_PREDEF_SLOTS];
    uint32_t* perm_dirty_ids;
    uint32_t* perm_macro_of;
    uint32_t* cc_dirty_bind_ids;
    uint32_t cc_dirty_bind_count;
    uint32_t* cc_dirty_tag_ids;
    uint32_t cc_dirty_tag_count;
    uint32_t* cc_dirty_global_ids;
    uint32_t cc_dirty_global_count;
    uint32_t cc_active_snap;
    uint32_t cc_dirty_id_n;
    uint32_t cc_dirty_type_count;
    uint32_t cc_dirty_enum_type_count;
    uint32_t cc_dirty_sym_count;
    uint32_t cc_dirty_member_buckets;
    uint32_t cc_dirty_sec_used[9];

    // Zero-copy persistent same-snapshot watermark state (#4638).
    uint32_t front_active_snap;
    uint32_t front_snap_epoch;
    uint32_t front_snap_macro_count;
    uint32_t front_snap_info_count;
    uint32_t front_snap_info_path_cap;
    uint32_t front_snap_dirty_macro_count;
    uint32_t front_snap_dirty_macros[256];
    uint32_t front_snap_slot_undo_count;
    TapeSnapSlot front_snap_slot_undo[64];
    bool front_snap_macros_overflow;
    bool front_snap_infos_mutated;
    bool front_snap_info_paths_dirty;
    bool front_snap_bloom_dirty;
    bool front_snap_arrays_detached;
    bool front_includes_dirty;

    uint32_t cc_snap_type_count;
    uint32_t cc_snap_enum_type_count;
    bool cc_snap_types_dirty;
    bool cc_snap_enum_types_dirty;
    bool cc_snap_members_dirty;
    bool cc_snap_binds_dirty;
    bool cc_snap_tags_dirty;
    bool cc_snap_globals_dirty;
    uint32_t cc_snap_bind_undo_count;
    uint32_t cc_snap_tag_undo_count;
    uint32_t cc_snap_global_undo_count;
    TapeSnapCCBind cc_snap_bind_undo[256];
    TapeSnapCCTag cc_snap_tag_undo[64];
    TapeSnapCCGlobal cc_snap_global_undo[64];
};

static inline uint32_t tape_cache_slice_bucket(uint32_t cf_idx, uint32_t start_offset, uint32_t start_cond_sig)
{
    uint32_t h = cf_idx * UINT32_C(2654435761) ^ (start_offset * UINT32_C(2246822519)) ^ (start_cond_sig * UINT32_C(3266489917));
    h ^= h >> 16;
    return h & (BUSTER_TAPE_CACHE_SLICE_SLOTS - 1u);
}

static inline uint64_t tape_cache_hash_bytes(const void* data, uint64_t len, uint64_t seed)
{
    const uint8_t* p = (const uint8_t*)data;
    uint64_t h = seed ^ (len * UINT64_C(0x9e3779b97f4a7c15));
    uint64_t i = 0;
    while (i + 8u <= len)
    {
        uint64_t w;
        memcpy(&w, p + i, 8u);
        h = _mm_crc32_u64(h, w);
        i += 8u;
    }
    while (i < len)
    {
        h = _mm_crc32_u8((uint32_t)h, p[i]) | (h & UINT64_C(0xffffffff00000000));
        i += 1u;
    }
    h ^= h >> 33;
    h *= UINT64_C(0xff51afd7ed558ccd);
    h ^= h >> 33;
    return h | 1u;
}

static inline uint64_t tape_cache_bloom_hash(const uint8_t* s, uint32_t len)
{
    return tape_cache_hash_bytes(s, len, UINT64_C(0x6c62272e07bb0142));
}

static inline void tape_cache_bloom_set(uint64_t bloom[2], const uint8_t* s, uint32_t len)
{
    const uint64_t h = tape_cache_bloom_hash(s, len);
    const uint32_t b0 = (uint32_t)h & 127u;
    const uint32_t b1 = (uint32_t)(h >> 16) & 127u;
    bloom[b0 >> 6] |= UINT64_C(1) << (b0 & 63u);
    bloom[b1 >> 6] |= UINT64_C(1) << (b1 & 63u);
}

static inline bool tape_cache_bloom_has(const uint64_t bloom[2], const uint8_t* s, uint32_t len)
{
    const uint64_t h = tape_cache_bloom_hash(s, len);
    const uint32_t b0 = (uint32_t)h & 127u;
    const uint32_t b1 = (uint32_t)(h >> 16) & 127u;
    return ((bloom[b0 >> 6] >> (b0 & 63u)) & 1u) != 0 && ((bloom[b1 >> 6] >> (b1 & 63u)) & 1u) != 0;
}

static inline void tape_cache_seen_bloom_set_hash(uint64_t bloom[128], uint32_t nhash)
{
    const uint32_t m = nhash * UINT32_C(0x9e3779b1);
    const uint32_t b0 = nhash & 8191u;
    const uint32_t b1 = (nhash >> 13) & 8191u;
    const uint32_t b2 = (m >> 19) & 8191u;
    bloom[b0 >> 6] |= UINT64_C(1) << (b0 & 63u);
    bloom[b1 >> 6] |= UINT64_C(1) << (b1 & 63u);
    bloom[b2 >> 6] |= UINT64_C(1) << (b2 & 63u);
}

static inline bool tape_cache_seen_bloom_has_hash(const uint64_t bloom[128], uint32_t nhash)
{
    const uint32_t m = nhash * UINT32_C(0x9e3779b1);
    const uint32_t b0 = nhash & 8191u;
    const uint32_t b1 = (nhash >> 13) & 8191u;
    const uint32_t b2 = (m >> 19) & 8191u;
    return ((bloom[b0 >> 6] >> (b0 & 63u)) & 1u) != 0 &&
           ((bloom[b1 >> 6] >> (b1 & 63u)) & 1u) != 0 &&
           ((bloom[b2 >> 6] >> (b2 & 63u)) & 1u) != 0;
}

static inline void tape_cache_seen_bloom_set(uint64_t bloom[128], const uint8_t* s, uint32_t len)
{
    const __m256i first32 = tape_ident_first32(s, len);
    tape_cache_seen_bloom_set_hash(bloom, tape_ident_name_hash(first32, s, len));
}

static inline bool tape_cache_seen_bloom_has(const uint64_t bloom[128], const uint8_t* s, uint32_t len)
{
    const __m256i first32 = tape_ident_first32(s, len);
    return tape_cache_seen_bloom_has_hash(bloom, tape_ident_name_hash(first32, s, len));
}

static uint32_t tape_cache_name_add(CTapeLaneCache* cache, const uint8_t* s, uint32_t len)
{
    uint32_t off = UINT32_MAX;
    if ((uint64_t)cache->names_used + len + 17u <= BUSTER_TAPE_CACHE_NAME_BYTES)
    {
        off = cache->names_used;
        if (len != 0)
        {
            memcpy(cache->names + off, s, len);
        }
        cache->names[off + len] = 0;
        cache->names_used = off + len + 1u;
    }
    return off;
}

static uint32_t tape_cache_name_intern_sym_hashed(CTapeLaneCache* cache, const uint8_t* s, uint32_t len, uint32_t nhash, __m128i key, uint16_t* out_sym)
{
    uint32_t off = UINT32_MAX;
    uint16_t sym = 0u;
    if (len != 0 && len <= UINT16_MAX)
    {
        uint32_t slot = nhash & (BUSTER_TAPE_CACHE_NAME_SLOTS - 1u);
        const uint32_t cmp_mask = len < 16u ? _bzhi_u32(UINT32_MAX, len) : UINT32_C(0xffff);
        while (cache->name_slots[slot].off != 0)
        {
            const TapeCacheNameSlot cur = cache->name_slots[slot];
            if (cur.len == len &&
                ((uint32_t)_mm_cmpneq_epi8_mask(key, _mm_loadu_si128((const __m128i*)(cache->names + cur.off))) & cmp_mask) == 0 &&
                (len <= 16u || memcmp(cache->names + cur.off + 16u, s + 16u, len - 16u) == 0))
            {
                off = cur.off;
                sym = cur.sym;
                break;
            }
            slot = (slot + 1u) & (BUSTER_TAPE_CACHE_NAME_SLOTS - 1u);
        }
        if (off == UINT32_MAX)
        {
            off = tape_cache_name_add(cache, s, len);
            if (off != UINT32_MAX && cache->name_intern_count * 2u < BUSTER_TAPE_CACHE_NAME_SLOTS)
            {
                cache->name_intern_count += 1u;
                sym = cache->name_intern_count < BUSTER_TAPE_CACHE_SYM_MAX ? (uint16_t)cache->name_intern_count : 0u;
                cache->name_slots[slot] = (TapeCacheNameSlot){ .off = off, .len = (uint16_t)len, .sym = sym };
            }
        }
    }
    else
    {
        off = tape_cache_name_add(cache, s, len);
    }
    if (out_sym != NULL)
    {
        *out_sym = sym;
    }
    return off;
}

static uint32_t tape_cache_name_intern_sym(CTapeLaneCache* cache, const uint8_t* s, uint32_t len, uint16_t* out_sym)
{
    const __m256i first32 = tape_ident_first32(s, len);
    const uint32_t nhash = tape_ident_name_hash(first32, s, len);
    return tape_cache_name_intern_sym_hashed(cache, s, len, nhash, _mm256_castsi256_si128(first32), out_sym);
}

static uint32_t tape_cache_name_intern(CTapeLaneCache* cache, const uint8_t* s, uint32_t len)
{
    return tape_cache_name_intern_sym(cache, s, len, NULL);
}

// Append immutable NUL+64B-padded bytes into front_span + [TEXT_START .. TEXT_END). Returns 0 on overflow.
static uint32_t tape_cache_text_pool_add(CTapeLaneCache* cache, const uint8_t* bytes, uint32_t len)
{
    uint32_t offset = 0;
    const uint64_t start = ((uint64_t)cache->text_pool_used + 63u) & ~UINT64_C(63);
    const uint64_t pad = 64u;
    if (start + pad + len + pad <= BUSTER_TAPE_CACHE_TEXT_END)
    {
        uint8_t* const dst = cache->spans.front_span + start + pad;
        memset(cache->spans.front_span + start, 0, pad);
        if (len != 0)
        {
            memcpy(dst, bytes, len);
        }
        memset(dst + len, 0, pad);
        cache->text_pool_used = (uint32_t)(start + pad + len + pad);
        offset = (uint32_t)(start + pad);
    }
    return offset;
}

static uint64_t* tape_cache_listing_alloc(CTapeLaneCache* cache, uint32_t count)
{
    uint64_t* ptr = NULL;
    if (cache->listing_used + count <= cache->listing_cap)
    {
        ptr = cache->listing_pool + cache->listing_used;
        cache->listing_used += count;
    }
    return ptr;
}

static void tape_cache_dirs_reset(CTapeLaneCache* cache)
{
    for (uint32_t i = 0; i < cache->dir_count; i += 1u)
    {
        if (cache->dir_fds[i] >= 0)
        {
            (void)close(cache->dir_fds[i]);
            cache->dir_fds[i] = -2;
        }
        cache->dir_listed[i] = 0;
        cache->dir_misses[i] = 0;
        cache->dir_names[i] = NULL;
        cache->dir_name_masks[i] = 0;
    }
    cache->dir_count = 0;
    cache->dirs_valid = false;
    cache->inc_count = 0;
    memset(cache->inc_map, 0, sizeof(cache->inc_map));
    cache->listing_used = 0;
}

static void tape_cache_snaps_reset(CTapeLaneCache* cache)
{
    cache->snap_count = 0;
    memset(cache->snap_table, 0, sizeof(cache->snap_table));
    memset(cache->seen_edges, 0, sizeof(cache->seen_edges));
    cache->header_count = 0;
    cache->decl_count = 0;
    cache->cond_header_count = 0;
    memset(cache->file_cond_idx, 0, sizeof(cache->file_cond_idx));
    memset(cache->header_slice_head, 0, sizeof(cache->header_slice_head));
    memset(cache->header_taints, 0, sizeof(cache->header_taints));
    memset(cache->header_whole_taints, 0, sizeof(cache->header_whole_taints));
    memset(cache->header_hits_cf, 0, sizeof(cache->header_hits_cf));
    memset(cache->header_misses_cf, 0, sizeof(cache->header_misses_cf));
    memset(cache->file_guard_id, 0, sizeof(cache->file_guard_id));
    memset(cache->header_route, 0, sizeof(cache->header_route));
    memset(cache->header_route_way_sys, 0, sizeof(cache->header_route_way_sys));
    memset(cache->header_route_reason, 0, sizeof(cache->header_route_reason));
    memset(cache->header_next, 0, sizeof(cache->header_next));
    cache->blob_used = 0;
    cache->cc_builtin_ids_len = 0u;
    cache->perm_active_snap = UINT32_MAX;
    cache->perm_snap_mutated = true;
    cache->front_active_snap = UINT32_MAX;
    cache->front_snap_dirty_macro_count = 0u;
    cache->front_snap_slot_undo_count = 0u;
    cache->front_snap_macros_overflow = false;
    cache->front_snap_infos_mutated = true;
    cache->front_snap_info_paths_dirty = true;
    cache->front_snap_bloom_dirty = true;
    cache->front_snap_arrays_detached = true;
    cache->cc_active_snap = UINT32_MAX;
    cache->cc_snap_type_count = 0u;
    cache->cc_snap_enum_type_count = 0u;
    cache->cc_snap_types_dirty = true;
    cache->cc_snap_enum_types_dirty = true;
    cache->cc_snap_members_dirty = true;
    cache->cc_snap_binds_dirty = true;
    cache->cc_snap_tags_dirty = true;
    cache->cc_snap_globals_dirty = true;
    cache->cc_snap_bind_undo_count = 0u;
    cache->cc_snap_tag_undo_count = 0u;
    cache->cc_snap_global_undo_count = 0u;
}

static bool tape_cache_edge_seen(CTapeLaneCache* cache, uint32_t parent, uint8_t kind, uint8_t angled, const uint8_t* name, uint32_t nlen, const uint8_t* val, uint32_t vlen)
{
    uint64_t h = tape_cache_hash_bytes(name, nlen, UINT64_C(0x517cc1b727220a95) ^ ((uint64_t)parent << 16) ^ ((uint64_t)kind << 8) ^ angled);
    if (vlen != 0)
    {
        h = tape_cache_hash_bytes(val, vlen, h);
    }
    h |= 1u;
    const uint32_t base = (uint32_t)h & 4095u;
    bool seen = false;
    uint32_t empty = UINT32_MAX;
    for (uint32_t i = 0; i < 4u; i += 1u)
    {
        const uint32_t slot = (base + i) & 4095u;
        const uint64_t cur = cache->seen_edges[slot];
        if (cur == h)
        {
            seen = true;
            break;
        }
        if (cur == 0 && empty == UINT32_MAX)
        {
            empty = slot;
        }
    }
    if (!seen)
    {
        cache->seen_edges[empty != UINT32_MAX ? empty : base] = h;
    }
    return seen;
}

static bool tape_cache_dirs_sync(CTapeLaneCache* cache, const CTapeRequest* request)
{
    const uint32_t n = request->directory_count;
    bool ok = n <= BUSTER_TAPE_CACHE_DIRS_MAX;
    if (ok)
    {
        uint64_t h = (uint64_t)n * UINT64_C(0x9e3779b97f4a7c15) ^ ((uint64_t)request->angled_first << 32);
        for (uint32_t i = 0; i < n; i += 1u)
        {
            const uint32_t len = (uint32_t)strlen(request->directories[i]);
            h = tape_cache_hash_bytes(request->directories[i], len, h);
            h ^= (uint64_t)(request->directory_system != NULL && request->directory_system[i] != 0) << (i & 63u);
        }
        bool match = cache->dirs_valid && cache->dir_key_hash == h && cache->dir_count == n && cache->dir_angled_first == request->angled_first;
        for (uint32_t i = 0; match && i < n; i += 1u)
        {
            const uint32_t len = (uint32_t)strlen(request->directories[i]);
            const uint8_t sys = (uint8_t)(request->directory_system != NULL && request->directory_system[i] != 0);
            match = cache->dir_path_len[i] == len && cache->dir_system[i] == sys &&
                    memcmp(cache->names + cache->dir_path_off[i], request->directories[i], len) == 0;
        }
        if (!match)
        {
            tape_cache_dirs_reset(cache);
            for (uint32_t i = 0; ok && i < n; i += 1u)
            {
                const uint32_t len = (uint32_t)strlen(request->directories[i]);
                const uint32_t off = tape_cache_name_add(cache, (const uint8_t*)request->directories[i], len);
                ok = off != UINT32_MAX;
                if (ok)
                {
                    cache->dir_path_off[i] = off;
                    cache->dir_path_len[i] = len;
                    cache->dir_fds[i] = -2;
                    cache->dir_system[i] = (uint8_t)(request->directory_system != NULL && request->directory_system[i] != 0);
                    cache->dir_listed[i] = 0;
                    cache->dir_misses[i] = 0;
                    cache->dir_names[i] = NULL;
                    cache->dir_name_masks[i] = 0;
                }
            }
            if (ok)
            {
                cache->dir_key_hash = h;
                cache->dir_count = n;
                cache->dir_angled_first = request->angled_first;
                cache->dirs_valid = true;
            }
        }
    }
    return ok;
}

static uint32_t tape_cache_request_flags(const CTapeRequest* request)
{
    return ((uint32_t)request->pic << 0) |
           ((uint32_t)request->popcnt << 1) |
           ((uint32_t)request->unwind_tables << 2) |
           ((uint32_t)request->unsigned_char << 3) |
           ((uint32_t)request->c23 << 4) |
           ((uint32_t)request->strict_iso << 5) |
           ((uint32_t)request->no_gnu_keywords << 6) |
           ((uint32_t)request->trigraphs << 7) |
           ((uint32_t)request->raw_strings << 8) |
           ((uint32_t)request->quiet << 10) |
           ((uint32_t)request->freestanding << 11) |
           ((uint32_t)request->linked << 12) |
           ((uint32_t)(request->dependencies != NULL) << 13) |
           ((uint32_t)request->c89 << 14) |
           ((uint32_t)request->before_c11 << 15) |
           ((uint32_t)request->exceptions << 16) |
           ((uint32_t)request->library << 17);
}

static void tape_cache_options_sync(CTapeLaneCache* cache, const CTapeRequest* request)
{
    const uint32_t flags = tape_cache_request_flags(request);
    uint64_t ph = 1u;
    uint32_t plen = 0;
    if (request->predefines_path != NULL)
    {
        plen = (uint32_t)strlen(request->predefines_path);
        ph = tape_cache_hash_bytes(request->predefines_path, plen, UINT64_C(0x1111111111111111));
    }
    else if (request->predefines_text != NULL && request->predefines_length != 0)
    {
        plen = request->predefines_length;
        ph = tape_cache_hash_bytes(request->predefines_text, plen, UINT64_C(0x2222222222222222));
    }
    uint64_t h = tape_cache_hash_bytes(&flags, sizeof(flags), ph ^ ((uint64_t)request->flt_eval_method << 32) ^ cache->dir_key_hash);
    // (The default warnings it can't print change which units leave, #4733.)
    h = tape_cache_hash_bytes(&request->quiet_families, sizeof(request->quiet_families), h);
    for (uint32_t i = 0; i < request->macro_count; i += 1u)
    {
        const char* const m = request->macros[i];
        if (m != NULL)
        {
            h = tape_cache_hash_bytes(m, strlen(m), h);
        }
    }
    const bool same = cache->opt_valid &&
                      cache->opt_hash == h &&
                      cache->opt_dir_count == request->directory_count &&
                      cache->opt_angled_first == request->angled_first &&
                      cache->opt_macro_count == request->macro_count &&
                      cache->opt_flt_eval == request->flt_eval_method &&
                      cache->opt_predef_len == plen &&
                      cache->opt_predef_hash == ph &&
                      cache->opt_flags == flags;
    if (!same)
    {
        if (cache->opt_valid && cache->asm_cache != NULL)
        {
            cache->asm_cache->count = 0u;
            cache->asm_cache->used = 0u;
        }
        tape_cache_snaps_reset(cache);
        cache->perm_need_reset = true;
        cache->cc_dirty_overflow = true;
        cache->predef.valid = false;
        cache->predef.src_pool_offset = 0;
        cache->predef.src_pool_len = 0;
        cache->cmdline_text_off = 0;
        cache->cmdline_text_len = 0;
        cache->opt_hash = h;
        cache->opt_dir_count = request->directory_count;
        cache->opt_angled_first = request->angled_first;
        cache->opt_macro_count = request->macro_count;
        cache->opt_flt_eval = request->flt_eval_method;
        cache->opt_predef_len = plen;
        cache->opt_predef_hash = ph;
        cache->opt_flags = flags;
        cache->opt_valid = true;
    }
}

static uint32_t tape_cache_file_find_by_path(const CTapeLaneCache* cache, const uint8_t* path, uint32_t len)
{
    uint32_t found = UINT32_MAX;
    const uint64_t h = tape_cache_hash_bytes(path, len, UINT64_C(0x3141592653589793));
    uint32_t slot = (uint32_t)h & (BUSTER_TAPE_CACHE_FILE_SLOTS - 1u);
    while (cache->file_by_path[slot] != 0)
    {
        const uint32_t idx = cache->file_by_path[slot] - 1u;
        const TapeCacheFile* const cf = cache->files + idx;
        if (cf->path_len == len && memcmp(cache->names + cf->path_off, path, len) == 0)
        {
            found = idx;
            break;
        }
        slot = (slot + 1u) & (BUSTER_TAPE_CACHE_FILE_SLOTS - 1u);
    }
    return found;
}

static uint32_t tape_cache_file_add(CTapeLaneCache* cache, const uint8_t* path, uint32_t len, uint32_t directory, uint32_t name_offset, bool system)
{
    uint32_t idx = tape_cache_file_find_by_path(cache, path, len);
    if (idx == UINT32_MAX && cache->file_count < BUSTER_TAPE_CACHE_FILES_MAX)
    {
        const uint32_t poff = tape_cache_name_add(cache, path, len);
        if (poff != UINT32_MAX)
        {
            idx = cache->file_count;
            cache->file_count = idx + 1u;
            cache->files[idx] = (TapeCacheFile){
                .path_off = poff,
                .path_len = len,
                .text_offset = 0,
                .text_length = 0,
                .directory = directory,
                .name_offset = name_offset,
                .device = 0,
                .inode = 0,
                .system = (uint8_t)system,
                .loaded = 0,
            };
            const uint64_t h = tape_cache_hash_bytes(path, len, UINT64_C(0x3141592653589793));
            uint32_t slot = (uint32_t)h & (BUSTER_TAPE_CACHE_FILE_SLOTS - 1u);
            while (cache->file_by_path[slot] != 0)
            {
                slot = (slot + 1u) & (BUSTER_TAPE_CACHE_FILE_SLOTS - 1u);
            }
            cache->file_by_path[slot] = idx + 1u;
        }
    }
    return idx;
}

static inline uint64_t tape_cache_inc_key_hash(const uint8_t* dir, uint32_t dir_len, const uint8_t* name, uint32_t name_len, uint32_t flags)
{
    uint64_t h = tape_cache_hash_bytes(name, name_len, (uint64_t)flags * UINT64_C(0x9e3779b97f4a7c15) ^ UINT64_C(0x5555555555555555));
    if (dir_len != 0)
    {
        h = tape_cache_hash_bytes(dir, dir_len, h);
    }
    return h | 1u;
}

static const TapeCacheIncEntry* tape_cache_inc_find(const CTapeLaneCache* cache, const uint8_t* dir, uint32_t dir_len, const uint8_t* name, uint32_t name_len, uint32_t flags)
{
    const TapeCacheIncEntry* hit = NULL;
    const uint64_t h = tape_cache_inc_key_hash(dir, dir_len, name, name_len, flags);
    uint32_t slot = (uint32_t)h & (BUSTER_TAPE_CACHE_INC_SLOTS - 1u);
    while (cache->inc_map[slot].hash != 0)
    {
        const TapeCacheIncEntry* const e = cache->inc_map + slot;
        if (e->hash == h && e->flags == flags && e->name_len == name_len && e->dir_len == dir_len &&
            memcmp(cache->names + e->name_off, name, name_len) == 0 &&
            (dir_len == 0 || memcmp(cache->names + e->dir_off, dir, dir_len) == 0))
        {
            hit = e;
            break;
        }
        slot = (slot + 1u) & (BUSTER_TAPE_CACHE_INC_SLOTS - 1u);
    }
    return hit;
}

static void tape_cache_inc_insert(CTapeLaneCache* cache, const uint8_t* dir, uint32_t dir_len, const uint8_t* name, uint32_t name_len, uint32_t flags, uint32_t file_plus1, uint32_t way)
{
    if (cache->inc_count * 2u < BUSTER_TAPE_CACHE_INC_SLOTS)
    {
        const uint64_t h = tape_cache_inc_key_hash(dir, dir_len, name, name_len, flags);
        uint32_t slot = (uint32_t)h & (BUSTER_TAPE_CACHE_INC_SLOTS - 1u);
        bool exists = false;
        while (cache->inc_map[slot].hash != 0)
        {
            const TapeCacheIncEntry* const e = cache->inc_map + slot;
            if (e->hash == h && e->flags == flags && e->name_len == name_len && e->dir_len == dir_len &&
                memcmp(cache->names + e->name_off, name, name_len) == 0 &&
                (dir_len == 0 || memcmp(cache->names + e->dir_off, dir, dir_len) == 0))
            {
                exists = true;
                break;
            }
            slot = (slot + 1u) & (BUSTER_TAPE_CACHE_INC_SLOTS - 1u);
        }
        if (!exists)
        {
            const uint32_t noff = tape_cache_name_intern(cache, name, name_len);
            const uint32_t doff = dir_len != 0 ? tape_cache_name_intern(cache, dir, dir_len) : 0u;
            if (noff != UINT32_MAX && (dir_len == 0 || doff != UINT32_MAX))
            {
                cache->inc_map[slot] = (TapeCacheIncEntry){
                    .hash = h,
                    .dir_off = doff,
                    .dir_len = dir_len,
                    .name_off = noff,
                    .name_len = name_len,
                    .flags = flags,
                    .file_plus1 = file_plus1,
                    .way = way,
                };
                cache->inc_count += 1u;
            }
        }
    }
}

static inline uint64_t tape_cache_snap_edge_hash(uint32_t parent, uint8_t kind, uint64_t step_hash)
{
    uint64_t h = step_hash ^ ((uint64_t)parent * UINT64_C(0x9e3779b97f4a7c15)) ^ ((uint64_t)kind << 56);
    h ^= h >> 33;
    h *= UINT64_C(0xff51afd7ed558ccd);
    h ^= h >> 33;
    return h | 1u;
}

static uint32_t tape_cache_snap_find_include(const CTapeLaneCache* cache, uint32_t parent, uint64_t dev, uint64_t ino, uint8_t angled, uint8_t way_system)
{
    uint32_t found = UINT32_MAX;
    const uint64_t sh = (dev * UINT64_C(0x9e3779b97f4a7c15)) ^ (ino * UINT64_C(0xbf58476d1ce4e5b9)) ^ ((uint64_t)angled << 1) ^ (uint64_t)way_system;
    const uint64_t eh = tape_cache_snap_edge_hash(parent, BUSTER_TAPE_SNAP_STEP_INCLUDE, sh);
    uint32_t slot = (uint32_t)eh & (BUSTER_TAPE_CACHE_SNAP_SLOTS - 1u);
    while (cache->snap_table[slot] != 0)
    {
        const uint32_t idx = cache->snap_table[slot] - 1u;
        const TapePreambleSnap* const s = cache->snaps + idx;
        if (s->valid && s->parent == parent && s->step_kind == BUSTER_TAPE_SNAP_STEP_INCLUDE &&
            (BUSTER_TAPE_REPORT || s->report_only == 0) &&
            s->step_dev == dev && s->step_ino == ino && s->angled == angled && s->way_system == way_system)
        {
            found = idx;
            break;
        }
        slot = (slot + 1u) & (BUSTER_TAPE_CACHE_SNAP_SLOTS - 1u);
    }
    return found;
}

static uint32_t tape_cache_snap_find_define(const CTapeLaneCache* cache, uint32_t parent, const uint8_t* name, uint32_t nlen, const uint8_t* val, uint32_t vlen)
{
    uint32_t found = UINT32_MAX;
    uint64_t sh = tape_cache_hash_bytes(name, nlen, UINT64_C(0x2718281828459045));
    if (vlen != 0)
    {
        sh = tape_cache_hash_bytes(val, vlen, sh);
    }
    const uint64_t eh = tape_cache_snap_edge_hash(parent, BUSTER_TAPE_SNAP_STEP_DEFINE, sh);
    uint32_t slot = (uint32_t)eh & (BUSTER_TAPE_CACHE_SNAP_SLOTS - 1u);
    while (cache->snap_table[slot] != 0)
    {
        const uint32_t idx = cache->snap_table[slot] - 1u;
        const TapePreambleSnap* const s = cache->snaps + idx;
        if (s->valid && s->parent == parent && s->step_kind == BUSTER_TAPE_SNAP_STEP_DEFINE &&
            (BUSTER_TAPE_REPORT || s->report_only == 0) &&
            s->step_name_len == nlen && s->step_val_len == vlen &&
            memcmp(cache->names + s->step_str_off, name, nlen) == 0 &&
            (vlen == 0 || memcmp(cache->names + s->step_str_off + nlen + 1u, val, vlen) == 0))
        {
            found = idx;
            break;
        }
        slot = (slot + 1u) & (BUSTER_TAPE_CACHE_SNAP_SLOTS - 1u);
    }
    return found;
}

static void tape_cache_snap_index(CTapeLaneCache* cache, uint32_t snap_idx)
{
    const TapePreambleSnap* const s = cache->snaps + snap_idx;
    if (s->step_kind != BUSTER_TAPE_SNAP_STEP_ROOT)
    {
        const uint64_t eh = tape_cache_snap_edge_hash(s->parent, s->step_kind, s->step_hash);
        uint32_t slot = (uint32_t)eh & (BUSTER_TAPE_CACHE_SNAP_SLOTS - 1u);
        while (cache->snap_table[slot] != 0)
        {
            slot = (slot + 1u) & (BUSTER_TAPE_CACHE_SNAP_SLOTS - 1u);
        }
        cache->snap_table[slot] = snap_idx + 1u;
    }
}

// Check whether `name[0..len)` appeared anywhere in `snap` (512-bit sound bloom filter; O(1), #4638).
static bool tape_cache_snap_has_ident(const CTapeLaneCache* cache, const TapePreambleSnap* snap, const uint8_t* name, uint32_t len)
{
    (void)cache;
    return len != 0u && len <= BUSTER_TAPE_IDENT_LENGTH_MAX && tape_cache_seen_bloom_has(snap->seen_ident_bloom, name, len);
}

static inline bool tape_cache_is_id_start(uint8_t c)
{
    return (uint32_t)((c | 0x20u) - 'a') < 26u || c == '_';
}

static inline bool tape_cache_is_id_cont(uint8_t c)
{
    return tape_cache_is_id_start(c) || (uint32_t)(c - '0') < 10u;
}

// Pure-byte scanner of leading `#include "..."/<...>` and simple object-like `#define NAME [VAL]` directives.
static void tape_cache_scan_preamble(const uint8_t* text, uint32_t size, TapePreamblePlan* plan)
{
    plan->step_count = 0;
    const uint8_t* p = text;
    const uint8_t* const end = text + size;
    bool scanning = true;
    while (scanning && p < end && plan->step_count < BUSTER_TAPE_CACHE_PREAMBLE_MAX)
    {
        // Skip whitespace and comments between top-level preamble directives.
        bool skipping = true;
        while (skipping && p < end)
        {
            if (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')
            {
                p += 1;
            }
            else if (*p == '/' && p + 1 < end && p[1] == '/')
            {
                p += 2;
                while (p < end && *p != '\n')
                {
                    if (*p == '\\')
                    {
                        scanning = false;
                        skipping = false;
                        break;
                    }
                    p += 1;
                }
            }
            else if (*p == '/' && p + 1 < end && p[1] == '*')
            {
                p += 2;
                bool closed = false;
                while (p + 1 < end)
                {
                    if (*p == '*' && p[1] == '/')
                    {
                        p += 2;
                        closed = true;
                        break;
                    }
                    p += 1;
                }
                if (!closed)
                {
                    scanning = false;
                    skipping = false;
                }
            }
            else
            {
                skipping = false;
            }
        }
        if (!scanning || p >= end || *p != '#')
        {
            scanning = false;
        }
        else if (p > text && p[-1] != '\n' && p[-1] != ' ' && p[-1] != '\t' && p[-1] != '/')
        {
            // Directive not at logical start of line.
            scanning = false;
        }
        else
        {
            // Verify only blanks between previous newline (or start) and `#`.
            const uint8_t* lb = p;
            bool line_ok = true;
            while (lb > text && lb[-1] != '\n')
            {
                lb -= 1;
                if (*lb != ' ' && *lb != '\t')
                {
                    line_ok = false;
                    break;
                }
            }
            if (!line_ok)
            {
                scanning = false;
            }
            else
            {
                const uint8_t* q = p + 1;
                while (q < end && (*q == ' ' || *q == '\t'))
                {
                    q += 1;
                }
                // Find end of this line; reject any backslash line splice or NUL.
                const uint8_t* nl = q;
                bool clean_line = true;
                while (nl < end && *nl != '\n')
                {
                    if (*nl == '\\' || *nl == 0 || *nl == '\r')
                    {
                        clean_line = false;
                        break;
                    }
                    nl += 1;
                }
                if (!clean_line || nl >= end)
                {
                    scanning = false;
                }
                else if (q + 7 < nl && memcmp(q, "include", 7) == 0 && (*((q) + 7) == ' ' || *((q) + 7) == '\t' || *((q) + 7) == '"' || *((q) + 7) == '<'))
                {
                    q += 7;
                    while (q < nl && (*q == ' ' || *q == '\t'))
                    {
                        q += 1;
                    }
                    if (q < nl && (*q == '"' || *q == '<'))
                    {
                        const uint8_t close = *q == '"' ? '"' : '>';
                        const uint8_t* const ns = q + 1;
                        const uint8_t* ne = ns;
                        while (ne < nl && *ne != close)
                        {
                            ne += 1;
                        }
                        if (ne < nl && ne > ns && (uint32_t)(ne - ns) < 256u)
                        {
                            // Allow only trailing blanks or `//` or single-line `/* ... */` before `\n`.
                            const uint8_t* tr = ne + 1;
                            bool trail_ok = true;
                            while (tr < nl)
                            {
                                if (*tr == ' ' || *tr == '\t')
                                {
                                    tr += 1;
                                }
                                else if (*tr == '/' && tr + 1 < nl && tr[1] == '/')
                                {
                                    tr = nl;
                                }
                                else if (*tr == '/' && tr + 1 < nl && tr[1] == '*')
                                {
                                    tr += 2;
                                    bool c = false;
                                    while (tr + 1 < nl)
                                    {
                                        if (*tr == '*' && tr[1] == '/')
                                        {
                                            tr += 2;
                                            c = true;
                                            break;
                                        }
                                        tr += 1;
                                    }
                                    if (!c)
                                    {
                                        trail_ok = false;
                                        break;
                                    }
                                }
                                else
                                {
                                    trail_ok = false;
                                    break;
                                }
                            }
                            if (trail_ok)
                            {
                                plan->steps[plan->step_count] = (TapePreambleStep){
                                    .kind = BUSTER_TAPE_SNAP_STEP_INCLUDE,
                                    .angled = (uint8_t)(*q == '<'),
                                    .name_off = (uint32_t)(ns - text),
                                    .name_len = (uint32_t)(ne - ns),
                                    .val_off = 0,
                                    .val_len = 0,
                                    .after_offset = (uint32_t)(nl + 1 - text),
                                    .resolved_file = UINT32_MAX,
                                    .resolved_way = UINT32_MAX,
                                };
                                plan->step_count += 1u;
                                p = nl + 1;
                            }
                            else
                            {
                                scanning = false;
                            }
                        }
                        else
                        {
                            scanning = false;
                        }
                    }
                    else
                    {
                        scanning = false;
                    }
                }
                else if (q + 6 < nl && memcmp(q, "define", 6) == 0 && (q[6] == ' ' || q[6] == '\t'))
                {
                    q += 6;
                    while (q < nl && (*q == ' ' || *q == '\t'))
                    {
                        q += 1;
                    }
                    const uint8_t* const ns = q;
                    if (q < nl && tape_cache_is_id_start(*q))
                    {
                        q += 1;
                        while (q < nl && tape_cache_is_id_cont(*q))
                        {
                            q += 1;
                        }
                        const uint32_t nlen = (uint32_t)(q - ns);
                        // Only simple object-like defines (never function-like `(` immediately after name).
                        if (nlen <= 64u && (q == nl || *q == ' ' || *q == '\t'))
                        {
                            while (q < nl && (*q == ' ' || *q == '\t'))
                            {
                                q += 1;
                            }
                            const uint8_t* vs = q;
                            const uint8_t* ve = nl;
                            while (ve > vs && (ve[-1] == ' ' || ve[-1] == '\t'))
                            {
                                ve -= 1;
                            }
                            // Reject comments or quotes inside value to keep value normalization exact & trivial.
                            bool val_ok = (uint32_t)(ve - vs) <= 48u;
                            for (const uint8_t* vp = vs; val_ok && vp < ve; vp += 1)
                            {
                                if (*vp == '/' || *vp == '"' || *vp == '\'' || *vp == '#')
                                {
                                    val_ok = false;
                                }
                            }
                            if (val_ok)
                            {
                                plan->steps[plan->step_count] = (TapePreambleStep){
                                    .kind = BUSTER_TAPE_SNAP_STEP_DEFINE,
                                    .angled = 0,
                                    .name_off = (uint32_t)(ns - text),
                                    .name_len = nlen,
                                    .val_off = (uint32_t)(vs - text),
                                    .val_len = (uint32_t)(ve - vs),
                                    .after_offset = (uint32_t)(nl + 1 - text),
                                    .resolved_file = UINT32_MAX,
                                    .resolved_way = UINT32_MAX,
                                };
                                plan->step_count += 1u;
                                p = nl + 1;
                            }
                            else
                            {
                                scanning = false;
                            }
                        }
                        else
                        {
                            scanning = false;
                        }
                    }
                    else
                    {
                        scanning = false;
                    }
                }
                else
                {
                    scanning = false;
                }
            }
        }
    }
}

#endif // BUSTER_TAPE_CACHE
#endif // BUSTER_C_TAPE_CACHE_C
