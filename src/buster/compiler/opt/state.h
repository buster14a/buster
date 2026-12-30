// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Wavefront optimizing path seam (#5520, #5522 Opt-1):
//   - Zero -O0 overhead: compiled ONLY when BUSTER_WF_OPT == 1 (buster-opt / wf_opt_test).
//   - WfOptUnitStore: #5304-generalized persistent packed function body & binding capture across tile reuse.
//   - WfOptType / WfOptFnSig / WfOptDeclAttr / WfOptStructMeta / WfOptFieldMeta: opt-only C17 semantic side tables.
//   - WfOptCfg & Fallback Compatibility Contract: CLI flags, Clang 23.1.4 predefines, strict/incompatible refusal.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <buster/compiler/opt/x86_64/isa.h>
#include <buster/compiler/parameters.h>

enum WfOptLevel
{
    WF_OPT_O0 = 0,
    WF_OPT_O1 = 1,
    WF_OPT_O2 = 2,
    WF_OPT_O3 = 3,
    WF_OPT_OS = 4,
    WF_OPT_OZ = 5,
    WF_OPT_OG = 6,
};

enum WfOptArch
{
    WF_OPT_ARCH_X86_64 = 0,
    WF_OPT_ARCH_V2 = 1,
    WF_OPT_ARCH_V3 = 2,
    WF_OPT_ARCH_V4 = 3,
    WF_OPT_ARCH_ZNVER5 = 4,
    WF_OPT_ARCH_NATIVE = 5,
};

enum WfOptFpContract
{
    WF_OPT_FP_CONTRACT_ON = 0,
    WF_OPT_FP_CONTRACT_OFF = 1,
    WF_OPT_FP_CONTRACT_FAST = 2,
};

typedef struct WfOptCfg WfOptCfg;
struct WfOptCfg
{
    uint8_t opt_level;
    uint8_t arch;
    uint8_t fp_contract;
    bool opt_active;
    bool fast_math;
    bool no_math_errno;
    bool strict_aliasing;
    bool strict_aliasing_explicit;
    bool wrapv;
    bool no_inline;     // -fno-inline: only always_inline functions go into their callers
    bool inline_hinted; // -fno-inline-functions: and those that are declared inline
    bool pic;
    bool pie;
    bool debug_info;
    bool opt_strict;
    bool opt_report; // name each function that takes -O0's code, and why
    bool opt_list;   // name every captured function, with the index that --bisect-fn takes and whose code it has
    bool opt_verify;
    bool periodic_loops; // -fperiodic-loops: skip proven periods of counted integer loops
    bool bisect_active;
    bool capture_stats;
    bool force_capture;
    bool capture_only;
    bool eager_decls; // --opt-eager-decls: disable lazy file-scope declaration deferral (parity testing)
    uint32_t bisect_lo;
    uint32_t bisect_hi;
    uint64_t isa_on;
    uint64_t isa_off;
    uint64_t isa_mask;
    const char* record_path; // --opt-verify=FILE's, which the driver writes, or NULL
};

// ---------------------------------------------------------------------------
// Opt-1.3: Canonical C17 Type, Qualifier, Fn-Signature & Attribute Side Tables
// ---------------------------------------------------------------------------
#define BUSTER_WF_OPT_Q_CONST UINT8_C(0x01)
#define BUSTER_WF_OPT_Q_VOLATILE UINT8_C(0x02)
#define BUSTER_WF_OPT_Q_RESTRICT UINT8_C(0x04)
#define BUSTER_WF_OPT_Q_ATOMIC UINT8_C(0x08)

#define BUSTER_WF_OPT_TF_MAY_ALIAS UINT8_C(0x01)
#define BUSTER_WF_OPT_TF_PACKED UINT8_C(0x02)
#define BUSTER_WF_OPT_TF_STATIC_EXTENT UINT8_C(0x04)
#define BUSTER_WF_OPT_TF_DECAYED_PARAM UINT8_C(0x08)
#define BUSTER_WF_OPT_TF_ENUM_UNSIGNED UINT8_C(0x10)
#define BUSTER_WF_OPT_TF_VARIADIC UINT8_C(0x20)
#define BUSTER_WF_OPT_TF_RETURNS_VOID UINT8_C(0x40) // Local fnptr declarator return marker (#5568).

