// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Wavefront Engine: L1D/L2 tile-locked vertical SoA C compiler for AMD Zen 5.
#ifndef BUSTER_C_WAVEFRONT_BASE_H
#define BUSTER_C_WAVEFRONT_BASE_H

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "buster/compiler/host_isa.h"
#include <elf.h>
#include <errno.h>
#include <fcntl.h>
#include <nmmintrin.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#define BUSTER_WF_HUGE_PAGE (UINT64_C(1) << 21)
#define BUSTER_WF_SLAB_BYTES (UINT64_C(256) << 20)
#define BUSTER_WF_SRC_PAD 256u
#ifndef BUSTER_WF_TILE_MAX
#define BUSTER_WF_TILE_MAX 262144u
#endif
#define BUSTER_WF_TILE_PAD 64u

#if defined(__clang__) && defined(__x86_64__)
#define BUSTER_WF_PRESERVE_MOST __attribute__((noinline, preserve_most))
#define BUSTER_WF_PRESERVE_WARM __attribute__((noinline, preserve_most, section(".text.wf_warm_be")))
#define BUSTER_WF_PRESERVE_WARM_HEAD __attribute__((noinline, preserve_most, aligned(4096), section(".text.wf_warm_be")))
#define BUSTER_WF_PRESERVE_WARM_OZ __attribute__((noinline, preserve_most, minsize, section(".text.wf_warm_be")))
#define BUSTER_WF_PRESERVE_WARM_FE __attribute__((noinline, preserve_most, section(".text.wf_warm_fe")))
#define BUSTER_WF_PRESERVE_COLD __attribute__((noinline, cold, preserve_most))
#define BUSTER_WF_PRESERVE_COLD_OZ __attribute__((noinline, cold, preserve_most, minsize))
#define BUSTER_WF_PRESERVE_FE_COLD __attribute__((noinline, cold, preserve_most, section(".text.wf_cold")))
#define BUSTER_WF_HOT_BE_PM __attribute__((noinline, aligned(64), section(".text.wf_hot_be")))
#define BUSTER_WF_WARM_OZ __attribute__((noinline, minsize, section(".text.wf_warm_be")))
#else
#define BUSTER_WF_PRESERVE_MOST __attribute__((noinline))
#define BUSTER_WF_PRESERVE_WARM __attribute__((noinline, section(".text.wf_warm_be")))
#define BUSTER_WF_PRESERVE_WARM_HEAD __attribute__((noinline, aligned(4096), section(".text.wf_warm_be")))
#define BUSTER_WF_PRESERVE_WARM_OZ __attribute__((noinline, section(".text.wf_warm_be")))
#define BUSTER_WF_PRESERVE_WARM_FE __attribute__((noinline, section(".text.wf_warm_fe")))
#define BUSTER_WF_PRESERVE_COLD __attribute__((noinline, cold))
#define BUSTER_WF_PRESERVE_COLD_OZ __attribute__((noinline, cold))
#define BUSTER_WF_PRESERVE_FE_COLD __attribute__((noinline, cold, section(".text.wf_cold")))
#define BUSTER_WF_HOT_BE_PM __attribute__((noinline, aligned(64), section(".text.wf_hot_be")))
#define BUSTER_WF_WARM_OZ __attribute__((noinline, section(".text.wf_warm_be")))
#endif
#define BUSTER_WF_WARM __attribute__((noinline, section(".text.wf_warm_be")))
#define BUSTER_WF_WARM_FE __attribute__((noinline, section(".text.wf_warm_fe")))
#define BUSTER_WF_COLD __attribute__((noinline, cold))
#define BUSTER_WF_HOT_FE __attribute__((noinline, aligned(64), section(".text.wf_hot_fe")))
#define BUSTER_WF_HOT_BE __attribute__((noinline, aligned(64), section(".text.wf_hot_be")))
#define BUSTER_WF_HOT_BE_HEAD __attribute__((noinline, aligned(4096), section(".text.wf_hot_be")))
#define BUSTER_WF_HOT_ENC __attribute__((noinline, aligned(4096), section(".text.wf_hot_enc")))
#define BUSTER_WF_WARM_BE_HEAD __attribute__((noinline, aligned(4096), section(".text.wf_warm_be")))

// Dual-Direct Interner (9700X-tuned):
//   Tier-0: <=8B direct-mapped pre-baked L1D/L2 table (16 B/entry; default 8192 = 128 KB).
//   Tier-1: <=24B direct-mapped pre-baked L2 table (32 B/entry; default 2048 = 64 KB).
#ifndef BUSTER_WF_T0_SHIFT
#define BUSTER_WF_T0_SHIFT 12u
#endif
#define BUSTER_WF_T0_SIZE (1u << BUSTER_WF_T0_SHIFT)
#define BUSTER_WF_T0_MASK (BUSTER_WF_T0_SIZE - 1u)

#ifndef BUSTER_WF_T1_SHIFT
#define BUSTER_WF_T1_SHIFT 13u
#endif
#define BUSTER_WF_T1_SIZE (1u << BUSTER_WF_T1_SHIFT)
#define BUSTER_WF_T1_MASK (BUSTER_WF_T1_SIZE - 1u)

// L2 1 MB 8-way AVX2 identifier slot table (default 16384 sets * 64 B = 1,048,576 B, 131,072 slots).
#ifndef BUSTER_WF_L2_SETS
#define BUSTER_WF_L2_SETS 16384u
#endif
#define BUSTER_WF_L2_MASK (BUSTER_WF_L2_SETS - 1u)

// L1D 16 KB active-macro bloom filter (2048 * 64 = 131,072 bits).
#define BUSTER_WF_BLOOM_WORDS 2048u
#define BUSTER_WF_BLOOM_MASK ((BUSTER_WF_BLOOM_WORDS * 64u) - 1u)

// 16 KB L1D direct-mapped struct-member cache (1024 * 16 B) + 512 KB 4-way L2 backing store (32,768 slots).
#define BUSTER_WF_MEMB_L1_SHIFT 10u
#define BUSTER_WF_MEMB_L1_SIZE (1u << BUSTER_WF_MEMB_L1_SHIFT)
#define BUSTER_WF_MEMB_SHIFT 13u
#define BUSTER_WF_MEMB_SETS (1u << BUSTER_WF_MEMB_SHIFT)
#define BUSTER_WF_MEMB_MASK (BUSTER_WF_MEMB_SETS - 1u)

// Pinned 16 KB L1D MicroOp ring (2048 * 8 B = 16,384 B).
#define BUSTER_WF_MOP_RING_CAP 2048u
#define BUSTER_WF_MOP_FLUSH_AT 1024u
#define BUSTER_WF_MAX_FN_FIXUPS 512u

#define BUSTER_WF_MAX_IDENTS 131072u
#define BUSTER_WF_MAX_MACROS 32768u
#define BUSTER_WF_MAX_STRUCTS 8192u
#define BUSTER_WF_MAX_ARRAYS 2048u
#define BUSTER_WF_MAX_SYMS 65536u
#define BUSTER_WF_MAX_RELOCS 524288u
#define BUSTER_WF_MAX_DATA_RELOCS 131072u
#define BUSTER_WF_MAX_I64_POOL 131072u
#define BUSTER_WF_MAX_F64_POOL 32768u
#define BUSTER_WF_MAX_LABELS 32768u
#define BUSTER_WF_MAX_PATCHES 131072u
#define BUSTER_WF_MAX_LOCALS 512u
#define BUSTER_WF_MAX_UNDO 2048u
#define BUSTER_WF_MAX_CONTROL 512u
#define BUSTER_WF_MAX_PARAMS 32u

// Dense 1-byte token kinds arranged for single-VPSHUFB classification and precedence lookup.
enum WfTokKind
{
    WF_TOK_EOF = 0,
    WF_TOK_IDENT = 1,
    WF_TOK_INT = 2,
    WF_TOK_STR = 3,
    WF_TOK_CHAR = 4,
    WF_TOK_INT64 = 5,
    WF_TOK_FLOAT = 6,

    WF_TOK_LPAREN = 16,
    WF_TOK_RPAREN = 17,
    WF_TOK_LBRACE = 18,
    WF_TOK_RBRACE = 19,
    WF_TOK_LBRACKET = 20,
    WF_TOK_RBRACKET = 21,
    WF_TOK_SEMI = 22,
    WF_TOK_COMMA = 23,
    WF_TOK_COLON = 24,
    WF_TOK_QUESTION = 25,
    WF_TOK_DOT = 26,
    WF_TOK_ARROW = 27,
    WF_TOK_BITNOT = 28,
    WF_TOK_ASSIGN = 32,
    WF_TOK_ADD_ASSIGN = 33,
    WF_TOK_SUB_ASSIGN = 34,
    WF_TOK_MUL_ASSIGN = 35,
    WF_TOK_DIV_ASSIGN = 36,
    WF_TOK_MOD_ASSIGN = 37,
    WF_TOK_AND_ASSIGN = 38,
    WF_TOK_OR_ASSIGN = 39,
    WF_TOK_XOR_ASSIGN = 40,
    WF_TOK_SHL_ASSIGN = 41,
    WF_TOK_SHR_ASSIGN = 42,
    WF_TOK_LOR = 43,
    WF_TOK_LAND = 44,
    WF_TOK_BITOR = 45,
    WF_TOK_BITXOR = 46,
    WF_TOK_AMP = 47,
    WF_TOK_EQ = 48,
    WF_TOK_NE = 49,
    WF_TOK_LT = 50,
    WF_TOK_LE = 51,
    WF_TOK_GT = 52,
    WF_TOK_GE = 53,
    WF_TOK_SHL = 54,
    WF_TOK_SHR = 55,
    WF_TOK_PLUS = 56,
    WF_TOK_MINUS = 57,
    WF_TOK_STAR = 58,
    WF_TOK_SLASH = 59,
    WF_TOK_PERCENT = 60,
    WF_TOK_LNOT = 61,
    WF_TOK_DEC = 62,
    WF_TOK_INC = 63,

    WF_TOK_BINOP_FIRST = WF_TOK_ASSIGN,
    WF_TOK_BINOP_LAST = WF_TOK_PERCENT,

