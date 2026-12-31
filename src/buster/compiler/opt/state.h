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
    bool strict_aliasing; // no pass asks for it: see "Alias classes" in docs/c-types-and-constants.md
    bool strict_aliasing_explicit;
    bool wrapv;
    bool no_inline;     // -fno-inline: only always_inline functions go into their callers
    bool inline_hinted; // -fno-inline-functions: and those that are declared inline
    bool pic;
    bool pie;
    bool debug_info;
    bool opt_strict;
    bool opt_report; // name each function that takes -O0's code, and why
    bool spmd_report;
    uint8_t spmd_lanes;
    bool opt_list;   // name every captured function, with the index that --bisect-fn takes and whose code it has
    bool opt_verify;
    bool periodic_loops; // -fperiodic-loops: skip proven periods of counted integer loops
    bool bisect_active;
    bool capture_stats;
    bool force_capture;
    bool capture_only;
    bool no_sibling_calls; // -fno-optimize-sibling-calls also disables the self-recursion pass
    uint32_t bisect_lo;
    uint32_t bisect_hi;
    uint64_t isa_on;
    uint64_t isa_off;
    uint64_t isa_mask;
    const char* record_path; // --opt-verify=FILE's, which the driver writes, or NULL
};

// Every setting of WfOptCfg that decides predefined macros (#7193). Both wf_predef_cfg_hash_cold and
// wf_opt_seed_predefs_cold consume only this value so a macro cannot read a setting that the key omits.
typedef struct WfOptPredefKey WfOptPredefKey;
struct WfOptPredefKey
{
    uint64_t isa_mask;
    uint8_t opt_level;
    uint8_t arch;
    bool no_inline;
    bool fast_math;
    bool no_math_errno;
    bool pic;
    bool pie;
};

static inline WfOptPredefKey wf_opt_predef_key(const WfOptCfg* cfg)
{
    const WfOptPredefKey key = {
        .isa_mask = cfg->isa_mask,
        .opt_level = cfg->opt_level,
        .arch = cfg->arch,
        .no_inline = cfg->no_inline,
        .fast_math = cfg->fast_math,
        .no_math_errno = cfg->no_math_errno,
        .pic = cfg->pic,
        .pie = cfg->pie,
    };
    return key;
}

typedef struct WfOptIdentMeta WfOptIdentMeta;
struct WfOptIdentMeta
{
    uint32_t attr_flags;      // of its declarations, BUSTER_WF_LINK_*
    uint32_t latest_name_log; // 1 + the last entry of WfOptUnitStore.name_log for it, or 0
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

typedef struct WfSpmdLoop WfSpmdLoop;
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
    uint32_t wf_fn_flags;
    uint32_t name_mark; // where the names of its definition are in WfOptUnitStore.name_log
    uint32_t fallback_ref_off;
    uint32_t fallback_ref_count;
    uint16_t flags;
    uint8_t pragma_pack;
    uint8_t pragma_visibility;
    uint8_t fp_contract;
    uint8_t fenv_access;
    uint8_t spmd_calls; // unseen, on the path from a region, or checked
    uint8_t pad0[2];
    WfParamMask kr_promoted_mask; // WfFnJob's (#5882)
    uint32_t ov_limit; // overload candidate count at capture time (#6927)
    WfSpmdLoop* spmd;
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
#define BUSTER_WF_OPT_TOK_CAP_DEFAULT 4194304u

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
    uint32_t foreach_id;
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

    WfOptIdentMeta* ident_meta;
    uint32_t ident_meta_cap;

    uint32_t* struct_from; // of a struct that a stored function may know without its body: the first function behind the body. Else 0

    // Sparse dirty lists for O(touched) batch unit reset (avoids full ident_meta memset on musl1336).
    uint32_t* dirty_idents;
    uint32_t dirty_ident_count;

    // O(1) generation-stamped symbol deduplication for fallback_refs.
    uint32_t* sym_seen_gen;
    uint32_t sym_seen_cap;
    uint32_t sym_seen_cur;

    uint8_t cur_fp_contract;
    uint8_t cur_fenv_access;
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
    void* b1_init; // the automatic object whose initializer B1 reads now (WfB1Init)
#endif
};