enum WfOptTypeKind
{
    WF_OPT_TY_INVALID = 0,
    WF_OPT_TY_VOID = 1,
    WF_OPT_TY_BOOL = 2,
    WF_OPT_TY_CHAR = 3,
    WF_OPT_TY_SCHAR = 4,
    WF_OPT_TY_UCHAR = 5,
    WF_OPT_TY_SHORT = 6,
    WF_OPT_TY_USHORT = 7,
    WF_OPT_TY_INT = 8,
    WF_OPT_TY_UINT = 9,
    WF_OPT_TY_LONG = 10,
    WF_OPT_TY_ULONG = 11,
    WF_OPT_TY_LLONG = 12,
    WF_OPT_TY_ULLONG = 13,
    WF_OPT_TY_INT128 = 14,
    WF_OPT_TY_UINT128 = 15,
    WF_OPT_TY_FLOAT = 16,
    WF_OPT_TY_DOUBLE = 17,
    WF_OPT_TY_LDOUBLE = 18,
    WF_OPT_TY_COMPLEX_FLOAT = 19,
    WF_OPT_TY_COMPLEX_DOUBLE = 20,
    WF_OPT_TY_COMPLEX_LDOUBLE = 21,
    WF_OPT_TY_ENUM = 22,
    WF_OPT_TY_STRUCT = 23,
    WF_OPT_TY_UNION = 24,
    WF_OPT_TY_POINTER = 25,
    WF_OPT_TY_ARRAY = 26,
    WF_OPT_TY_FUNC = 27,
    WF_OPT_TY_VECTOR = 28,
};

// Canonical C17 §6.5p7 TBAA alias-class IDs (0 = universal alias: char/schar/uchar/void/may_alias and vectors).
#define BUSTER_WF_TBAA_UNIVERSAL 0u
#define BUSTER_WF_TBAA_BOOL 1u
#define BUSTER_WF_TBAA_SHORT 2u
#define BUSTER_WF_TBAA_INT 3u
#define BUSTER_WF_TBAA_LONG 4u
#define BUSTER_WF_TBAA_LLONG 5u
#define BUSTER_WF_TBAA_INT128 6u
#define BUSTER_WF_TBAA_FLOAT 7u
#define BUSTER_WF_TBAA_DOUBLE 8u
#define BUSTER_WF_TBAA_LDOUBLE 9u
#define BUSTER_WF_TBAA_COMPLEX_FLOAT 10u
#define BUSTER_WF_TBAA_COMPLEX_DOUBLE 11u
#define BUSTER_WF_TBAA_COMPLEX_LDOUBLE 12u
#define BUSTER_WF_TBAA_POINTER 13u
#define BUSTER_WF_TBAA_RECORD_BASE 16u

typedef uint32_t WfOptTypeId;

typedef struct WfOptType WfOptType;
struct WfOptType
{
    uint8_t kind;
    uint8_t quals;
    uint8_t flags;
    uint8_t meta_flags; // bit 0: volatile/atomic/func anywhere in pointer/array chain; bit 1: B1 split-struct sentinel
    uint32_t target;
    uint32_t aux;
    uint32_t tbaa_class;
    uint32_t align;
    WfOptTypeId ptr_cache;
    WfOptTypeId const_cache;
    uint32_t pad1;
};

typedef struct WfOptFnSig WfOptFnSig;
struct WfOptFnSig
{
    WfOptTypeId ret_ty;
    uint32_t param_off;
    uint16_t nparams;
    uint8_t is_variadic;
    uint8_t is_kr;
    uint32_t pad0;
};