    // Canonical keyword tokens (aliases like __restrict/__inline/__const map directly via wf_kw_tok_kind[]).
    WF_TOK_KW_BASE = 64,
    WF_TOK_KW_VOID = 65,
    WF_TOK_KW_FIRST = WF_TOK_KW_VOID,
    WF_TOK_KW_CHAR = 66,
    WF_TOK_KW_SHORT = 67,
    WF_TOK_KW_INT = 68,
    WF_TOK_KW_LONG = 69,
    WF_TOK_KW_UNSIGNED = 70,
    WF_TOK_KW_SIGNED = 71,
    WF_TOK_KW_STRUCT = 72,
    WF_TOK_KW_UNION = 73,
    WF_TOK_KW_ENUM = 74,
    WF_TOK_KW_TYPEDEF = 75,
    WF_TOK_KW_STATIC = 76,
    WF_TOK_KW_EXTERN = 77,
    WF_TOK_KW_CONST = 78,
    WF_TOK_KW_VOLATILE = 79,
    WF_TOK_KW_INLINE = 80,
    WF_TOK_KW_RESTRICT = 81,
    WF_TOK_KW_RETURN = 82,
    WF_TOK_KW_IF = 83,
    WF_TOK_KW_ELSE = 84,
    WF_TOK_KW_WHILE = 85,
    WF_TOK_KW_FOR = 86,
    WF_TOK_KW_DO = 87,
    WF_TOK_KW_BREAK = 88,
    WF_TOK_KW_CONTINUE = 89,
    WF_TOK_KW_SWITCH = 90,
    WF_TOK_KW_CASE = 91,
    WF_TOK_KW_DEFAULT = 92,
    WF_TOK_KW_SIZEOF = 93,
    WF_TOK_KW_GOTO = 94,
    WF_TOK_KW_BOOL = 95,
    WF_TOK_KW_FLOAT = 96,
    WF_TOK_KW_DOUBLE = 97,
    WF_TOK_KW_AUTO = 98,
    WF_TOK_KW_REGISTER = 99,
    WF_TOK_KW_ALIGNOF = 100,
    WF_TOK_KW_GENERIC = 101,
    WF_TOK_KW_STATIC_ASSERT = 102,
    WF_TOK_KW_ATTRIBUTE = 103,
    WF_TOK_KW_EXTENSION = 104,
    WF_TOK_KW_ASM = 105,
    WF_TOK_KW_INT128 = 106,
    WF_TOK_KW_COMPLEX = 107,
    WF_TOK_KW_NORETURN = 108,
    WF_TOK_KW_THREAD_LOCAL = 109,
    WF_TOK_KW_ALIGNAS = 110,
    WF_TOK_KW_TYPEOF = 111,
    WF_TOK_KW_BUILTIN_VA_START = 112,
    WF_TOK_KW_BUILTIN_VA_ARG = 113,
    WF_TOK_KW_BUILTIN_VA_END = 114,
    WF_TOK_KW_BUILTIN_VA_COPY = 115,
    WF_TOK_KW_BUILTIN_OFFSETOF = 116,
    WF_TOK_KW_BUILTIN_CLZLL = 117,
    WF_TOK_KW_BUILTIN_CLZ = 118,
    WF_TOK_KW_BUILTIN_CTZ = 119,
    WF_TOK_KW_BUILTIN_CTZLL = 120,
    WF_TOK_KW_BUILTIN_INFF = 121,
    WF_TOK_KW_BUILTIN_INF = 122,
    WF_TOK_KW_BUILTIN_NANF = 123,
    WF_TOK_KW_BUILTIN_EXPECT = 124,
    WF_TOK_KW_BUILTIN_BSWAP16 = 125,
    WF_TOK_KW_BUILTIN_BSWAP32 = 126,
    WF_TOK_KW_BUILTIN_BSWAP64 = 127,
    WF_TOK_KW_ATOMIC_LOAD_N = 128,
    WF_TOK_KW_ATOMIC_STORE_N = 129,
    WF_TOK_KW_SYNC_SYNCHRONIZE = 130,
    WF_TOK_KW_BUILTIN_FLOOR = 131,
    WF_TOK_KW_BUILTIN_CEIL = 132,
    WF_TOK_KW_ATOMIC_EXCHANGE_N = 133,
    WF_TOK_KW_ATOMIC_CMPXCHG_N = 134,
    WF_TOK_KW_ATOMIC_ADD_FETCH = 135,
    WF_TOK_KW_ATOMIC_SUB_FETCH = 136,
    WF_TOK_KW_ATOMIC_FETCH_ADD = 137,
    WF_TOK_KW_ATOMIC_FETCH_SUB = 138,
    WF_TOK_KW_ATOMIC_FETCH_OR = 139,
    WF_TOK_KW_ATOMIC_FETCH_AND = 140,
    WF_TOK_KW_ATOMIC_FETCH_XOR = 141,
    WF_TOK_KW_LAST = 141,
    WF_TOK_MACRO_IDENT = 142,
    WF_TOK_PP_PARAM = 143,
    WF_TOK_PP_PASTE = 144,
    WF_TOK_PP_STR = 145,
    WF_TOK_PP_PLACEMARKER = 146,
    WF_TOK_PP_EMPTY = 147,
    WF_TOK_PP_NUMBER = 148,
    WF_TOK_PRAGMA_PACK = 149,
    WF_TOK_HASH = 254,
    WF_TOK_OTHER = 255,
};

#define BUSTER_WF_KW_COUNT 93u

// Packed 24-bit WfType (fits inside a single 64-bit WfVal register alongside reg/flags/disp32!):
//   bits [0:1]   size_log2 (0=1B, 1=2B, 2=4B, 3=8B)
//   bit  [2]     is_unsigned
//   bit  [3]     is_float (also preserved on scalar pointers to remember float*/double* pointee!)
//   bits [4:6]   ptr_depth (0..7)
//   bit  [7]     is_struct
//   bits [8:20]  struct_id (if is_struct=1, 13 bits = 1..8191 -> eng->structs[])
//   bits [8:18]  arr_id (if is_struct=0, 11 bits = 1..2047 -> eng->arr_info[])
//   bits [19:20] pointee_log2 (0..3 for scalar pointers when is_struct=0)
//   bit  [21]    is_void
//   bit  [22]    is_array
//   bit  [23]    pointee_unsigned
#define BUSTER_WF_TY_SIZE_MASK 0x03u
#define BUSTER_WF_TY_UNSIGNED 0x04u
#define BUSTER_WF_TY_FLOAT 0x08u
#define BUSTER_WF_TY_PTR_SHIFT 4u
#define BUSTER_WF_TY_PTR_MASK 0x70u
#define BUSTER_WF_TY_STRUCT 0x80u
#define BUSTER_WF_TY_ID_SHIFT 8u
#define BUSTER_WF_TY_ID_MASK 0x0007ff00u
#define BUSTER_WF_TY_SID_MASK 0x001fff00u
#define BUSTER_WF_TY_PELEM_SHIFT 19u
#define BUSTER_WF_TY_VOID (UINT32_C(1) << 21)
#define BUSTER_WF_TY_ARRAY (UINT32_C(1) << 22)
#define BUSTER_WF_TY_PUNSIGNED (UINT32_C(1) << 23)
#define BUSTER_WF_TY_MASK 0x00ffffffu

static inline uint32_t wf_ty_void(void)
{
    return BUSTER_WF_TY_VOID;
}

static inline __attribute__((always_inline)) uint32_t wf_ty_scalar(uint32_t size_log2, bool is_unsigned)
{
    return (size_log2 & 3u) | (is_unsigned ? BUSTER_WF_TY_UNSIGNED : 0u);
}

static inline __attribute__((always_inline)) uint32_t wf_ty_float(bool is_double)
{
    return (is_double ? 3u : 2u) | BUSTER_WF_TY_FLOAT;
}

static inline __attribute__((always_inline)) uint32_t wf_ty_ldouble(void)
{
    return 1u | BUSTER_WF_TY_FLOAT;
}

static inline __attribute__((always_inline)) bool wf_ty_is_ldouble(uint32_t t)
{
    return (t & (BUSTER_WF_TY_FLOAT | BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_STRUCT | 3u)) == (BUSTER_WF_TY_FLOAT | 1u);
}

static inline __attribute__((always_inline)) bool wf_ty_is_float(uint32_t t)
{
    return (t & (BUSTER_WF_TY_FLOAT | BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_STRUCT)) == BUSTER_WF_TY_FLOAT && (t & 3u) >= 2u;
}

static inline __attribute__((always_inline)) bool wf_ty_is_f64(uint32_t t)
{
    return (t & (BUSTER_WF_TY_FLOAT | BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_STRUCT | 3u)) == (BUSTER_WF_TY_FLOAT | 3u);
}

static inline __attribute__((always_inline)) uint32_t wf_ty_bool(void)
{
    return wf_ty_scalar(0u, true) | BUSTER_WF_TY_PUNSIGNED;
}

static inline __attribute__((always_inline)) bool wf_ty_is_bool(uint32_t t)
{
    return (t & (BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PUNSIGNED)) == BUSTER_WF_TY_PUNSIGNED;
}

#define BUSTER_WF_TY_I128 (UINT32_C(1) << 18)
#define BUSTER_WF_TY_BITFIELD (UINT32_C(1) << 20)
#define BUSTER_WF_TY_COMPLEX_ARR BUSTER_WF_TY_VOID

static inline __attribute__((always_inline)) uint32_t wf_ty_i128(bool is_unsigned)
{
    return 3u | (is_unsigned ? BUSTER_WF_TY_UNSIGNED : 0u) | BUSTER_WF_TY_I128;
}

static inline __attribute__((always_inline)) bool wf_ty_is_i128(uint32_t t)
{
    return (t & (BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_BITFIELD | BUSTER_WF_TY_I128)) == BUSTER_WF_TY_I128;
}

static inline __attribute__((always_inline)) bool wf_ty_is_bitfield(uint32_t t)
{
    return (t & (BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_BITFIELD)) == BUSTER_WF_TY_BITFIELD;
}

static inline __attribute__((always_inline)) uint32_t wf_ty_make_bitfield(uint32_t base_ty, uint32_t bit_off, uint32_t bit_width)
{
    const uint32_t bw = bit_width > 0u ? (bit_width - 1u) : 0u;
    return (base_ty & 7u) | ((bit_off & 63u) << 8) | ((bw & 63u) << 14) | BUSTER_WF_TY_BITFIELD;
}

static inline __attribute__((always_inline)) uint32_t wf_ty_bf_off(uint32_t t)
{
    return (t >> 8) & 63u;
}

static inline __attribute__((always_inline)) uint32_t wf_ty_bf_width(uint32_t t)
{
    return ((t >> 14) & 63u) + 1u;
}

static inline __attribute__((always_inline)) uint32_t wf_ty_strip_bitfield(uint32_t t)
{
    return wf_ty_is_bitfield(t) ? (t & 7u) : t;
}

