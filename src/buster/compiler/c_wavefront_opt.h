// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Wavefront optimizing path seam (#5520, #5522 Opt-1):
//   - Zero -O0 overhead: compiled ONLY when BUSTER_WF_OPT == 1 (buster-wf-opt / wf_opt_test).
//   - WfOptUnitStore: #5304-generalized persistent packed function body & binding capture across tile reuse.
//   - WfOptType / WfOptFnSig / WfOptDeclAttr / WfOptStructMeta / WfOptFieldMeta: opt-only C17 semantic side tables.
//   - WfOptCfg & Fallback Compatibility Contract: CLI flags, Clang 23.1.4 predefines, strict/incompatible refusal.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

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

// Target ISA feature bits (explicitly feature-gated beyond generic x86-64-v4, #5525/#5522).
#define BUSTER_WF_ISA_SSE2 (UINT64_C(1) << 0)
#define BUSTER_WF_ISA_SSE3 (UINT64_C(1) << 1)
#define BUSTER_WF_ISA_SSSE3 (UINT64_C(1) << 2)
#define BUSTER_WF_ISA_SSE4_1 (UINT64_C(1) << 3)
#define BUSTER_WF_ISA_SSE4_2 (UINT64_C(1) << 4)
#define BUSTER_WF_ISA_POPCNT (UINT64_C(1) << 5)
#define BUSTER_WF_ISA_CX16 (UINT64_C(1) << 6)
#define BUSTER_WF_ISA_LAHF_SAHF (UINT64_C(1) << 7)
#define BUSTER_WF_ISA_CRC32 (UINT64_C(1) << 8)
#define BUSTER_WF_ISA_AVX (UINT64_C(1) << 9)
#define BUSTER_WF_ISA_AVX2 (UINT64_C(1) << 10)
#define BUSTER_WF_ISA_BMI (UINT64_C(1) << 11)
#define BUSTER_WF_ISA_BMI2 (UINT64_C(1) << 12)
#define BUSTER_WF_ISA_FMA (UINT64_C(1) << 13)
#define BUSTER_WF_ISA_F16C (UINT64_C(1) << 14)
#define BUSTER_WF_ISA_LZCNT (UINT64_C(1) << 15)
#define BUSTER_WF_ISA_MOVBE (UINT64_C(1) << 16)
#define BUSTER_WF_ISA_XSAVE (UINT64_C(1) << 17)
#define BUSTER_WF_ISA_AVX512F (UINT64_C(1) << 18)
#define BUSTER_WF_ISA_AVX512BW (UINT64_C(1) << 19)
#define BUSTER_WF_ISA_AVX512CD (UINT64_C(1) << 20)
#define BUSTER_WF_ISA_AVX512DQ (UINT64_C(1) << 21)
#define BUSTER_WF_ISA_AVX512VL (UINT64_C(1) << 22)
#define BUSTER_WF_ISA_PCLMUL (UINT64_C(1) << 23)
#define BUSTER_WF_ISA_VPCLMULQDQ (UINT64_C(1) << 24)
#define BUSTER_WF_ISA_AVX512VBMI (UINT64_C(1) << 25)
#define BUSTER_WF_ISA_AVX512VBMI2 (UINT64_C(1) << 26)
#define BUSTER_WF_ISA_AVX512VNNI (UINT64_C(1) << 27)
#define BUSTER_WF_ISA_AVX512BITALG (UINT64_C(1) << 28)
#define BUSTER_WF_ISA_AVX512VPOPCNTDQ (UINT64_C(1) << 29)
#define BUSTER_WF_ISA_AVX512IFMA (UINT64_C(1) << 30)
#define BUSTER_WF_ISA_AVX512BF16 (UINT64_C(1) << 31)
#define BUSTER_WF_ISA_AVX512VP2INTERSECT (UINT64_C(1) << 32)
#define BUSTER_WF_ISA_AVXVNNI (UINT64_C(1) << 33)
#define BUSTER_WF_ISA_GFNI (UINT64_C(1) << 34)
#define BUSTER_WF_ISA_AES (UINT64_C(1) << 35)
#define BUSTER_WF_ISA_VAES (UINT64_C(1) << 36)
#define BUSTER_WF_ISA_ADX (UINT64_C(1) << 37)
#define BUSTER_WF_ISA_SHA (UINT64_C(1) << 38)
#define BUSTER_WF_ISA_SSE4A (UINT64_C(1) << 39)
#define BUSTER_WF_ISA_FSGSBASE (UINT64_C(1) << 40)
#define BUSTER_WF_ISA_RDRND (UINT64_C(1) << 41)
#define BUSTER_WF_ISA_RDSEED (UINT64_C(1) << 42)
#define BUSTER_WF_ISA_CLWB (UINT64_C(1) << 43)
#define BUSTER_WF_ISA_CLFLUSHOPT (UINT64_C(1) << 44)
#define BUSTER_WF_ISA_CLZERO (UINT64_C(1) << 45)
#define BUSTER_WF_ISA_PKU (UINT64_C(1) << 46)
#define BUSTER_WF_ISA_RDPID (UINT64_C(1) << 47)
#define BUSTER_WF_ISA_RDPRU (UINT64_C(1) << 48)
#define BUSTER_WF_ISA_SHSTK (UINT64_C(1) << 49)
#define BUSTER_WF_ISA_INVPCID (UINT64_C(1) << 50)
#define BUSTER_WF_ISA_MWAITX (UINT64_C(1) << 51)
#define BUSTER_WF_ISA_PRFCHW (UINT64_C(1) << 52)
#define BUSTER_WF_ISA_PREFETCHI (UINT64_C(1) << 53)
#define BUSTER_WF_ISA_WBNOINVD (UINT64_C(1) << 54)
#define BUSTER_WF_ISA_MOVDIRI (UINT64_C(1) << 55)
#define BUSTER_WF_ISA_MOVDIR64B (UINT64_C(1) << 56)
#define BUSTER_WF_ISA_XSAVEOPT (UINT64_C(1) << 57)
#define BUSTER_WF_ISA_XSAVEC (UINT64_C(1) << 58)
#define BUSTER_WF_ISA_XSAVES (UINT64_C(1) << 59)
#define BUSTER_WF_ISA_ZNVER5_TUNE (UINT64_C(1) << 60)