#define BUSTER_WF_OPT_ATTR_STATIC (UINT32_C(1) << 0)
#define BUSTER_WF_OPT_ATTR_EXTERN (UINT32_C(1) << 1)
#define BUSTER_WF_OPT_ATTR_INLINE (UINT32_C(1) << 2)
#define BUSTER_WF_OPT_ATTR_GNU_INLINE (UINT32_C(1) << 3)
#define BUSTER_WF_OPT_ATTR_ALWAYS_INLINE (UINT32_C(1) << 4)
#define BUSTER_WF_OPT_ATTR_NOINLINE (UINT32_C(1) << 5)
#define BUSTER_WF_OPT_ATTR_NORETURN (UINT32_C(1) << 6)
#define BUSTER_WF_OPT_ATTR_RETURNS_TWICE (UINT32_C(1) << 7)
#define BUSTER_WF_OPT_ATTR_PURE (UINT32_C(1) << 8)
#define BUSTER_WF_OPT_ATTR_CONST (UINT32_C(1) << 9)
#define BUSTER_WF_OPT_ATTR_COLD (UINT32_C(1) << 10)
#define BUSTER_WF_OPT_ATTR_HOT (UINT32_C(1) << 11)
#define BUSTER_WF_OPT_ATTR_MAY_ALIAS (UINT32_C(1) << 12)
#define BUSTER_WF_OPT_ATTR_PACKED (UINT32_C(1) << 13)
#define BUSTER_WF_OPT_ATTR_USED (UINT32_C(1) << 14)
#define BUSTER_WF_OPT_ATTR_WEAK (UINT32_C(1) << 15)
#define BUSTER_WF_OPT_ATTR_CONSTRUCTOR (UINT32_C(1) << 16)
#define BUSTER_WF_OPT_ATTR_DESTRUCTOR (UINT32_C(1) << 17)
#define BUSTER_WF_OPT_ATTR_ALIGNED (UINT32_C(1) << 18)
#define BUSTER_WF_OPT_ATTR_SECTION (UINT32_C(1) << 19)
#define BUSTER_WF_OPT_ATTR_TARGET (UINT32_C(1) << 20)
#define BUSTER_WF_OPT_ATTR_TLS (UINT32_C(1) << 21)

typedef struct WfOptDeclAttr WfOptDeclAttr;
struct WfOptDeclAttr
{
    uint32_t flags;
    uint32_t align;
    uint32_t section_off;
    uint32_t target_off;
    uint16_t section_len;
    uint16_t target_len;
};

typedef struct WfOptFieldMeta WfOptFieldMeta;
struct WfOptFieldMeta
{
    WfOptTypeId opt_ty;
    uint32_t attr_flags;
    uint32_t align;
    uint32_t pad0;
};

typedef struct WfOptStructMeta WfOptStructMeta;
struct WfOptStructMeta
{
    uint32_t tag_id;
    uint32_t tbaa_class;
    WfOptTypeId opt_ty;
    uint32_t attr_flags;
    uint16_t align;
    uint8_t is_union;
    uint8_t is_packed;
    uint8_t fields_captured;
    uint8_t pad0[3];
};

typedef struct WfOptIdentMeta WfOptIdentMeta;
struct WfOptIdentMeta
{
    WfOptTypeId opt_ty;
    uint32_t attr_idx;
    uint32_t attr_flags;
    uint32_t latest_name_log; // 1 + the last entry of WfOptUnitStore.name_log for it, or 0
};

#define BUSTER_WF_OPT_DECL_IN_TILE UINT32_C(0x80000000)
#define BUSTER_WF_OPT_MAX_PENDING_DECLS 131072u

// Deferred file-scope declaration for the optimizer (#6546): parsed only if its name is used.
typedef struct WfOptPendingDecl WfOptPendingDecl;
struct WfOptPendingDecl
{
    uint32_t tok_off; // bit 31 (BUSTER_WF_OPT_DECL_IN_TILE): offset in main_tile->kind_buf0/base_data; else store.tok_kind/data
    uint32_t tok_len;
    uint32_t prev; // 1-based earlier pending decl for the same ident_id, or 0
    uint32_t ident_id;
};