static inline __attribute__((always_inline)) uint32_t wf_ty_arr_id(uint32_t t)
{
    return (t & BUSTER_WF_TY_PTR_MASK) != 0u && (t & BUSTER_WF_TY_STRUCT) == 0u
               ? ((t & BUSTER_WF_TY_ID_MASK) >> BUSTER_WF_TY_ID_SHIFT)
               : 0u;
}

static inline __attribute__((always_inline)) bool wf_ty_is_ptr_i128(uint32_t t)
{
    return ((t & BUSTER_WF_TY_PTR_MASK) >> BUSTER_WF_TY_PTR_SHIFT) == 1u &&
           (t & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_FLOAT)) == BUSTER_WF_TY_FLOAT &&
           ((t >> BUSTER_WF_TY_PELEM_SHIFT) & 3u) == 0u && wf_ty_arr_id(t) == 0u;
}

static inline __attribute__((always_inline)) bool wf_ty_is_fnptr(uint32_t t)
{
    return (t & (BUSTER_WF_TY_VOID | BUSTER_WF_TY_ARRAY)) == BUSTER_WF_TY_VOID &&
           (t & BUSTER_WF_TY_PTR_MASK) != 0u && wf_ty_arr_id(t) == 0u;
}

static inline __attribute__((always_inline)) bool wf_ty_fnptr_ret_is_fnptr(uint32_t t)
{
    return wf_ty_is_fnptr(t) && (t & (BUSTER_WF_TY_FLOAT | BUSTER_WF_TY_PUNSIGNED)) == (BUSTER_WF_TY_FLOAT | BUSTER_WF_TY_PUNSIGNED);
}

static inline __attribute__((always_inline)) uint32_t wf_ty_ptr(uint32_t base, uint32_t pointee_size)
{
    (void)pointee_size;
    if (wf_ty_is_fnptr(base))
    {
        // Encode extra pointer indirection to a fnptr in bits [0:1] (3=direct fnptr, 2=fnptr*, 1=fnptr**, 0=fnptr***)
        // so `T* (*)(...)` (ptr_depth=2, lo=3) NEVER collides with `T (**)(...)` (ptr_depth=1, lo=2)!
        const uint32_t lo = base & 3u;
        return (base & ~3u) | (lo > 0u ? (lo - 1u) : 0u);
    }
    const uint32_t depth = ((base & BUSTER_WF_TY_PTR_MASK) >> BUSTER_WF_TY_PTR_SHIFT) + 1u;
    const uint32_t capped = depth > 7u ? 7u : depth;
    const bool base_i128 = wf_ty_is_i128(base);
    const uint32_t plog = base_i128
                              ? 0u
                              : ((base & BUSTER_WF_TY_PTR_MASK) != 0u ? ((base >> BUSTER_WF_TY_PELEM_SHIFT) & 3u) : (base & 3u));
    const uint32_t punsigned = (base & BUSTER_WF_TY_PTR_MASK) != 0u
                                   ? (base & BUSTER_WF_TY_PUNSIGNED)
                                   : ((base & BUSTER_WF_TY_UNSIGNED) != 0u ? BUSTER_WF_TY_PUNSIGNED : 0u);
    const uint32_t sid_bits = (base & BUSTER_WF_TY_STRUCT) != 0u ? (base & BUSTER_WF_TY_SID_MASK) : 0u;
    const uint32_t pelem_bits = (base & BUSTER_WF_TY_STRUCT) != 0u ? 0u : (plog << BUSTER_WF_TY_PELEM_SHIFT);
    const uint32_t pfloat = base_i128 ? BUSTER_WF_TY_FLOAT : ((base & BUSTER_WF_TY_STRUCT) == 0u ? (base & BUSTER_WF_TY_FLOAT) : 0u);
    return 3u | BUSTER_WF_TY_UNSIGNED | pfloat | (capped << BUSTER_WF_TY_PTR_SHIFT) | (base & BUSTER_WF_TY_STRUCT) |
           sid_bits | pelem_bits | punsigned;
}

static inline __attribute__((always_inline)) uint32_t wf_ty_fnptr(uint32_t ret_ty)
{
    if (wf_ty_is_fnptr(ret_ty))
    {
        return 3u | BUSTER_WF_TY_UNSIGNED | BUSTER_WF_TY_FLOAT | BUSTER_WF_TY_PUNSIGNED | BUSTER_WF_TY_VOID |
               (1u << BUSTER_WF_TY_PTR_SHIFT) | (3u << BUSTER_WF_TY_PELEM_SHIFT);
    }
    return wf_ty_ptr(ret_ty, 0u) | BUSTER_WF_TY_VOID;
}

static inline __attribute__((always_inline)) uint32_t wf_ty_deref(uint32_t t)
{
    if (wf_ty_is_fnptr(t) && (t & 3u) < 3u)
    {
        return (t & ~3u) | ((t & 3u) + 1u);
    }
    const uint32_t depth = (t & BUSTER_WF_TY_PTR_MASK) >> BUSTER_WF_TY_PTR_SHIFT;
    uint32_t out = wf_ty_scalar(2u, false);
    if (depth > 1u)
    {
        out = (t & ~(BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_ARRAY)) | ((depth - 1u) << BUSTER_WF_TY_PTR_SHIFT);
    }
    else if (depth == 1u)
    {
        if ((t & BUSTER_WF_TY_STRUCT) != 0u)
        {
            out = (t & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_SID_MASK));
        }
        else
        {
            const uint32_t plog = (t >> BUSTER_WF_TY_PELEM_SHIFT) & 3u;
            const bool puns = (t & BUSTER_WF_TY_PUNSIGNED) != 0u;
            if ((t & BUSTER_WF_TY_FLOAT) != 0u && plog == 0u) out = wf_ty_i128(puns);
            else out = wf_ty_scalar(plog, puns) | (t & BUSTER_WF_TY_FLOAT);
        }
    }
    return out;
}

static inline __attribute__((always_inline)) uint32_t wf_ty_size_log2(uint32_t t)
{
    return (t & BUSTER_WF_TY_PTR_MASK) != 0u ? 3u : (t & 3u);
}

static inline __attribute__((always_inline)) uint32_t wf_ty_common(uint32_t a, uint32_t b)
{
    uint32_t out = a;
    if ((a & BUSTER_WF_TY_PTR_MASK) != 0u)
    {
        out = a;
    }
    else if ((b & BUSTER_WF_TY_PTR_MASK) != 0u)
    {
        out = b;
    }
    else if (wf_ty_is_ldouble(a) || wf_ty_is_ldouble(b))
    {
        out = wf_ty_ldouble();
    }
    else if (((a | b) & BUSTER_WF_TY_FLOAT) != 0u)
    {
        const bool is_d = wf_ty_is_f64(a) || wf_ty_is_f64(b);
        out = wf_ty_float(is_d);
    }
    else if (wf_ty_is_i128(a) || wf_ty_is_i128(b))
    {
        const bool uns = (wf_ty_is_i128(a) && (a & BUSTER_WF_TY_UNSIGNED) != 0u) ||
                         (wf_ty_is_i128(b) && (b & BUSTER_WF_TY_UNSIGNED) != 0u);
        out = wf_ty_i128(uns);
    }
    else
    {
        const uint32_t sa = a & 3u;
        const uint32_t sb = b & 3u;
        const uint32_t s = (sa > sb ? sa : sb);
        const uint32_t promo = s < 2u ? 2u : s;
        const bool uns = (promo == sa && (a & BUSTER_WF_TY_UNSIGNED) != 0u) ||
                         (promo == sb && (b & BUSTER_WF_TY_UNSIGNED) != 0u);
        out = wf_ty_scalar(promo, uns);
    }
    return out;
}

// Single-register 64-bit WfVal:
//   bits [0:3]   reg (0..15)
//   bit  [4]     WF_VAL_LVAL
//   bit  [5]     WF_VAL_IMM
//   bit  [6]     WF_VAL_STACK
//   bit  [7]     WF_VAL_FAST_LOCAL (set on pre-packed local reg/stack/enum WfBind entries -> 1-load ident!)
//   bits [8:31]  24-bit WfType
//   bits [32:63] int32_t disp / imm32
typedef uint64_t WfVal;
#define BUSTER_WF_VAL_LVAL UINT64_C(0x10)
#define BUSTER_WF_VAL_IMM UINT64_C(0x20)
#define BUSTER_WF_VAL_STACK UINT64_C(0x40)
#define BUSTER_WF_VAL_FAST_LOCAL UINT64_C(0x80)

static inline __attribute__((always_inline)) WfVal wf_val_pack(uint8_t reg, uint32_t flags, uint32_t type, int32_t disp)
{
    return ((uint64_t)(reg & 15u)) | ((uint64_t)(flags & 0xf0u)) |
           ((uint64_t)(type & BUSTER_WF_TY_MASK) << 8) | ((uint64_t)(uint32_t)disp << 32);
}

static inline __attribute__((always_inline)) uint8_t wf_val_reg(WfVal v) { return (uint8_t)(v & 15u); }
static inline __attribute__((always_inline)) bool wf_val_is_lval(WfVal v) { return (v & BUSTER_WF_VAL_LVAL) != 0u; }
static inline __attribute__((always_inline)) bool wf_val_is_imm(WfVal v) { return (v & BUSTER_WF_VAL_IMM) != 0u; }
static inline __attribute__((always_inline)) bool wf_val_is_stack(WfVal v) { return (v & BUSTER_WF_VAL_STACK) != 0u; }
static inline uint32_t wf_val_type(WfVal v) { return (uint32_t)((v >> 8) & BUSTER_WF_TY_MASK); }
static inline __attribute__((always_inline)) uint32_t wf_val_struct_id(WfVal v)
{
    return (uint32_t)(v >> (8u + BUSTER_WF_TY_ID_SHIFT)) & 0x1fffu;
}
static inline int32_t wf_val_disp(WfVal v) { return (int32_t)(v >> 32); }

// x86-64 physical registers (SysV ABI). Notice r12 (12, &7==4) is never allocated as a base register
// so [reg + disp32] never needs a SIB byte!
enum WfReg
{
    WF_REG_RAX = 0,
    WF_REG_RCX = 1,
    WF_REG_RDX = 2,
    WF_REG_RBX = 3,
    WF_REG_RSP = 4,
    WF_REG_RBP = 5,
    WF_REG_RSI = 6,
    WF_REG_RDI = 7,
    WF_REG_R8 = 8,
    WF_REG_R9 = 9,
    WF_REG_R10 = 10,
    WF_REG_R11 = 11,
    WF_REG_R12 = 12,
    WF_REG_R13 = 13,
    WF_REG_R14 = 14,
    WF_REG_R15 = 15,
};