// Cumulative architecture baseline ISA masks (x86-64-v4 does NOT imply VBMI/VBMI2/VPCLMULQDQ/PCLMUL!).
#define BUSTER_WF_ISA_MASK_X86_64 (BUSTER_WF_ISA_SSE2)
#define BUSTER_WF_ISA_MASK_V2                                                                                                  \
    (BUSTER_WF_ISA_MASK_X86_64 | BUSTER_WF_ISA_SSE3 | BUSTER_WF_ISA_SSSE3 | BUSTER_WF_ISA_SSE4_1 | BUSTER_WF_ISA_SSE4_2 |     \
     BUSTER_WF_ISA_POPCNT | BUSTER_WF_ISA_CX16 | BUSTER_WF_ISA_LAHF_SAHF | BUSTER_WF_ISA_CRC32)
#define BUSTER_WF_ISA_MASK_V3                                                                                                  \
    (BUSTER_WF_ISA_MASK_V2 | BUSTER_WF_ISA_AVX | BUSTER_WF_ISA_AVX2 | BUSTER_WF_ISA_BMI | BUSTER_WF_ISA_BMI2 |                \
     BUSTER_WF_ISA_FMA | BUSTER_WF_ISA_F16C | BUSTER_WF_ISA_LZCNT | BUSTER_WF_ISA_MOVBE | BUSTER_WF_ISA_XSAVE)
#define BUSTER_WF_ISA_MASK_V4                                                                                                  \
    (BUSTER_WF_ISA_MASK_V3 | BUSTER_WF_ISA_AVX512F | BUSTER_WF_ISA_AVX512BW | BUSTER_WF_ISA_AVX512CD |                        \
     BUSTER_WF_ISA_AVX512DQ | BUSTER_WF_ISA_AVX512VL)