// ---------------------------------------------------------------------------
// Opt-1.2: WfOptUnitStore Persistent Per-Unit Capture
// ---------------------------------------------------------------------------
// What a name meant before a declaration at file scope changed that after some function was stored. Each function is read at the end of the
// file, with the names of its definition (C17 6.2.1p7): wf_opt_names_for exchanges the entries behind it with the tables.
typedef struct WfOptNameLog WfOptNameLog;
struct WfOptNameLog
{
    uint32_t id : 24;
    uint32_t align : 8; // an object's wf_align_code
    WfOptTypeId opt_ty;
    uint64_t bind;
    uint32_t tag;
    uint16_t ex;
    uint16_t proto;
    uint32_t before; // 1 + the name's entry before this one, or 0
    uint32_t under;  // in the list of WfOptUnitStore.name_own, 1 + the next one or BUSTER_WF_OPT_NAMES_END. Else 0
};

#define BUSTER_WF_OPT_NAMES_END UINT32_MAX // for wf_opt_names_for: the end of the file

// How many of a function's tokens cost as much as one entry that is exchanged.
#ifndef BUSTER_WF_OPT_NAME_TOKENS
#define BUSTER_WF_OPT_NAME_TOKENS 8u
#endif

typedef struct WfOptLineSpan WfOptLineSpan;
struct WfOptLineSpan
{
    uint32_t rel_tok;
    uint32_t src_off;
};

#define BUSTER_WF_OPT_FN_VARIADIC UINT16_C(0x0001)
#define BUSTER_WF_OPT_FN_WEAK UINT16_C(0x0002)
#define BUSTER_WF_OPT_FN_STATIC UINT16_C(0x0004)
#define BUSTER_WF_OPT_FN_INLINE UINT16_C(0x0008)
#define BUSTER_WF_OPT_FN_USED UINT16_C(0x0010)
#define BUSTER_WF_OPT_FN_DEFERRED_INLINE UINT16_C(0x0020)
#define BUSTER_WF_OPT_FN_FELL_BACK_O0 UINT16_C(0x0040)
#define BUSTER_WF_OPT_FN_EMITTED UINT16_C(0x0080)
#define BUSTER_WF_OPT_FN_OPT_ELIGIBLE UINT16_C(0x0100)
#define BUSTER_WF_OPT_FN_PARAMS_LAZY UINT16_C(0x0200)
#define BUSTER_WF_OPT_FN_KEEP UINT16_C(0x0400)
#define BUSTER_WF_OPT_FN_C99_INLINE UINT16_C(0x0800)
#define BUSTER_WF_OPT_FN_OLD_STYLE UINT16_C(0x1000) // no prototype: arguments arrive after the default promotions (#5926)
#define BUSTER_WF_OPT_FN_NO_EXTDEF UINT16_C(0x4000) // only an inline definition (C17 6.7.4p7), known behind the file's end
#define BUSTER_WF_OPT_FN_GNU_INLINE UINT16_C(0x8000) // `gnu_inline`: not a definition that another one may not stand beside
#define BUSTER_WF_OPT_FN_VERIFIED UINT16_C(0x2000)  // --opt-verify's checkers accepted its IR, selection and allocation

typedef struct WfOptFnDesc WfOptFnDesc;
struct WfOptFnDesc
{
    uint32_t name_id;
    uint32_t fn_index;
    uint32_t tok_off;
    uint32_t data_off;
    uint32_t tok_count;
    uint32_t line_span_off;
    uint32_t line_span_count;
    uint32_t param_off;
    uint32_t nparams;
    uint32_t wf_ret_ty;
    WfOptTypeId opt_ret_ty;
    WfOptTypeId fn_opt_ty;
    uint32_t wf_fn_flags;
    uint32_t attr_flags;
    uint32_t attr_idx;
    uint32_t name_mark; // where the names of its definition are in WfOptUnitStore.name_log
    uint32_t fallback_ref_off;
    uint32_t fallback_ref_count;
    uint16_t flags;
    uint8_t pragma_pack;
    uint8_t pragma_visibility;
    uint8_t fp_contract;
    uint8_t fenv_access;
    uint8_t pad0[2];
    WfParamMask kr_promoted_mask; // WfFnJob's (#5882)
    uint32_t ov_limit; // overload candidate count at capture time (#6927)
};