// x86 condition codes (low 4 bits of 0x80+cc / 0x90+cc).
enum WfCond
{
    WF_CC_E = 0x4,
    WF_CC_NE = 0x5,
    WF_CC_B = 0x2,
    WF_CC_AE = 0x3,
    WF_CC_BE = 0x6,
    WF_CC_A = 0x7,
    WF_CC_L = 0xC,
    WF_CC_GE = 0xD,
    WF_CC_LE = 0xE,
    WF_CC_G = 0xF,
};

// Fixed-width MicroOp opcodes (every single opcode encodes to 0..8 bytes deterministically!).
enum WfMopOp
{
    WF_MOP_NOP = 0,
    WF_MOP_LABEL = 1,
    WF_MOP_RET = 2,
    WF_MOP_LEAVE_RET = 3,
    WF_MOP_PUSH_R = 4,
    WF_MOP_POP_R = 5,
    WF_MOP_MOV_RR = 6,
    WF_MOP_ADD_RR = 7,
    WF_MOP_SUB_RR = 8,
    WF_MOP_AND_RR = 9,
    WF_MOP_OR_RR = 10,
    WF_MOP_XOR_RR = 11,
    WF_MOP_CMP_RR = 12,
    WF_MOP_TEST_RR = 13,
    WF_MOP_IMUL_RR = 14,
    WF_MOP_NEG_R = 15,
    WF_MOP_NOT_R = 16,
    WF_MOP_SHL_CL = 17,
    WF_MOP_SHR_CL = 18,
    WF_MOP_SAR_CL = 19,
    WF_MOP_SHL_RI = 20,
    WF_MOP_SHR_RI = 21,
    WF_MOP_SAR_RI = 22,
    WF_MOP_MOV_RI32 = 23,
    WF_MOP_ADD_RI = 24,
    WF_MOP_SUB_RI = 25,
    WF_MOP_AND_RI = 26,
    WF_MOP_OR_RI = 27,
    WF_MOP_XOR_RI = 28,
    WF_MOP_CMP_RI = 29,
    WF_MOP_LOAD_DISP = 30,
    WF_MOP_LOAD_DISP8U = 31,
    WF_MOP_LOAD_DISP8S = 32,
    WF_MOP_LOAD_DISP16U = 33,
    WF_MOP_LOAD_DISP16S = 34,
    WF_MOP_LOAD_DISP32S = 35,
    WF_MOP_STORE_DISP = 36,
    WF_MOP_STORE_DISP8 = 37,
    WF_MOP_STORE_DISP16 = 38,
    WF_MOP_LEA_DISP = 39,
    WF_MOP_LEA_RIP = 40,
    WF_MOP_LOAD_RIP = 41,
    WF_MOP_STORE_RIP = 42,
    WF_MOP_ADD_MEM = 43,
    WF_MOP_SUB_MEM = 44,
    WF_MOP_AND_MEM = 45,
    WF_MOP_OR_MEM = 46,
    WF_MOP_XOR_MEM = 47,
    WF_MOP_CMP_MEM = 48,
    WF_MOP_CDQ_IDIV = 49,
    WF_MOP_XOR_DIV = 50,
    WF_MOP_SETCC = 51,
    WF_MOP_JCC_REL32 = 52,
    WF_MOP_JMP_REL32 = 53,
    WF_MOP_CALL_REL32 = 54,
    WF_MOP_CALL_REG = 55,
    WF_MOP_MOVSXD_RR = 56,
    WF_MOP_LEA_SIB = 57,
    WF_MOP_ADD_MI8 = 58,
    WF_MOP_MOVZX8_RR = 59,
    WF_MOP_MOVSX8_RR = 60,
    WF_MOP_MOVZX16_RR = 61,
    WF_MOP_MOVSX16_RR = 62,
    WF_MOP_IMUL_RI = 63,
    WF_MOP_COUNT = 64,
};

#define BUSTER_WF_MOP_FLAG_RELOC 1u
#define BUSTER_WF_MOP_FLAG_BRANCH 2u
#define BUSTER_WF_MOP_FLAG_LABEL 4u
#define BUSTER_WF_MOP_FLAG_RAW 8u

static inline uint64_t wf_mop_pack(uint32_t op, uint32_t size_log2, uint32_t dst, uint32_t src, uint32_t aux, uint32_t flags, int32_t imm32)
{
    const uint32_t lo = (op & 0x3fu) | ((size_log2 & 3u) << 6) | ((dst & 0xfu) << 8) | ((src & 0xfu) << 12) |
                        ((aux & 0xfu) << 16) | ((flags & 0xfu) << 20);
    return (uint64_t)lo | ((uint64_t)(uint32_t)imm32 << 32);
}

// Single huge-page-backed contiguous slab (PROT_NONE + mprotect RW for tests/arena/resources.c compliance).
typedef struct WfSlab WfSlab;
struct WfSlab
{
    uint8_t* base;
    uint64_t size;
    uint64_t used;
    uint64_t persistent_end;
};

static inline bool wf_slab_init_ex(WfSlab* slab, uint64_t bytes, bool use_hugepages)
{
    const uint64_t align_unit = use_hugepages ? BUSTER_WF_HUGE_PAGE : UINT64_C(4096);
    const uint64_t rounded = (bytes + align_unit - 1u) & ~(align_unit - 1u);
    const uint64_t map_sz = rounded + (use_hugepages ? BUSTER_WF_HUGE_PAGE : UINT64_C(0));
    void* const raw = mmap(NULL, map_sz, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    bool ok = raw != MAP_FAILED;
    if (ok)
    {
        const uintptr_t aligned = use_hugepages
                                      ? (((uintptr_t)raw + BUSTER_WF_HUGE_PAGE - 1u) & ~(uintptr_t)(BUSTER_WF_HUGE_PAGE - 1u))
                                      : (uintptr_t)raw;
        (void)madvise((void*)aligned, rounded, use_hugepages ? MADV_HUGEPAGE : MADV_NOHUGEPAGE);
        slab->base = (uint8_t*)raw;
        slab->size = map_sz;
        slab->used = (uint64_t)(aligned - (uintptr_t)raw);
        slab->persistent_end = slab->used;
    }
    else
    {
        slab->base = NULL;
        slab->size = 0;
        slab->used = 0;
        slab->persistent_end = 0;
    }
    return ok;
}

static inline bool wf_slab_init(WfSlab* slab, uint64_t bytes)
{
    return wf_slab_init_ex(slab, bytes, true);
}

static inline void* wf_slab_alloc(WfSlab* slab, uint64_t bytes, uint64_t align)
{
    const uintptr_t mask = (uintptr_t)(align - 1u);
    void* result = NULL;
    if (slab->base != NULL)
    {
        const uintptr_t cur = (uintptr_t)slab->base + (uintptr_t)slab->used;
        const uintptr_t aligned = (cur + mask) & ~mask;
        const uint64_t start = (uint64_t)(aligned - (uintptr_t)slab->base);
        if (start >= slab->used && start <= slab->size && bytes <= slab->size - start)
        {
            result = (void*)aligned;
            slab->used = start + bytes;
        }
    }
    return result;
}

static inline void wf_slab_destroy(WfSlab* slab)
{
    if (slab->base != NULL)
    {
        (void)munmap(slab->base, slab->size);
    }
    slab->base = NULL;
    slab->size = 0;
    slab->used = 0;
    slab->persistent_end = 0;
}

// Tier-0 L1D/L2 direct-mapped <=8B pre-baked SoA table:
//   t0[0 .. T0_SIZE-1]                    = uint64_t key8 (32 KB, empty = 0)
//   ((uint32_t*)(t0 + T0_SIZE))[0..SIZE-1]= uint32_t dk32 (16 KB, (data << 8) | kind) -> 48 KB fits 100% in Zen 5 L1D!
// Direct SIB *8 indexing on both halves eliminates shl $4 and base-pointer add per ident!

// Tier-1 2-way set-associative <=24B pre-baked cache-line set (2 * 32 B = 64 B = 1 Zen 5 cache line!).
typedef struct WfT1Entry WfT1Entry;
struct WfT1Entry
{
    uint64_t k0;
    uint64_t k1;
    uint64_t k2;
    uint32_t data;
    uint8_t kind;
    uint8_t pad;
    uint16_t gen;
} __attribute__((aligned(32)));
_Static_assert(sizeof(WfT1Entry) == 32u, "WfT1Entry must be 32 bytes");

typedef struct WfT1Set WfT1Set;
struct WfT1Set
{
    WfT1Entry w[2];
} __attribute__((aligned(64)));
_Static_assert(sizeof(WfT1Set) == 64u, "WfT1Set must be 64 bytes");

// Tier-1 Long: 25..56B direct-mapped pre-baked cache-line entry (64 B = 1 Zen 5 cache line, 1 ZMM compare!).
#ifndef BUSTER_WF_T1L_SIZE
#define BUSTER_WF_T1L_SIZE 2048u
#endif
#define BUSTER_WF_T1L_MASK (BUSTER_WF_T1L_SIZE - 1u)
typedef struct WfT1LongEntry WfT1LongEntry;
struct WfT1LongEntry
{
    uint8_t key[56];
    uint32_t data;
    uint8_t kind;
    uint8_t pad;
    uint16_t gen;
} __attribute__((aligned(64)));
_Static_assert(sizeof(WfT1LongEntry) == 64u, "WfT1LongEntry must be 64 bytes");

// L2 1 MB 8-way AVX2 identifier slot cache line (exactly 64 bytes: 20-bit id + 12-bit len in id_len[8]!).
typedef struct WfL2Set WfL2Set;
struct WfL2Set
{
    uint32_t hash[8];
    uint32_t id_len[8];
} __attribute__((aligned(64)));
_Static_assert(sizeof(WfL2Set) == 64u, "WfL2Set must be one 64B cache line");
_Static_assert(BUSTER_WF_MAX_IDENTS <= 524288u, "ident_id must fit in 19 bits for WfMemberCache full_key");

// 16 KB L1D direct-mapped struct-member cache entry (16 bytes; pre-baked WfVal -> 1 load + 1 OR!).
typedef struct WfMemberCache WfMemberCache;
struct WfMemberCache
{
    uint32_t full_key;
    uint32_t pad;
    WfVal packed_val;
} __attribute__((aligned(16)));
_Static_assert(sizeof(WfMemberCache) == 16u, "WfMemberCache must be 16 bytes");

// 64 KB 4-way flat global struct-member cache line (full_key = (sid<<16)|fid is unique; 1 SSE compare!).
typedef struct WfMemberSet WfMemberSet;
struct WfMemberSet
{
    uint32_t full_key[4];
    uint32_t byte_off[4];
    uint32_t field_type[4];
    uint32_t pad[4];
} __attribute__((aligned(64)));
_Static_assert(sizeof(WfMemberSet) == 64u, "WfMemberSet must be one 64B cache line");

// Pre-packed 64-bit binding entry (indexed by ident_id; 8 bytes):
//   bit 7 == 1 (BUSTER_WF_VAL_FAST_LOCAL): directly usable WfVal (local reg, local stack, or enum imm)!
//   bit 7 == 0: non-local symbol (bits [0:3]=WfSymKind, bits [8:31]=WfType).
enum WfSymKind
{
    WF_SYM_NONE = 0,
    WF_SYM_LOCAL_REG = 1,
    WF_SYM_LOCAL_STACK = 2,
    WF_SYM_GLOBAL_DATA = 3,
    WF_SYM_GLOBAL_RODATA = 4,
    WF_SYM_GLOBAL_BSS = 5,
    WF_SYM_FUNC = 6,
    WF_SYM_TYPEDEF = 7,
    WF_SYM_ENUM_CONST = 8,
    WF_SYM_TLS = 9,
};

typedef uint64_t WfBind;

static inline WfBind wf_bind_local_reg(uint8_t reg, uint32_t type)
{
    return wf_val_pack(reg, BUSTER_WF_VAL_FAST_LOCAL, type, 0);
}

static inline WfBind wf_bind_local_stack(int32_t slot, uint32_t type)
{
    return wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_FAST_LOCAL | BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, type, slot);
}