#define BUSTER_WF_ISA_MASK_ZNVER5                                                                                              \
    (BUSTER_WF_ISA_MASK_V4 | BUSTER_WF_ISA_PCLMUL | BUSTER_WF_ISA_VPCLMULQDQ | BUSTER_WF_ISA_AVX512VBMI |                     \
     BUSTER_WF_ISA_AVX512VBMI2 | BUSTER_WF_ISA_AVX512VNNI | BUSTER_WF_ISA_AVX512BITALG | BUSTER_WF_ISA_AVX512VPOPCNTDQ |      \
     BUSTER_WF_ISA_AVX512IFMA | BUSTER_WF_ISA_AVX512BF16 | BUSTER_WF_ISA_AVX512VP2INTERSECT | BUSTER_WF_ISA_AVXVNNI |         \
     BUSTER_WF_ISA_GFNI | BUSTER_WF_ISA_AES | BUSTER_WF_ISA_VAES | BUSTER_WF_ISA_ADX | BUSTER_WF_ISA_SHA |                    \
     BUSTER_WF_ISA_SSE4A | BUSTER_WF_ISA_FSGSBASE | BUSTER_WF_ISA_RDRND | BUSTER_WF_ISA_RDSEED | BUSTER_WF_ISA_CLWB |         \
     BUSTER_WF_ISA_CLFLUSHOPT | BUSTER_WF_ISA_CLZERO | BUSTER_WF_ISA_PKU | BUSTER_WF_ISA_RDPID | BUSTER_WF_ISA_RDPRU |        \
     BUSTER_WF_ISA_SHSTK | BUSTER_WF_ISA_INVPCID | BUSTER_WF_ISA_MWAITX | BUSTER_WF_ISA_PRFCHW | BUSTER_WF_ISA_PREFETCHI |    \
     BUSTER_WF_ISA_WBNOINVD | BUSTER_WF_ISA_MOVDIRI | BUSTER_WF_ISA_MOVDIR64B | BUSTER_WF_ISA_XSAVEOPT |                      \
     BUSTER_WF_ISA_XSAVEC | BUSTER_WF_ISA_XSAVES | BUSTER_WF_ISA_ZNVER5_TUNE)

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
    bool pic;
    bool pie;
    bool debug_info;
    bool opt_strict;
    bool opt_report; // name each function that takes -O0's code, and why
    bool opt_list;   // name every captured function, with the index that --bisect-fn takes and whose code it has
    bool opt_verify;
    bool bisect_active;
    bool capture_stats;
    bool force_capture;
    bool capture_only;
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

// Canonical C17 §6.5p7 TBAA alias-class IDs (0 = universal alias: char/schar/uchar/void/may_alias).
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
#define BUSTER_WF_TBAA_VECTOR 14u
#define BUSTER_WF_TBAA_RECORD_BASE 16u

typedef uint32_t WfOptTypeId;

typedef struct WfOptType WfOptType;
struct WfOptType
{
    uint8_t kind;
    uint8_t quals;
    uint8_t flags;
    uint8_t pad0;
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
    uint32_t latest_bind_log;
};

// ---------------------------------------------------------------------------
// Opt-1.2: WfOptUnitStore Persistent Per-Unit Capture
// ---------------------------------------------------------------------------
typedef struct WfOptBindLog WfOptBindLog;
struct WfOptBindLog
{
    uint32_t ident_id;
    WfOptTypeId opt_ty;
    uint32_t attr_flags;
    uint32_t prev_log_idx;
    uint64_t wf_bind;
};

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
    uint32_t bind_log_mark;
    uint32_t fallback_ref_off;
    uint32_t fallback_ref_count;
    uint16_t flags;
    uint8_t pragma_pack;
    uint8_t fp_contract;
    uint8_t fenv_access;
    uint8_t pad0[3];
    uint64_t kr_float_mask; // WfFnJob's: K&R float parameters whose incoming ABI value is promoted double (#5882)
};

typedef struct WfOptCaptureStats WfOptCaptureStats;
struct WfOptCaptureStats
{
    uint32_t captured_fns;
    uint32_t captured_deferred_fns;
    uint32_t captured_body_toks;
    uint32_t captured_params;
    uint32_t captured_line_spans;
    uint32_t bind_log_entries;
    uint32_t type_count;
    uint32_t fn_sig_count;
    uint32_t attr_count;
    uint32_t fallback_fns;
    uint32_t fallback_refs_total;
    uint64_t tok_bytes_used;
    uint64_t capture_total_bytes;
};