typedef struct WfOptCaptureStats WfOptCaptureStats;
struct WfOptCaptureStats
{
    uint32_t captured_fns;
    uint32_t captured_deferred_fns;
    uint32_t captured_body_toks;
    uint32_t captured_params;
    uint32_t captured_line_spans;
    uint32_t name_log_entries;
    uint64_t name_swaps; // how often one was exchanged with the tables
    uint32_t type_count;
    uint32_t fn_sig_count;
    uint32_t attr_count;
    uint32_t fallback_fns;
    uint32_t fallback_refs_total;
    uint32_t no_memory_fns; // of the fallback_fns, the ones that the optimizer had no memory for
    uint64_t tok_bytes_used;
    uint64_t capture_total_bytes;
};

#define BUSTER_WF_OPT_MAX_PARAMS 262144u
#define BUSTER_WF_OPT_MAX_LINE_SPANS 262144u
#define BUSTER_WF_OPT_MAX_NAME_LOG 524288u
#define BUSTER_WF_OPT_MAX_FALLBACK_REFS 524288u
#define BUSTER_WF_OPT_MAX_TYPES 131072u
#define BUSTER_WF_OPT_MAX_FN_SIGS 32768u
#define BUSTER_WF_OPT_MAX_SIG_PARAMS 131072u
#define BUSTER_WF_OPT_MAX_ATTRS 65536u
#define BUSTER_WF_OPT_MAX_STR_POOL (UINT32_C(1) << 20)
#define BUSTER_WF_OPT_TOK_CAP_DEFAULT 4194304u
#define BUSTER_WF_OPT_TYPE_HASH_INIT 4096u
#define BUSTER_WF_OPT_TYPE_HASH_CAP 262144u

typedef struct WfOptUnitStore WfOptUnitStore;
struct WfOptUnitStore
{
    uint32_t* tok_data;
    uint8_t* tok_kind;
    uint32_t tok_cap;
    uint32_t tok_kind_used;
    uint32_t tok_data_used;
    uint32_t tok_longest; // the most tokens that a body has
    bool tok_huge;
    bool tok_owned;
    bool tok_tail_dirty;
    bool always_inline; // a function of the unit is: there is something to inline (compiler/opt/b1_inline.c)
    bool weak_in_body;  // a body may have a declaration that makes its symbol weak, which is read after code that uses it (#6106)
    bool asm_in_body;   // a body may have a declaration with an asm label, which is read after code that uses the target (#6659)

    WfOptFnDesc* fns;
    uint32_t fn_count;
    uint32_t fn_cap;

    uint32_t* param_ids;
    uint32_t* param_wf_tys;
    WfOptTypeId* param_opt_tys;
    uint32_t param_used;
    uint32_t param_cap;

    WfOptLineSpan* line_spans;
    uint32_t line_span_used;
    uint32_t line_span_cap;

    WfOptNameLog* name_log;
    uint32_t name_count;
    uint32_t name_cap;
    uint32_t name_at;     // the entries from here on hold what comes later in the file than the tables, but for the ones in name_own
    uint32_t name_fn;     // the function whose names the tables have, or BUSTER_WF_OPT_NAMES_END
    uint32_t name_mark;   // its place in the log
    uint32_t name_own;    // 1 + the last entry that was exchanged for the tokens of name_fn alone, or 0
    uint32_t name_stored; // name_count when the last function was stored: a name is logged once between two functions
    uint32_t name_max;    // the highest identifier that a stored function names. Only a change of one up to it can matter
    uint32_t name_top;    // the highest one that the last function names, until wf_opt_store_names
    uint32_t name_most;   // the highest one that any names
    uint8_t* name_is;     // 1 for each identifier above name_floor that the first name_marked functions name
    uint32_t name_marked;
    uint32_t name_floor;  // up to here, a stored function may name any
    uint32_t name_seen[2]; // how many identifiers there were in the last batch of tokens with a stored function, and in the one before
    uint32_t name_sid;    // the number of structs when the last function was stored
    uint32_t late_sid;    // the highest struct in WfOptCtx.struct_from

    uint32_t* fallback_refs;
    uint32_t fallback_ref_used;
    uint32_t fallback_ref_cap;
};