static inline WfBind wf_bind_sym(uint8_t kind, uint32_t type)
{
    return ((uint64_t)(kind & 0xfu)) | ((uint64_t)(type & BUSTER_WF_TY_MASK) << 8);
}

static inline WfBind wf_bind_func(uint32_t ret_type, uint32_t sig_idx, bool needs_full, uint32_t p64_mask)
{
    return ((uint64_t)WF_SYM_FUNC) | ((uint64_t)(ret_type & BUSTER_WF_TY_MASK) << 8) |
           ((uint64_t)(needs_full ? 1u : 0u) << 32) | ((uint64_t)(sig_idx & 0xffffu) << 33) |
           ((uint64_t)(p64_mask & 0x3fu) << 49);
}

static inline uint32_t wf_bind_fn_sig(WfBind b)
{
    return (uint32_t)((b >> 33) & 0xffffu);
}

static inline uint32_t wf_bind_fn_p64_mask(WfBind b)
{
    return (uint32_t)((b >> 49) & 0x3fu);
}

static inline bool wf_bind_is_fast(WfBind b) { return (b & BUSTER_WF_VAL_FAST_LOCAL) != 0u; }
static inline bool wf_bind_is_local_reg(WfBind b)
{
    return (b & (BUSTER_WF_VAL_FAST_LOCAL | BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_IMM)) == BUSTER_WF_VAL_FAST_LOCAL;
}
static inline bool wf_bind_is_local_stack(WfBind b)
{
    return (b & (BUSTER_WF_VAL_FAST_LOCAL | BUSTER_WF_VAL_STACK)) == (BUSTER_WF_VAL_FAST_LOCAL | BUSTER_WF_VAL_STACK);
}
static inline uint32_t wf_bind_sym_kind(WfBind b) { return (uint32_t)(b & 0x8fu); }

typedef struct WfUndo WfUndo;
struct WfUndo
{
    uint32_t ident_id;
    WfBind prev;
};

typedef struct WfObjSym WfObjSym;
struct WfObjSym
{
    uint32_t name_off;
    uint32_t value;
    uint32_t size;
    uint16_t shndx;
    uint8_t bind;
    uint8_t type;
};

typedef struct WfObjReloc WfObjReloc;
struct WfObjReloc
{
    uint32_t offset;
    uint32_t sym_idx;
    int32_t addend;
    uint32_t type;
};

typedef struct WfBranchPatch WfBranchPatch;
struct WfBranchPatch
{
    uint32_t text_off;
    uint32_t label_id;
};

typedef struct WfFnSymFixup WfFnSymFixup;
struct WfFnSymFixup
{
    uint32_t sym_idx;
    uint32_t start_lbl;
    uint32_t end_lbl;
};

typedef struct WfStructInfo WfStructInfo;
struct WfStructInfo
{
    uint32_t size;
    uint32_t align;
    uint32_t first_field;
    uint32_t last_field;
    uint32_t vec_elem_ty;
    bool complete;
    bool is_vector;
};

enum WfMacroKind
{
    WF_MAC_NONE = 0,
    WF_MAC_EMPTY = 1,
    WF_MAC_SINGLE = 2,
    WF_MAC_OBJECT = 3,
    WF_MAC_FUNC = 4,
    WF_MAC_DYNAMIC = 5,
    WF_MAC_LAZY = 6,
};

#define BUSTER_WF_MAC_VARIADIC 0x01u
#define BUSTER_WF_MAC_GNU_VA 0x02u
#define BUSTER_WF_MAC_HAS_PASTE 0x04u
#define BUSTER_WF_MAC_HAS_INT 0x08u
#define BUSTER_WF_MAC_USES_PARAMS 0x10u
#define BUSTER_WF_MAC_ALWAYS_PLAIN 0x20u

#define BUSTER_WF_PP_SPACE 0x01u
#define BUSTER_WF_PP_NO_EXPAND 0x02u
#define BUSTER_WF_PP_PARAM_STR 0x04u
#define BUSTER_WF_PP_PARAM_RAW 0x08u

#define BUSTER_WF_MAX_INC_DEPTH 64u
#define BUSTER_WF_MAX_HDR_CACHE 1024u
#define BUSTER_WF_MAX_VFS_HDRS 8192u
#define BUSTER_WF_VFS_HT_SIZE 16384u
#define BUSTER_WF_MAX_PUSH_MACROS 128u
#define BUSTER_WF_MAX_INC_DIRS 64u
#define BUSTER_WF_MAX_CLI_DEFS 256u
#define BUSTER_WF_VFS_ARENA_BASE (UINT32_C(96) << 20)
#define BUSTER_WF_SRC_ARENA_BYTES (UINT64_C(192) << 20)

typedef struct WfVfsEntry WfVfsEntry;
struct WfVfsEntry
{
    uint64_t dev;
    uint64_t ino;
    uint32_t src_start;
    uint32_t src_end;
    uint32_t path_off;
    uint32_t path_len;
    uint32_t req_off;
    uint32_t req_hash;
    uint32_t cur_dir_off;
    uint32_t cur_dir_hash;
    uint32_t dir_idx;
    uint16_t req_len;
    uint16_t cur_dir_len;
    bool req_angled;
    bool guard_checked;
    uint16_t guard_len;
    uint32_t guard_off;
};

typedef struct WfMacro WfMacro;
struct WfMacro
{
    uint32_t ident_id;
    uint8_t mac_kind;
    uint8_t single_kind;
    uint8_t flags;
    uint8_t dyn_kind;
    uint32_t single_data;
    uint8_t single_len;
    uint8_t cached_mode;
    uint16_t param_count;
    uint32_t param_start;
    uint32_t tok_start;
    uint32_t tok_count;
    int64_t const_int_val;
    uint32_t cached_gen;
    uint16_t cached_need;
    uint8_t cached_has_flt;
    uint8_t cached_pad;
};

#define BUSTER_WF_CF_FLT 1u
#define BUSTER_WF_CF_DYN 2u
#define BUSTER_WF_CF_PASTE 4u

typedef struct WfPpTok WfPpTok;
struct WfPpTok
{
    uint8_t kind;
    uint8_t len;
    uint8_t flags;
    uint8_t hs_len;
    uint32_t data;
    uint32_t src_off;
    uint32_t hs_off;
};

typedef struct WfIncFrame WfIncFrame;
struct WfIncFrame
{
    uint32_t src_start;
    uint32_t src_end;
    uint32_t saved_pos;
    uint32_t line_off;
    int32_t line_num;
    uint32_t dir_idx;
    uint32_t file_path_off;
    uint32_t file_path_len;
    uint32_t virt_file_off;
    uint32_t virt_file_len;
    uint32_t quoted_file_off;
    uint32_t quoted_file_len;
    uint32_t quoted_file_virt_off;
    uint32_t quoted_file_virt_len;
    uint32_t if_depth_base;
    int32_t hdr_idx;
};

typedef struct WfHdrCacheEntry WfHdrCacheEntry;
struct WfHdrCacheEntry
{
    uint64_t dev;
    uint64_t ino;
    uint32_t src_start;
    uint32_t src_end;
    uint32_t path_off;
    uint32_t path_len;
    uint32_t req_off;
    uint32_t req_hash;
    uint16_t req_len;
    bool req_angled;
    bool pragma_once;
    bool guard_checked;
    int16_t vfs_idx;
    uint32_t dir_idx;
    uint32_t guard_id;
};

typedef struct WfMacroSaved WfMacroSaved;
struct WfMacroSaved
{
    uint32_t ident_id;
    bool was_defined;
    WfMacro saved;
};