#define BUSTER_WF_OPT_MAX_FNS 65536u
#define BUSTER_WF_OPT_MAX_PARAMS 262144u
#define BUSTER_WF_OPT_MAX_LINE_SPANS 262144u
#define BUSTER_WF_OPT_MAX_BIND_LOG 524288u
#define BUSTER_WF_OPT_MAX_FALLBACK_REFS 524288u
#define BUSTER_WF_OPT_MAX_TYPES 131072u
#define BUSTER_WF_OPT_MAX_FN_SIGS 32768u
#define BUSTER_WF_OPT_MAX_SIG_PARAMS 131072u
#define BUSTER_WF_OPT_MAX_ATTRS 65536u
#define BUSTER_WF_OPT_MAX_STR_POOL (UINT32_C(1) << 20)
#define BUSTER_WF_OPT_TOK_CAP_DEFAULT 4194304u
#define BUSTER_WF_OPT_TYPE_HASH_INIT 4096u
#define BUSTER_WF_OPT_TYPE_HASH_CAP 262144u
#define BUSTER_WF_PRAGMA_OPT_STDC_BIT 0x20000000u
#define BUSTER_WF_OPT_STDC_FP_CONTRACT 1u
#define BUSTER_WF_OPT_STDC_FENV_ACCESS 2u
#define BUSTER_WF_OPT_STDC_CX_LIMITED 3u
#define BUSTER_WF_OPT_STDC_VAL_DEFAULT 0u
#define BUSTER_WF_OPT_STDC_VAL_ON 1u
#define BUSTER_WF_OPT_STDC_VAL_OFF 2u

typedef struct WfOptUnitStore WfOptUnitStore;
struct WfOptUnitStore
{
    uint32_t* tok_data;
    uint8_t* tok_kind;
    uint32_t tok_cap;
    uint32_t tok_kind_used;
    uint32_t tok_data_used;
    bool tok_huge;
    bool tok_owned;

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

    WfOptBindLog* bind_log;
    uint32_t bind_log_count;
    uint32_t bind_log_cap;

    uint32_t* fallback_refs;
    uint32_t fallback_ref_used;
    uint32_t fallback_ref_cap;
};

#define BUSTER_WF_OPT_MAX_WIDE_FNS 256u

typedef struct WfOptWideFn WfOptWideFn;
struct WfOptWideFn
{
    uint32_t ident_id;
    uint32_t ty;
};

typedef struct WfOptCtx WfOptCtx;
struct WfOptCtx
{
    WfOptCfg cfg;
    WfOptUnitStore store;
    WfOptCaptureStats stats;

    // Single contiguous mmap backing slab (1 mmap + 1 munmap -> minimal kernel VMA overhead).
    uint8_t* slab_base;
    size_t slab_bytes;

    // Canonical deduplicated C17 type interner + side tables (Opt-1.3)
    WfOptType* types;
    uint32_t type_count;
    uint32_t type_cap;
    uint32_t* type_hash;
    uint32_t type_hash_cap;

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

    WfOptStructMeta* struct_meta;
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
    uint32_t next_enum_id;
    uint32_t next_tbaa_record;
    uint8_t cur_fp_contract;
    uint8_t cur_fenv_access;
    bool initialized;
    bool capture_active;
    bool unit_finished;
    bool emitting_fallback;
    bool checking; // -O0's lowering runs for its checks alone, and B1 knows builtins that it doesn't
    char fallback_diag[160];
    // Functions that take or return a wide vector (#5849): called ones whose linkage the end of the unit decides, and
    // old-style definitions with internal linkage, whose bindings have no parameter types.
    WfOptWideFn wide_calls[BUSTER_WF_OPT_MAX_WIDE_FNS];
    WfOptWideFn wide_old_style[BUSTER_WF_OPT_MAX_WIDE_FNS];
    uint32_t wide_call_count;
    uint32_t wide_old_style_count;
    // The driver's, or NULL: called for each function that takes -O0's code. WHY is NULL when --bisect-fn left it out.
    void (*fell_back)(const char* name, uint32_t length, const char* why);
#if defined(BUSTER_WF_IR_SINK) && BUSTER_WF_IR_SINK
    void* b1_sink;
#endif
};