typedef struct WfOptSpecRes WfOptSpecRes;
struct WfOptSpecRes
{
    WfOptTypeId base_ty;
    WfOptDeclAttr attr;
    uint32_t vec_bytes;
    bool is_typedef;
    bool has_typeof;
    bool seen;
};

typedef struct WfOptCtx WfOptCtx;
struct WfOptCtx
{
    WfOptCfg cfg;
    WfOptUnitStore store;
    WfOptCaptureStats stats;

    // Single contiguous mmap backing slab (1 mmap + 1 munmap -> minimal kernel VMA overhead).
    uint8_t* slab_raw;
    size_t slab_raw_bytes;
    uint8_t* slab_base;
    size_t slab_bytes;

    // Canonical deduplicated C17 type interner + side tables (Opt-1.3)
    WfOptType* types;
    uint32_t type_count;
    uint32_t type_cap;
    uint32_t* type_hash;
    uint32_t type_hash_cap;
    uint32_t type_hash_used;

    WfOptFnSig* fn_sigs;
    uint32_t fn_sig_count;
    uint32_t fn_sig_cap;
    WfOptTypeId* fn_sig_params;
    uint32_t fn_sig_param_used;
    uint32_t fn_sig_param_cap;

    WfOptDeclAttr* attrs;
    uint32_t attr_count;
    uint32_t attr_cap;

    char* str_pool;
    uint32_t str_used;
    uint32_t str_cap;

    WfOptIdentMeta* ident_meta;
    uint32_t ident_meta_cap;

    // Lazy file-scope declaration index (#6546): 1-based newest pending decl per ident_id, or 0.
    // Only active on single-tile units (zero-copy in main_tile); pending_decl_active gates all lookups.
    uint32_t* pending_decl_head;
    WfOptPendingDecl* pending_decls;
    uint32_t pending_decl_count;
    uint32_t pending_decl_active;
    uint32_t pending_decl_cap;
    uint8_t* fn_kinds;  // for wf_opt_puts_apart: as many as a tile has
    uint32_t* fn_datas; // and the data of these tokens

    WfOptStructMeta* struct_meta;
    uint32_t* struct_from; // of a struct that a stored function may know without its body: the first function behind the body. Else 0
    uint32_t struct_meta_cap;

    WfOptFieldMeta* field_meta;
    uint32_t field_meta_cap;

    // Pre-interned unqualified primitive WfOptTypeIds (1..21) for O(1) lookup.
    WfOptTypeId prim_ty[24];

    // Sparse dirty lists for O(touched) batch unit reset (avoids full ident_meta memset on musl1336).
    uint32_t* dirty_idents;
    uint32_t dirty_ident_count;
    uint32_t* dirty_structs;
    uint32_t dirty_struct_count;
    uint32_t* dirty_fields;
    uint32_t dirty_field_count;

    // O(1) generation-stamped symbol deduplication for fallback_refs.
    uint32_t* sym_seen_gen;
    uint32_t sym_seen_cap;
    uint32_t sym_seen_cur;

    // Cached identifier ID for C17 `_Atomic` (not in -O0 wf_keywords[] -> zero -O0 impact).
    uint32_t id_atomic;
    uint32_t cur_decl_start;
    WfOptSpecRes stream_spec;
    uint32_t next_enum_id;
    uint32_t next_tbaa_record;
    uint8_t cur_fp_contract;
    uint8_t cur_fenv_access;
    bool materializing_decl;
    bool initialized;
    bool capture_active;
    bool unit_finished;
    bool emitting_fallback;
    bool checking; // -O0's lowering runs for its checks alone, and B1 knows builtins that it doesn't
    uint32_t b1_lacks; // the identifier of a builtin that B1 has just refused, or 0
    char fallback_diag[160];
    // The driver's, or NULL: called for each function that takes -O0's code. WHY is NULL when --bisect-fn left it out.
    void (*fell_back)(const char* name, uint32_t length, const char* why);
#if defined(BUSTER_WF_IR_SINK) && BUSTER_WF_IR_SINK
    void* b1_sink;
#endif
};