// 32,768-token L2-resident SoA tile with precomputed Stage 3 structural bitmasks (O(1) tzcnt scans!).
#define BUSTER_WF_TILE_WORDS (BUSTER_WF_TILE_MAX / 64u)
typedef struct WfTile WfTile;
struct WfTile
{
    uint32_t count;
    bool saw_char;
    bool saw_float;
    uint8_t kind[BUSTER_WF_TILE_MAX + BUSTER_WF_TILE_PAD] __attribute__((aligned(64)));
    uint8_t tok_len[BUSTER_WF_TILE_MAX + BUSTER_WF_TILE_PAD] __attribute__((aligned(64)));
    uint8_t brace_depth[BUSTER_WF_TILE_MAX + BUSTER_WF_TILE_PAD] __attribute__((aligned(64)));
    uint8_t paren_depth[BUSTER_WF_TILE_MAX + BUSTER_WF_TILE_PAD] __attribute__((aligned(64)));
    uint32_t data[BUSTER_WF_TILE_MAX + BUSTER_WF_TILE_PAD] __attribute__((aligned(64)));
    uint64_t semi_mask[BUSTER_WF_TILE_WORDS + 1u] __attribute__((aligned(64)));
    uint64_t rbrace_b0_mask[BUSTER_WF_TILE_WORDS + 1u] __attribute__((aligned(64)));
    uint64_t top_end_mask[BUSTER_WF_TILE_WORDS + 1u] __attribute__((aligned(64)));
    uint64_t amp_mask[BUSTER_WF_TILE_WORDS + 1u] __attribute__((aligned(64)));
    uint64_t comma_mask[BUSTER_WF_TILE_WORDS + 1u] __attribute__((aligned(64)));
    uint64_t rparen_mask[BUSTER_WF_TILE_WORDS + 1u] __attribute__((aligned(64)));
#ifndef BUSTER_WF_INTERN_BLK
#define BUSTER_WF_INTERN_BLK 2048u
#endif
#define BUSTER_WF_INTERN_ACC (BUSTER_WF_INTERN_BLK * 2u)
    uint16_t intern_short_idxs[BUSTER_WF_INTERN_BLK + 128u] __attribute__((aligned(64)));
    uint16_t intern_long_idxs[BUSTER_WF_INTERN_ACC + 128u] __attribute__((aligned(64)));
    uint16_t intern_xlong_idxs[BUSTER_WF_INTERN_ACC + 128u] __attribute__((aligned(64)));
    uint16_t intern_int1_idxs[BUSTER_WF_INTERN_BLK + 128u] __attribute__((aligned(64)));
    uint16_t intern_int2_idxs[BUSTER_WF_INTERN_BLK + 128u] __attribute__((aligned(64)));
    uint16_t intern_int3_idxs[BUSTER_WF_INTERN_BLK + 128u] __attribute__((aligned(64)));
    uint16_t intern_int4p_idxs[BUSTER_WF_INTERN_BLK + 128u] __attribute__((aligned(64)));
#ifndef BUSTER_WF_T1_BATCH
#define BUSTER_WF_T1_BATCH 128u
#endif
    __m256i intern_m_key[BUSTER_WF_T1_BATCH] __attribute__((aligned(64)));
    uint64_t intern_m_h64[272] __attribute__((aligned(64)));
    uint32_t intern_m_s1[272] __attribute__((aligned(64)));
    uint32_t intern_batch_off[BUSTER_WF_T1_BATCH] __attribute__((aligned(64)));
    uint32_t intern_l2_off[272] __attribute__((aligned(64)));
    uint32_t intern_l2_hash[272] __attribute__((aligned(64)));
    uint16_t intern_l2_idx[272] __attribute__((aligned(64)));
    uint16_t intern_t0_idx[272] __attribute__((aligned(64)));
    uint8_t intern_l2_j[BUSTER_WF_T1_BATCH + 4u] __attribute__((aligned(64)));
    bool has_amp;
    uint32_t dyn_line_count;
    uint32_t dyn_line_idx[512];
    uint32_t dyn_line_off[512];
};

typedef struct WfTimings WfTimings;
struct WfTimings
{
    uint64_t io_read_ns;
    uint64_t lex_ns;
    uint64_t intern_ns;
    uint64_t pp_ns;
    uint64_t struct_ns;
    uint64_t lower_ns;
    uint64_t encode_ns;
    uint64_t elf_write_ns;
    uint64_t total_tokens;
    uint64_t total_idents;
    uint64_t t0_hits;
    uint64_t l1_hits;
    uint64_t l2_hits;
    uint64_t total_mops;
    uint64_t total_text_bytes;
    uint64_t total_funcs;
};

typedef struct WfCtrlFrame WfCtrlFrame;
struct WfCtrlFrame
{
    uint32_t step_start;
    uint32_t step_end;
    uint16_t lbl_head;
    uint16_t lbl_end;
    uint16_t undo_mark;
    uint8_t kind;
    uint8_t target_bdepth;
};
_Static_assert(sizeof(WfCtrlFrame) == 16u, "WfCtrlFrame must stay 16 bytes for 128-bit store");
_Static_assert(BUSTER_WF_MAX_LABELS <= 65535u, "label_id must fit in uint16_t");

#define BUSTER_WF_MAX_GOTO_LABELS 512u
#define BUSTER_WF_MAX_LABEL_DATA_FIXUPS 1024u

typedef struct WfGotoLabel WfGotoLabel;
struct WfGotoLabel
{
    uint32_t ident_id;
    uint32_t label_id;
};

typedef struct WfLabelDataFixup WfLabelDataFixup;
struct WfLabelDataFixup
{
    uint32_t data_reloc_idx;
    uint32_t label_id;
};

#define BUSTER_WF_MAX_SYM_ALIASES 256u
typedef struct WfSymAlias WfSymAlias;
struct WfSymAlias
{
    uint32_t alias_id;
    uint32_t target_id;
    uint8_t bind;
};

typedef struct WfSwitchCase WfSwitchCase;
struct WfSwitchCase
{
    int64_t val;
    uint32_t label_id;
};

typedef struct WfSwitchFrame WfSwitchFrame;
struct WfSwitchFrame
{
    uint32_t case_start;
    uint32_t dispatch_lbl;
    uint32_t default_lbl;
    uint32_t end_lbl;
    int32_t sw_slot;
    uint32_t cond_ty;
};

typedef struct WfStructField WfStructField;
struct WfStructField
{
    uint32_t field_id;
    uint32_t byte_off;
    uint32_t field_type;
    uint32_t next_field;
    uint32_t bf_meta; // bits [0:7]=bit_off, bits [8:15]=bit_width (0=not bitfield)
};

typedef struct WfArrayInfo WfArrayInfo;
struct WfArrayInfo
{
    uint32_t total_bytes;
    uint32_t elem_stride;
    uint32_t elem_type;
    uint32_t elem_count;
};

#define BUSTER_WF_MAX_FN_SIGS 16384u
typedef struct WfFnSig WfFnSig;
struct WfFnSig
{
    uint32_t param_types[BUSTER_WF_MAX_PARAMS];
    uint8_t nparams;
    bool is_variadic;
};

typedef struct WfInitFrame WfInitFrame;
struct WfInitFrame
{
    uint32_t ty;
    int32_t base_off;
    uint32_t cur_fi;
    uint32_t idx;
    uint32_t count;
    uint32_t stride;
    uint32_t elem_ty;
    uint8_t trailing_rparen;
    bool is_struct;
    bool is_array;
    bool has_brace;
};

typedef struct WfStreamInit WfStreamInit;
struct WfStreamInit
{
    bool active;
    bool root_unbounded;
    bool unsized_brace;
    uint8_t sbind;
    uint32_t cur_name;
    uint32_t gty;
    uint32_t elem_ty;
    uint32_t data_off;
    uint32_t written;
    uint32_t min_sz;
    uint32_t sp;
    WfInitFrame st[16];
};

typedef struct WfExprFrame WfExprFrame;
struct WfExprFrame
{
    WfVal vstack[32];
    uint32_t ostack[32];
    uint32_t cast_tys[16];
} __attribute__((aligned(64)));

// Whole-compiler persistent state (all large buffers live in WfSlab; hot ring stays in L1D).
typedef struct WfEngine WfEngine;
struct WfEngine
{
    // 64-byte L1D hot header (offset 0..63 -> 0-byte / 1-byte disp8 addressing across ALL hot kernels!)
    uint32_t mop_count;
    uint32_t expr_depth;
    WfTile* tile;
    WfBind* binds;
    WfMemberCache* member_l1;
    uint8_t* src;
    uint32_t label_count;
    uint32_t undo_count;
    uint8_t fn_next_callee;
    uint8_t fn_used_callee;
    uint8_t fn_nat;
    uint8_t fn_pad0;
    int32_t fn_next_slot;
    uint64_t* t0;

    // Pinned 16 KB L1D SoA MicroOp ring starting at offset +0x40 (1-byte disp8!) + L1D expr/control frames
    uint32_t mop_lo[BUSTER_WF_MOP_RING_CAP + 16u] __attribute__((aligned(64)));
    uint32_t mop_hi[BUSTER_WF_MOP_RING_CAP + 16u] __attribute__((aligned(64)));
#define BUSTER_WF_MAX_EXPR_DEPTH 32u
    WfExprFrame expr_frames[BUSTER_WF_MAX_EXPR_DEPTH] __attribute__((aligned(64)));
    uint32_t addr_taken_ids[64];
    uint32_t param_ids[6];
    uint32_t param_types[6];
    uint32_t fn_body_end;
    uint32_t fn_ret_type;
    uint32_t fn_epilogue_label;
    uint32_t flush_gen;
    uint32_t text_used;
    uint32_t main_ident_id;
    WfCtrlFrame ctrl[BUSTER_WF_MAX_CONTROL];

    // Per-tile branch/label/function-symbol tables (allocated in demand-paged slab to shrink cold WfEngine footprint!)
    uint32_t* label_off;
    WfBranchPatch* patches;
    uint32_t patch_count;
    WfFnSymFixup fn_fixups[BUSTER_WF_MAX_FN_FIXUPS];
    uint32_t fn_fixup_count;
    WfUndo undo[BUSTER_WF_MAX_UNDO];

    // Cold per-function ctrl/goto/switch/variadic/sret state (after undo[] so hot offsets stay unchanged!)
    uint32_t ctrl_cont_lbl[BUSTER_WF_MAX_CONTROL];
    WfGotoLabel goto_labels[BUSTER_WF_MAX_GOTO_LABELS];
    uint32_t goto_label_count;
    WfLabelDataFixup label_data_fixups[BUSTER_WF_MAX_LABEL_DATA_FIXUPS];
    uint32_t label_data_fixup_count;
    WfSymAlias sym_aliases[BUSTER_WF_MAX_SYM_ALIASES];
    uint32_t sym_alias_count;
    uint32_t decl_alias_target_id;
    uint32_t decl_vec_size;
    uint32_t decl_attr_align;
    bool decl_is_weak;
    bool decl_is_inline;
    bool decl_is_gnu_inline;
    bool emitting_deferred;
    WfSwitchCase* switch_cases;
    uint32_t switch_case_count;
    WfSwitchFrame switch_stack[16];
    uint32_t switch_depth;
    uint32_t param_ids_ext[BUSTER_WF_MAX_PARAMS];
    uint32_t param_types_ext[BUSTER_WF_MAX_PARAMS];
    bool fn_is_variadic;
    bool fn_is_main;
    uint8_t fn_n_gp_params;
    uint8_t fn_n_fp_params;
    uint8_t fn_n_stack_params;
    int32_t fn_va_save_slot;
    int32_t fn_sret_slot;
    uint32_t fn_sret_size;
    uint32_t last_bf_meta; // Sideband bitfield meta for most recent struct member lookup (0 = normal field)
    uint32_t va_list_type;

    // Persistent L2 tables & source cursors
    WfSlab hot_slab;
    WfSlab slab;
    uint64_t src_len;
    uint64_t src_mapped_len;
    uint64_t lex_pos;
    WfT1Entry* t1;
    WfT1LongEntry* t1_long;
    uint16_t t1_gen;
    WfL2Set* l2_idents;
    WfMemberSet* members;
    uint32_t* ident_str_off;
    uint16_t* ident_str_len;
    uint32_t* ident_sym_idx;
    uint32_t* ident_asm_off;
    uint32_t* tag_struct_id;
    WfStructInfo* structs;
    WfStructField* struct_fields;
    uint32_t struct_field_count;
    uint32_t struct_field_cap;
    WfArrayInfo* arr_info;
    uint32_t arr_count;
    WfFnSig* fn_sigs;
    uint32_t fn_sig_count;
    uint64_t* i64_pool;
    uint32_t* i64_type;
    uint8_t* i64_is_ll;
    uint32_t i64_count;
    uint64_t* f64_pool;
    uint8_t* f64_is_f32;
    uint32_t f64_count;
    uint8_t* ident_ty_extra;
    uint8_t last_ty_extra;
    WfMacro* macros;
    uint32_t* macro_of_ident;
    uint8_t* str_pool;
    uint32_t str_pool_used;
    uint32_t str_pool_cap;
    uint32_t ident_count;
    uint32_t struct_count;
    uint32_t macro_count;
    bool has_macros;
    bool has_defines;
    uint8_t pp_if_stack[64];
    uint32_t pp_if_depth;

    // Emitted ELF sections in slab (text lives IN-PLACE at elf_out + 64 -> zero memcpy!)
    uint8_t* text;
    uint32_t text_cap;
    uint8_t* rodata;
    uint32_t rodata_used;
    uint32_t rodata_cap;
    uint8_t* data_sec;
    uint32_t data_used;
    uint32_t data_cap;
    uint32_t bss_used;
    uint8_t* tdata;
    uint32_t tdata_used;
    uint32_t tdata_cap;
    uint32_t tbss_used;
    bool decl_is_tls;
    bool decl_is_packed;
    uint8_t* elf_out;
    uint32_t elf_out_cap;
    uint32_t elf_out_size;

    WfObjSym* syms;
    uint32_t* sym_remap;
    uint32_t sym_count;
    uint32_t local_sym_count;
    WfObjReloc* relocs;
    uint32_t reloc_count;
    WfObjReloc* data_relocs;
    uint32_t data_reloc_count;
    uint32_t data_reloc_max_off;

    // Lexer cross-tile brace/paren carry & status
    uint8_t carry_brace;
    uint8_t carry_paren;
    bool failed;
    const char* fail_reason;
    WfTimings stats;

    // Cold 12 KB macro bitmaps parked at tail so hot fields stay in disp8 range!
    uint64_t is_macro_bits[BUSTER_WF_MAX_IDENTS / 64u] __attribute__((aligned(64)));
    uint64_t is_defined_bits[BUSTER_WF_MAX_IDENTS / 64u] __attribute__((aligned(64)));
    uint64_t defined_bloom[512] __attribute__((aligned(64)));

    // Wave M2.4 C17 Preprocessor state (strictly cold tail, zero hot L1D offset shift!)
    uint8_t* src_arena;
    uint64_t src_arena_cap;
    uint32_t src_arena_used;
    uint32_t cur_src_start;
    uint32_t cur_src_end;
    uint32_t lex_start_count;
    bool lex_stopped_at_dir;
    bool pp_deferred_macro;
    bool pp_stream_saw_dynamic;
    bool pp_stream_saw_paste;
    uint32_t pp_deferred_pos;
    uint32_t pp_counter;
    uint32_t pp_macro_gen;
    uint32_t line_ident_id;
    uint32_t file_ident_id;
    uint32_t counter_ident_id;
    uint32_t date_ident_id;
    uint32_t time_ident_id;
    uint32_t base_file_ident_id;
    uint32_t va_args_ident_id;
    uint32_t defined_ident_id;
    uint32_t has_builtin_id;
    uint32_t has_attribute_id;
    uint32_t has_feature_id;
    uint32_t has_extension_id;
    uint32_t has_include_id;
    uint32_t has_include_next_id;
    bool pp_strict_ansi;
    bool pp_nostdinc;
    bool pp_sys_dirs_inited;
    bool pp_base_seeded;
    bool pp_predefs_seeded;
    uint32_t pp_tok_cap;
    uint32_t pp_tok_used;
    uint8_t* pp_tok_kind;
    uint8_t* pp_tok_len;
    uint8_t* pp_tok_flags;
    uint32_t* pp_tok_data;
    uint32_t pp_param_cap;
    uint32_t pp_param_used;
    uint32_t* pp_param_ids;
    uint32_t* pp_hs_pool;
    uint32_t pp_hs_cap;
    uint32_t pp_hs_used;
    uint32_t* pp_flat_deps;
    uint32_t pp_flat_dep_cap;
    uint32_t pp_flat_dep_used;
    uint32_t* macro_flat_dep;
    uint32_t pp_dep_capture_mids[64];
    uint32_t pp_dep_capture_cnt;
    uint8_t pp_dep_capture_on;
    WfPpTok* pp_work_in;
    WfPpTok* pp_work_out;
    uint32_t pp_work_cap;
    WfPpTok* pp_spill;
    uint32_t pp_spill_cap;
    uint32_t pp_spill_head;
    uint32_t pp_spill_tail;
    uint32_t pp_spill_defer_off;
    WfIncFrame inc_stack[BUSTER_WF_MAX_INC_DEPTH];
    uint32_t inc_depth;
    WfHdrCacheEntry* hdr_cache;
    uint32_t hdr_cache_count;
    WfMacroSaved pp_macro_stack[BUSTER_WF_MAX_PUSH_MACROS];
    uint32_t pp_macro_sp;
    const char* inc_dirs[BUSTER_WF_MAX_INC_DIRS];
    int inc_dir_fds[BUSTER_WF_MAX_INC_DIRS];
    uint64_t inc_dir_bloom[BUSTER_WF_MAX_INC_DIRS][16];
    bool inc_dir_has_bloom[BUSTER_WF_MAX_INC_DIRS];
    bool inc_dir_empty[BUSTER_WF_MAX_INC_DIRS];
    uint32_t inc_dir_count;
    uint32_t inc_sys_start;
    const char* cli_defines[BUSTER_WF_MAX_CLI_DEFS];
    uint32_t cli_define_count;
    const char* cli_undefs[64];
    uint32_t cli_undef_count;
    const char* cli_includes[16];
    uint32_t cli_include_count;
    char sys_inc_buf[8][128];

    // Deferred static inline function pool (allocated lazily on first static inline; eliminates lowering unused header inlines!)
    void* inl_defs;
    uint32_t inl_def_count;
    uint32_t inl_def_cap;
    uint32_t* inl_param_ids;
    uint32_t* inl_param_types;
    uint32_t inl_param_used;
    uint32_t inl_param_cap;
    uint8_t* inl_kind;
    uint8_t* inl_len;
    uint32_t* inl_data;
    uint32_t inl_tok_used;
    uint32_t inl_tok_cap;
    uint32_t vec_type_cache[128];
    uint32_t vec_type_count;
    uint8_t pragma_pack;
    uint8_t pragma_pack_sp;
    uint8_t pragma_pack_stk[16];
    WfStreamInit stream_init;

    // Sparse dirty-set trackers for O(touched) warm reset across multi-TU batches!
    uint16_t l2_dirty_sets[4096];
    uint32_t l2_dirty_count;
    uint16_t memb_dirty_sets[2048];
    uint32_t memb_dirty_count;

    // Persistent zero-copy cross-TU header VFS cache (survives wf_engine_reset_warm!).
    WfVfsEntry* vfs_entries;
    uint16_t* vfs_ht;
    uint32_t vfs_count;
    uint32_t vfs_used;
    uint64_t vfs_inc_hash;
    uint64_t* macro_def_hash;
    struct WfPredefSnap* predef_snap;
    struct WfHdrReplayPool* hdr_pool;
    struct WfHdrRecorder* hdr_rec;
    const struct WfHdrVariant* hdr_replay_var;
    const char* hdr_cache_dir;
    uint32_t warm_reset_count;
    bool hdr_rec_active;
    bool batch_mode;
    bool hdr_cache_enabled;
};

#define BUSTER_WF_PSNAP_MAX_IDENTS 1024u
#define BUSTER_WF_PSNAP_MAX_MACROS 512u
#define BUSTER_WF_PSNAP_MAX_L2 512u
#define BUSTER_WF_PSNAP_MAX_STR 16384u
#define BUSTER_WF_PSNAP_MAX_TOKS 1024u
#define BUSTER_WF_PSNAP_MAX_PARAMS 128u
#define BUSTER_WF_PSNAP_MAX_LITS 64u

typedef struct WfPredefSnap WfPredefSnap;
struct WfPredefSnap
{
    bool valid;
    bool has_macros;
    bool has_defines;
    uint64_t cfg_hash;
    uint32_t ident_count;
    uint32_t str_pool_used;
    uint32_t macro_count;
    uint32_t pp_tok_used;
    uint32_t pp_param_used;
    uint32_t i64_count;
    uint32_t f64_count;
    uint32_t pp_macro_gen;
    uint32_t main_ident_id;
    uint32_t va_list_type;
    uint32_t va_args_ident_id;
    uint32_t defined_ident_id;
    uint32_t has_builtin_id;
    uint32_t has_attribute_id;
    uint32_t has_feature_id;
    uint32_t has_extension_id;
    uint32_t has_include_id;
    uint32_t has_include_next_id;
    uint32_t line_ident_id;
    uint32_t file_ident_id;
    uint32_t counter_ident_id;
    uint32_t date_ident_id;
    uint32_t time_ident_id;
    uint32_t base_file_ident_id;
    uint32_t l2_count;
    uint16_t l2_set_idx[BUSTER_WF_PSNAP_MAX_L2];
    WfL2Set l2_sets[BUSTER_WF_PSNAP_MAX_L2] __attribute__((aligned(64)));
    uint8_t t0_raw[BUSTER_WF_T0_SIZE * (sizeof(uint64_t) + sizeof(uint32_t))] __attribute__((aligned(64)));
    uint8_t str_pool[BUSTER_WF_PSNAP_MAX_STR];
    uint32_t ident_str_off[BUSTER_WF_PSNAP_MAX_IDENTS];
    uint16_t ident_str_len[BUSTER_WF_PSNAP_MAX_IDENTS];
    WfBind binds[BUSTER_WF_PSNAP_MAX_IDENTS];
    WfMacro macros[BUSTER_WF_PSNAP_MAX_MACROS];
    uint64_t macro_def_hash[BUSTER_WF_PSNAP_MAX_MACROS];
    uint32_t macro_of_ident[BUSTER_WF_PSNAP_MAX_IDENTS];
    uint64_t is_macro_bits[BUSTER_WF_PSNAP_MAX_IDENTS / 64u];
    uint64_t is_defined_bits[BUSTER_WF_PSNAP_MAX_IDENTS / 64u];
    uint64_t defined_bloom[512];
    uint8_t pp_tok_kind[BUSTER_WF_PSNAP_MAX_TOKS];
    uint8_t pp_tok_len[BUSTER_WF_PSNAP_MAX_TOKS];
    uint8_t pp_tok_flags[BUSTER_WF_PSNAP_MAX_TOKS];
    uint32_t pp_tok_data[BUSTER_WF_PSNAP_MAX_TOKS];
    uint32_t pp_param_ids[BUSTER_WF_PSNAP_MAX_PARAMS];
    uint64_t i64_pool[BUSTER_WF_PSNAP_MAX_LITS];
    uint32_t i64_type[BUSTER_WF_PSNAP_MAX_LITS];
    uint8_t i64_is_ll[BUSTER_WF_PSNAP_MAX_LITS];
    uint64_t f64_pool[BUSTER_WF_PSNAP_MAX_LITS];
    uint8_t f64_is_f32[BUSTER_WF_PSNAP_MAX_LITS];
    WfStructInfo struct1;
    WfArrayInfo arr1;
};

// Persistent dependency-tracked pre-tokenized header replay cache (Phase E2b; lazily mmap'd on multi-TU batches!).
#define BUSTER_WF_HR_MAX_VARS 4096u
#define BUSTER_WF_HR_INO_HT 4096u
#define BUSTER_WF_HR_MAX_TOKS (4u << 20)
#define BUSTER_WF_HR_MAX_DEPS 262144u
#define BUSTER_WF_HR_MAX_SYMS 262144u
#define BUSTER_WF_HR_MAX_MAC_EFFS 524288u
#define BUSTER_WF_HR_MAX_HDR_EFFS 32768u
#define BUSTER_WF_HR_MAX_I64 16384u
#define BUSTER_WF_HR_MAX_F64 8192u
#define BUSTER_WF_HR_STR_CAP (16u << 20)
#define BUSTER_WF_HR_REC_MAX_TOKS 24576u
#define BUSTER_WF_HR_REC_MAX_DEPS 512u
#define BUSTER_WF_HR_REC_MAX_SYMS 2048u
#define BUSTER_WF_HR_REC_MAX_MACS 4096u
#define BUSTER_WF_HR_REC_MAX_LDEFS 4096u
#define BUSTER_WF_HR_REC_MAX_LITS 512u

typedef struct WfHdrDep WfHdrDep;
struct WfHdrDep
{
    uint32_t name_off;
    uint32_t hash;
    uint16_t name_len;
    uint8_t kind; // 0 = must be undef, 1 = must be def w/ exact def_hash, 2 = must be def (any value)
    uint8_t pad;
    uint64_t def_hash;
};

typedef struct WfHdrSym WfHdrSym;
struct WfHdrSym
{
    uint32_t name_off;
    uint32_t hash;
    uint16_t name_len;
    uint8_t must_not_be_macro;
    uint8_t pad;
};

typedef struct WfHdrMacEff WfHdrMacEff;
struct WfHdrMacEff
{
    uint32_t name_off;
    uint32_t hash;
    uint32_t val_a;
    uint32_t val_b;
    uint16_t name_len;
    uint8_t eff_kind; // 0 = undef, 1 = def empty, 2 = def int(val_b), 3 = def lazy(vfs_off=val_a, len=val_b)
    uint8_t pad;
    uint64_t def_hash;
};

typedef struct WfHdrGuardEff WfHdrGuardEff;
struct WfHdrGuardEff
{
    uint64_t dev;
    uint64_t ino;
    uint32_t vfs_idx;
    uint8_t pragma_once;
    uint8_t pad[3];
};

typedef struct WfHdrI64Lit WfHdrI64Lit;
struct WfHdrI64Lit
{
    uint64_t val;
    uint32_t ty;
    uint8_t is_ll;
    uint8_t pad[3];
};

typedef struct WfHdrF64Lit WfHdrF64Lit;
struct WfHdrF64Lit
{
    uint64_t bits;
    uint8_t is_f32;
    uint8_t pad[7];
};

typedef struct WfHdrVariant WfHdrVariant;
struct WfHdrVariant
{
    uint64_t dev;
    uint64_t ino;
    uint64_t used_kw_mask[2];
    uint32_t dir_idx;
    uint32_t tok_start;
    uint32_t tok_count;
    uint32_t dep_start;
    uint32_t dep_count;
    uint32_t sym_start;
    uint32_t sym_count;
    uint32_t mac_start;
    uint32_t mac_count;
    uint32_t hdr_start;
    uint32_t hdr_count;
    uint32_t i64_start;
    uint32_t i64_count;
    uint32_t f64_start;
    uint32_t f64_count;
    uint16_t next_var; // 0 = end, else (index + 1)
    uint8_t has_float;
    uint8_t used_inc_next;
};

typedef struct WfHdrInoSlot WfHdrInoSlot;
struct WfHdrInoSlot
{
    uint64_t dev;
    uint64_t ino;
    uint16_t head_var; // 0 = empty, else (index + 1)
    uint16_t var_count;
    uint8_t disk_loaded;
    uint8_t pad[3];
};

#define BUSTER_WF_HR_REC_STACK 8u

typedef struct WfHdrRecorder WfHdrRecorder;
struct WfHdrRecorder
{
    bool aborted;
    bool has_float;
    bool used_inc_next;
    uint64_t dev;
    uint64_t ino;
    uint32_t dir_idx;
    uint32_t inc_depth;
    uint32_t if_depth_base;
    uint32_t hdr_cache_base;
    uint32_t var_count_start;
    uint64_t used_kw_mask[2];
    uint64_t ldef_kw_mask[2];
    uint32_t tok_count;
    uint32_t dep_count;
    uint32_t sym_count;
    uint32_t mac_count;
    uint32_t ldef_count;
    uint32_t i64_count;
    uint32_t f64_count;
    uint8_t tok_kind[BUSTER_WF_HR_REC_MAX_TOKS];
    uint8_t tok_len[BUSTER_WF_HR_REC_MAX_TOKS];
    uint32_t tok_data[BUSTER_WF_HR_REC_MAX_TOKS];
    WfHdrDep deps[BUSTER_WF_HR_REC_MAX_DEPS];
    uint16_t dep_ht[1024];
    uint16_t dep_ht_dirty[BUSTER_WF_HR_REC_MAX_DEPS];
    WfHdrSym syms[BUSTER_WF_HR_REC_MAX_SYMS];
    uint32_t sym_ident_ids[BUSTER_WF_HR_REC_MAX_SYMS];
    uint16_t sym_ht[4096];
    uint16_t sym_ht_dirty[BUSTER_WF_HR_REC_MAX_SYMS];
    WfHdrMacEff macs[BUSTER_WF_HR_REC_MAX_MACS];
    uint32_t ldef_hashes[BUSTER_WF_HR_REC_MAX_LDEFS];
    uint32_t ldef_name_off[BUSTER_WF_HR_REC_MAX_LDEFS];
    uint16_t ldef_name_len[BUSTER_WF_HR_REC_MAX_LDEFS];
    uint16_t ldef_ht[8192];
    uint16_t ldef_ht_dirty[BUSTER_WF_HR_REC_MAX_LDEFS];
    WfHdrI64Lit i64s[BUSTER_WF_HR_REC_MAX_LITS];
    WfHdrF64Lit f64s[BUSTER_WF_HR_REC_MAX_LITS];
    uint32_t str_rec_start;
};

typedef struct WfHdrStatOk WfHdrStatOk;
struct WfHdrStatOk
{
    uint64_t dev;
    uint64_t ino;
    uint64_t size;
    uint64_t mtime_sec;
    uint64_t mtime_nsec;
};

#define BUSTER_WF_HR_STAT_CACHE 128u

typedef struct WfHdrReplayPool WfHdrReplayPool;
struct WfHdrReplayPool
{
    uint32_t var_count;
    uint32_t tok_used;
    uint32_t dep_used;
    uint32_t sym_used;
    uint32_t mac_used;
    uint32_t hdr_used;
    uint32_t i64_used;
    uint32_t f64_used;
    uint32_t str_used;
    uint32_t rec_depth;
    WfHdrStatOk stat_ok[BUSTER_WF_HR_STAT_CACHE];
    WfHdrInoSlot ino_ht[BUSTER_WF_HR_INO_HT];
    WfHdrVariant vars[BUSTER_WF_HR_MAX_VARS];
    uint8_t tok_kind[BUSTER_WF_HR_MAX_TOKS] __attribute__((aligned(64)));
    uint8_t tok_len[BUSTER_WF_HR_MAX_TOKS] __attribute__((aligned(64)));
    uint32_t tok_data[BUSTER_WF_HR_MAX_TOKS] __attribute__((aligned(64)));
    WfHdrDep deps[BUSTER_WF_HR_MAX_DEPS];
    WfHdrSym syms[BUSTER_WF_HR_MAX_SYMS];
    WfHdrMacEff macs[BUSTER_WF_HR_MAX_MAC_EFFS];
    WfHdrGuardEff hdrs[BUSTER_WF_HR_MAX_HDR_EFFS];
    WfHdrI64Lit i64s[BUSTER_WF_HR_MAX_I64];
    WfHdrF64Lit f64s[BUSTER_WF_HR_MAX_F64];
    uint8_t strs[BUSTER_WF_HR_STR_CAP];
    WfHdrRecorder rec_stack[BUSTER_WF_HR_REC_STACK];
};

typedef struct WfDeferredInline WfDeferredInline;
struct WfDeferredInline
{
    uint32_t name_id;
    uint32_t ret_ty;
    uint32_t fn_flags;
    uint32_t nparams;
    uint32_t param_off;
    uint32_t tok_off;
    uint32_t tok_count;
    bool is_variadic;
    bool emitted;
};

#endif
