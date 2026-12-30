// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Vector layer equivalence, guard-page, AES agreement, and source-coverage test (#6270, #5672).
// Compiles as three translation units linked into one executable:
//   - BUSTER_ISA_TEST_REF  (Zen 5 flags -> real AVX-512 / VAES / VBMI / BITALG / VPOPCNTDQ instructions)
//   - BUSTER_ISA_TEST_EMU  (-march=x86-64-v3 -maes -> isa.h AVX2+AES-NI vector layer)
//   - BUSTER_ISA_TEST_MAIN (-march=x86-64 baseline -> driver; only calls REF when CPU supports the Zen 5 set)
//
// Usage:
//   wf_host_isa_test [--repo DIR] [--require-avx512] [--only NAME] [--quiet]

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <dirent.h>
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#if !defined(BUSTER_ISA_TEST_REF) && !defined(BUSTER_ISA_TEST_EMU) && !defined(BUSTER_ISA_TEST_MAIN)
#define BUSTER_ISA_TEST_MAIN 1
#endif

typedef struct WfIsaArgs WfIsaArgs;
struct WfIsaArgs
{
    uint8_t v[4][64] __attribute__((aligned(64)));
    uint64_t k[2];
    uint64_t s[2];
    uint32_t imm;
    const void* src_mem;
    void* dst_mem;
};

typedef struct WfIsaOut WfIsaOut;
struct WfIsaOut
{
    uint8_t vec[64] __attribute__((aligned(64)));
    uint64_t scalar;
};

typedef void (*WfIsaFn)(const WfIsaArgs* args, WfIsaOut* out);

enum WfIsaKind
{
    WF_ISA_K_MASK_UNARY,     // k0 -> scalar
    WF_ISA_K_MASK_BINARY,    // k0, k1 -> scalar
    WF_ISA_K_VOID_V,         // () -> vec
    WF_ISA_K_SCALAR_V,       // s0 -> vec
    WF_ISA_K_MASK_SCALAR_V,  // k0, s0 -> vec
    WF_ISA_K_VM_SCALAR_V,    // v0, k0, s0 -> vec
    WF_ISA_K_UNARY_V,        // v0 -> vec
    WF_ISA_K_UNARY_S,        // v0 -> scalar
    WF_ISA_K_MASK_UNARY_V,   // k0, v0 -> vec
    WF_ISA_K_VM_UNARY_V,     // v0, k0, v1 -> vec
    WF_ISA_K_BINARY_V,       // v0, v1 -> vec
    WF_ISA_K_BINARY_S,       // v0, v1 -> scalar
    WF_ISA_K_MASK_BINARY_V,  // k0, v0, v1 -> vec
    WF_ISA_K_MASK_BINARY_S,  // k0, v0, v1 -> scalar
    WF_ISA_K_VM_BINARY_V,    // v0, k0, v1, v2 -> vec
    WF_ISA_K_TERNARY_V,      // v0, v1, v2 -> vec
    WF_ISA_K_MASK_TERNARY_V, // k0, v0, v1, v2 -> vec
    WF_ISA_K_TERNLOG,        // v0, v1, v2, imm(0..255) -> vec
    WF_ISA_K_SHIFT_IMM,      // v0, s0(shift count) -> vec
    WF_ISA_K_MASK_SHIFT_IMM, // k0, v0, s0(shift count) -> vec
    WF_ISA_K_ROL_IMM,        // v0, imm -> vec
    WF_ISA_K_BSLLI_IMM,      // v0, imm -> vec
    WF_ISA_K_EXT_128,        // v0, imm(0..3) -> v128
    WF_ISA_K_EXT_256,        // v0, imm(0..1) -> v256
    WF_ISA_K_INS_256,        // v0, v1(256), imm(0..1) -> v512
    WF_ISA_K_SHUF_IMM,       // v0, v1, imm(0..255) -> v512
    WF_ISA_K_ALIGNR_IMM,     // v0, v1, imm(0..15) -> v512
    WF_ISA_K_CMP_SD_MASK,    // v0, v1, imm(0..31) -> mask8
    WF_ISA_K_LOAD,           // src_mem -> vec
    WF_ISA_K_STORE,          // dst_mem, v0 -> mem
    WF_ISA_K_MASK_LOAD,      // k0, src_mem -> vec
    WF_ISA_K_VM_LOAD,        // v0, k0, src_mem -> vec
    WF_ISA_K_MASK_STORE,     // dst_mem, k0, v0 -> mem
    WF_ISA_K_GATHER,         // v0(idx), src_mem, imm(scale) -> vec
    WF_ISA_K_MASK_GATHER,    // v0(src), k0, v1(idx), src_mem, imm(scale) -> vec
    WF_ISA_K_MOVM,           // k0 -> vec
    WF_ISA_K_SET_LANES,      // v0 bytes -> set/setr -> vec
};

#define BUSTER_ISA_F_ALIGNED64 1u
#define BUSTER_ISA_F_SHIFT_VEC 2u
#define BUSTER_ISA_F_UNDEF     4u

typedef struct WfIsaEntry WfIsaEntry;
struct WfIsaEntry
{
    const char* name;
    WfIsaFn fn;
    uint8_t kind;
    uint8_t mask_bits;  // 0, 8, 16, 32, 64
    uint8_t lane_bytes; // 1, 2, 4, 8 (for loads/stores/gathers)
    uint8_t out_bytes;  // 0 (scalar/mem/undef), 16, 32, 64
    uint8_t flags;
};

#if defined(BUSTER_ISA_TEST_REF) || defined(BUSTER_ISA_TEST_EMU)

#include <buster/isa.h>

#if defined(BUSTER_ISA_TEST_REF) && !defined(BUSTER_HOST_ISA_ZEN5)
#error "BUSTER_ISA_TEST_REF must be compiled with Zen 5 AVX-512 flags"
#endif
#if defined(BUSTER_ISA_TEST_EMU) && defined(BUSTER_HOST_ISA_ZEN5)
#error "BUSTER_ISA_TEST_EMU must be compiled with -march=x86-64-v3 -maes (without AVX-512)"
#endif

static inline __m128i wf_isa_ld128(const uint8_t p[64])
{
    return _mm_loadu_si128((const __m128i*)(const void*)p);
}

static inline __m256i wf_isa_ld256(const uint8_t p[64])
{
    return _mm256_loadu_si256((const __m256i*)(const void*)p);
}

static inline __m512i wf_isa_ld512(const uint8_t p[64])
{
    return _mm512_loadu_si512((const void*)p);
}

static inline void wf_isa_st128(WfIsaOut* o, __m128i v)
{
    memset(o->vec, 0, sizeof(o->vec));
    _mm_storeu_si128((__m128i*)(void*)o->vec, v);
}

static inline void wf_isa_st256(WfIsaOut* o, __m256i v)
{
    memset(o->vec, 0, sizeof(o->vec));
    _mm256_storeu_si256((__m256i*)(void*)o->vec, v);
}

static inline void wf_isa_st512(WfIsaOut* o, __m512i v)
{
    _mm512_storeu_si512((void*)o->vec, v);
}

#define BUSTER_ISA_CASE4(base, CALL) \
    case ((base) + 0): r = CALL((base) + 0); break; \
    case ((base) + 1): r = CALL((base) + 1); break; \
    case ((base) + 2): r = CALL((base) + 2); break; \
    case ((base) + 3): r = CALL((base) + 3); break

#define BUSTER_ISA_CASE16(base, CALL) \
    BUSTER_ISA_CASE4((base) + 0, CALL); \
    BUSTER_ISA_CASE4((base) + 4, CALL); \
    BUSTER_ISA_CASE4((base) + 8, CALL); \
    BUSTER_ISA_CASE4((base) + 12, CALL)

#define BUSTER_ISA_CASE64(base, CALL) \
    BUSTER_ISA_CASE16((base) + 0, CALL); \
    BUSTER_ISA_CASE16((base) + 16, CALL); \
    BUSTER_ISA_CASE16((base) + 32, CALL); \
    BUSTER_ISA_CASE16((base) + 48, CALL)

#define BUSTER_ISA_CASE256(CALL) \
    BUSTER_ISA_CASE64(0, CALL); \
    BUSTER_ISA_CASE64(64, CALL); \
    BUSTER_ISA_CASE64(128, CALL); \
    BUSTER_ISA_CASE64(192, CALL)

// --- 1. Mask & scalar conversion ops (19) ---
#define BUSTER_ISA_DEF_M1(op, cast) \
    static void wf_isa_fn_##op(const WfIsaArgs* a, WfIsaOut* o) \
    { \
        o->scalar = (uint64_t)op((cast)a->k[0]); \
    }

#define BUSTER_ISA_DEF_M2(op, cast) \
    static void wf_isa_fn_##op(const WfIsaArgs* a, WfIsaOut* o) \
    { \
        o->scalar = (uint64_t)op((cast)a->k[0], (cast)a->k[1]); \
    }

BUSTER_ISA_DEF_M1(_cvtu32_mask8, unsigned int)
BUSTER_ISA_DEF_M1(_cvtu32_mask32, unsigned int)
BUSTER_ISA_DEF_M1(_cvtmask32_u32, __mmask32)
BUSTER_ISA_DEF_M1(_cvtu64_mask64, unsigned long long)
BUSTER_ISA_DEF_M1(_cvtmask64_u64, __mmask64)
BUSTER_ISA_DEF_M2(_mm512_kand, __mmask16)
BUSTER_ISA_DEF_M2(_kand_mask16, __mmask16)
BUSTER_ISA_DEF_M2(_mm512_kandn, __mmask16)
BUSTER_ISA_DEF_M2(_kandn_mask16, __mmask16)
BUSTER_ISA_DEF_M2(_mm512_kor, __mmask16)
BUSTER_ISA_DEF_M2(_kor_mask16, __mmask16)
BUSTER_ISA_DEF_M1(_mm512_knot, __mmask16)
BUSTER_ISA_DEF_M1(_knot_mask16, __mmask16)
BUSTER_ISA_DEF_M1(_knot_mask8, __mmask8)
BUSTER_ISA_DEF_M2(_kand_mask8, __mmask8)
BUSTER_ISA_DEF_M2(_kadd_mask8, __mmask8)
BUSTER_ISA_DEF_M2(_kandn_mask64, __mmask64)
BUSTER_ISA_DEF_M2(_kor_mask64, __mmask64)
BUSTER_ISA_DEF_M2(_kortestz_mask64_u8, __mmask64)
BUSTER_ISA_DEF_M2(_mm512_kunpackb, __mmask16)
BUSTER_ISA_DEF_M2(_mm512_kunpackw, __mmask32)
BUSTER_ISA_DEF_M2(_mm512_kunpackd, __mmask64)

// --- 2. Constructors, broadcasts, casts, extracts, inserts (24) ---
static void wf_isa_fn__mm512_setzero_si512(const WfIsaArgs* a, WfIsaOut* o)
{
    (void)a;
    wf_isa_st512(o, _mm512_setzero_si512());
}

static void wf_isa_fn__mm512_undefined_epi32(const WfIsaArgs* a, WfIsaOut* o)
{
    (void)a;
    wf_isa_st512(o, _mm512_undefined_epi32());
}

static void wf_isa_fn__mm512_set1_epi8(const WfIsaArgs* a, WfIsaOut* o)
{
    wf_isa_st512(o, _mm512_set1_epi8((char)a->s[0]));
}

static void wf_isa_fn__mm512_set1_epi16(const WfIsaArgs* a, WfIsaOut* o)
{
    wf_isa_st512(o, _mm512_set1_epi16((short)a->s[0]));
}

static void wf_isa_fn__mm512_set1_epi32(const WfIsaArgs* a, WfIsaOut* o)
{
    wf_isa_st512(o, _mm512_set1_epi32((int)a->s[0]));
}

static void wf_isa_fn__mm512_set1_epi64(const WfIsaArgs* a, WfIsaOut* o)
{
    wf_isa_st512(o, _mm512_set1_epi64((long long)a->s[0]));
}

static void wf_isa_fn__mm512_maskz_set1_epi8(const WfIsaArgs* a, WfIsaOut* o)
{
    wf_isa_st512(o, _mm512_maskz_set1_epi8((__mmask64)a->k[0], (char)a->s[0]));
}

static void wf_isa_fn__mm512_mask_set1_epi8(const WfIsaArgs* a, WfIsaOut* o)
{
    wf_isa_st512(o, _mm512_mask_set1_epi8(wf_isa_ld512(a->v[0]), (__mmask64)a->k[0], (char)a->s[0]));
}

static void wf_isa_fn__mm512_mask_set1_epi32(const WfIsaArgs* a, WfIsaOut* o)
{
    wf_isa_st512(o, _mm512_mask_set1_epi32(wf_isa_ld512(a->v[0]), (__mmask16)a->k[0], (int)a->s[0]));
}

static void wf_isa_fn__mm512_set_epi8(const WfIsaArgs* a, WfIsaOut* o)
{
    const char* const p = (const char*)a->v[0];
    wf_isa_st512(o, _mm512_set_epi8(
                        p[63], p[62], p[61], p[60], p[59], p[58], p[57], p[56],
                        p[55], p[54], p[53], p[52], p[51], p[50], p[49], p[48],
                        p[47], p[46], p[45], p[44], p[43], p[42], p[41], p[40],
                        p[39], p[38], p[37], p[36], p[35], p[34], p[33], p[32],
                        p[31], p[30], p[29], p[28], p[27], p[26], p[25], p[24],
                        p[23], p[22], p[21], p[20], p[19], p[18], p[17], p[16],
                        p[15], p[14], p[13], p[12], p[11], p[10], p[9], p[8],
                        p[7], p[6], p[5], p[4], p[3], p[2], p[1], p[0]));
}

static void wf_isa_fn__mm512_set_epi16(const WfIsaArgs* a, WfIsaOut* o)
{
    short s[32];
    memcpy(s, a->v[0], sizeof(s));
    wf_isa_st512(o, _mm512_set_epi16(
                        s[31], s[30], s[29], s[28], s[27], s[26], s[25], s[24],
                        s[23], s[22], s[21], s[20], s[19], s[18], s[17], s[16],
                        s[15], s[14], s[13], s[12], s[11], s[10], s[9], s[8],
                        s[7], s[6], s[5], s[4], s[3], s[2], s[1], s[0]));
}

static void wf_isa_fn__mm512_set_epi64(const WfIsaArgs* a, WfIsaOut* o)
{
    long long s[8];
    memcpy(s, a->v[0], sizeof(s));
    wf_isa_st512(o, _mm512_set_epi64(s[7], s[6], s[5], s[4], s[3], s[2], s[1], s[0]));
}

static void wf_isa_fn__mm512_setr_epi32(const WfIsaArgs* a, WfIsaOut* o)
{
    int s[16];
    memcpy(s, a->v[0], sizeof(s));
    wf_isa_st512(o, _mm512_setr_epi32(
                        s[0], s[1], s[2], s[3], s[4], s[5], s[6], s[7],
                        s[8], s[9], s[10], s[11], s[12], s[13], s[14], s[15]));
}

static void wf_isa_fn__mm512_setr_epi64(const WfIsaArgs* a, WfIsaOut* o)
{
    long long s[8];
    memcpy(s, a->v[0], sizeof(s));
    wf_isa_st512(o, _mm512_setr_epi64(s[0], s[1], s[2], s[3], s[4], s[5], s[6], s[7]));
}

static void wf_isa_fn__mm512_castsi128_si512(const WfIsaArgs* a, WfIsaOut* o)
{
    wf_isa_st512(o, _mm512_castsi128_si512(wf_isa_ld128(a->v[0])));
}

static void wf_isa_fn__mm512_zextsi128_si512(const WfIsaArgs* a, WfIsaOut* o)
{
    wf_isa_st512(o, _mm512_zextsi128_si512(wf_isa_ld128(a->v[0])));
}

static void wf_isa_fn__mm512_castsi256_si512(const WfIsaArgs* a, WfIsaOut* o)
{
    wf_isa_st512(o, _mm512_castsi256_si512(wf_isa_ld256(a->v[0])));
}

static void wf_isa_fn__mm512_castsi512_si128(const WfIsaArgs* a, WfIsaOut* o)
{
    wf_isa_st128(o, _mm512_castsi512_si128(wf_isa_ld512(a->v[0])));
}

static void wf_isa_fn__mm512_castsi512_si256(const WfIsaArgs* a, WfIsaOut* o)
{
    wf_isa_st256(o, _mm512_castsi512_si256(wf_isa_ld512(a->v[0])));
}

static void wf_isa_fn__mm512_broadcast_i32x4(const WfIsaArgs* a, WfIsaOut* o)
{
    wf_isa_st512(o, _mm512_broadcast_i32x4(wf_isa_ld128(a->v[0])));
}

static void wf_isa_fn__mm512_broadcast_i64x4(const WfIsaArgs* a, WfIsaOut* o)
{
    wf_isa_st512(o, _mm512_broadcast_i64x4(wf_isa_ld256(a->v[0])));
}

static void wf_isa_fn__mm512_extracti32x4_epi32(const WfIsaArgs* a, WfIsaOut* o)
{
    const __m512i v = wf_isa_ld512(a->v[0]);
    __m128i r = _mm_setzero_si128();
    switch (a->imm & 3u)
    {
        case 0u: r = _mm512_extracti32x4_epi32(v, 0); break;
        case 1u: r = _mm512_extracti32x4_epi32(v, 1); break;
        case 2u: r = _mm512_extracti32x4_epi32(v, 2); break;
        default: r = _mm512_extracti32x4_epi32(v, 3); break;
    }
    wf_isa_st128(o, r);
}

static void wf_isa_fn__mm512_extracti64x4_epi64(const WfIsaArgs* a, WfIsaOut* o)
{
    const __m512i v = wf_isa_ld512(a->v[0]);
    __m256i r = _mm256_setzero_si256();
    if ((a->imm & 1u) == 0u)
    {
        r = _mm512_extracti64x4_epi64(v, 0);
    }
    else
    {
        r = _mm512_extracti64x4_epi64(v, 1);
    }
    wf_isa_st256(o, r);
}

static void wf_isa_fn__mm512_inserti64x4(const WfIsaArgs* a, WfIsaOut* o)
{
    const __m512i v = wf_isa_ld512(a->v[0]);
    const __m256i b = wf_isa_ld256(a->v[1]);
    __m512i r = _mm512_setzero_si512();
    if ((a->imm & 1u) == 0u)
    {
        r = _mm512_inserti64x4(v, b, 0);
    }
    else
    {
        r = _mm512_inserti64x4(v, b, 1);
    }
    wf_isa_st512(o, r);
}

// --- 3. Loads & Stores (17) ---
static void wf_isa_fn__mm512_load_si512(const WfIsaArgs* a, WfIsaOut* o)
{
    wf_isa_st512(o, _mm512_load_si512(a->src_mem));
}

static void wf_isa_fn__mm512_loadu_si512(const WfIsaArgs* a, WfIsaOut* o)
{
    wf_isa_st512(o, _mm512_loadu_si512(a->src_mem));
}

static void wf_isa_fn__mm512_store_si512(const WfIsaArgs* a, WfIsaOut* o)
{
    (void)o;
    _mm512_store_si512(a->dst_mem, wf_isa_ld512(a->v[0]));
}

static void wf_isa_fn__mm512_storeu_si512(const WfIsaArgs* a, WfIsaOut* o)
{
    (void)o;
    _mm512_storeu_si512(a->dst_mem, wf_isa_ld512(a->v[0]));
}

static void wf_isa_fn__mm_maskz_loadu_epi8(const WfIsaArgs* a, WfIsaOut* o)
{
    wf_isa_st128(o, _mm_maskz_loadu_epi8((__mmask16)a->k[0], a->src_mem));
}

static void wf_isa_fn__mm256_maskz_loadu_epi8(const WfIsaArgs* a, WfIsaOut* o)
{
    wf_isa_st256(o, _mm256_maskz_loadu_epi8((__mmask32)a->k[0], a->src_mem));
}

static void wf_isa_fn__mm512_maskz_loadu_epi8(const WfIsaArgs* a, WfIsaOut* o)
{
    wf_isa_st512(o, _mm512_maskz_loadu_epi8((__mmask64)a->k[0], a->src_mem));
}

static void wf_isa_fn__mm_mask_storeu_epi8(const WfIsaArgs* a, WfIsaOut* o)
{
    (void)o;
    _mm_mask_storeu_epi8(a->dst_mem, (__mmask16)a->k[0], wf_isa_ld128(a->v[0]));
}

static void wf_isa_fn__mm512_mask_storeu_epi8(const WfIsaArgs* a, WfIsaOut* o)
{
    (void)o;
    _mm512_mask_storeu_epi8(a->dst_mem, (__mmask64)a->k[0], wf_isa_ld512(a->v[0]));
}

static void wf_isa_fn__mm512_mask_storeu_epi16(const WfIsaArgs* a, WfIsaOut* o)
{
    (void)o;
    _mm512_mask_storeu_epi16(a->dst_mem, (__mmask32)a->k[0], wf_isa_ld512(a->v[0]));
}

static void wf_isa_fn__mm512_maskz_loadu_epi32(const WfIsaArgs* a, WfIsaOut* o)
{
    wf_isa_st512(o, _mm512_maskz_loadu_epi32((__mmask16)a->k[0], a->src_mem));
}

static void wf_isa_fn__mm512_maskz_load_epi32(const WfIsaArgs* a, WfIsaOut* o)
{
    wf_isa_st512(o, _mm512_maskz_load_epi32((__mmask16)a->k[0], a->src_mem));
}

static void wf_isa_fn__mm512_mask_loadu_epi32(const WfIsaArgs* a, WfIsaOut* o)
{
    wf_isa_st512(o, _mm512_mask_loadu_epi32(wf_isa_ld512(a->v[0]), (__mmask16)a->k[0], a->src_mem));
}

static void wf_isa_fn__mm512_mask_storeu_epi32(const WfIsaArgs* a, WfIsaOut* o)
{
    (void)o;
    _mm512_mask_storeu_epi32(a->dst_mem, (__mmask16)a->k[0], wf_isa_ld512(a->v[0]));
}

static void wf_isa_fn__mm256_mask_storeu_epi32(const WfIsaArgs* a, WfIsaOut* o)
{
    (void)o;
    _mm256_mask_storeu_epi32(a->dst_mem, (__mmask8)a->k[0], wf_isa_ld256(a->v[0]));
}

static void wf_isa_fn__mm512_mask_store_epi32(const WfIsaArgs* a, WfIsaOut* o)
{
    (void)o;
    _mm512_mask_store_epi32(a->dst_mem, (__mmask16)a->k[0], wf_isa_ld512(a->v[0]));
}

static void wf_isa_fn__mm512_maskz_loadu_epi64(const WfIsaArgs* a, WfIsaOut* o)
{
    wf_isa_st512(o, _mm512_maskz_loadu_epi64((__mmask8)a->k[0], a->src_mem));
}

static void wf_isa_fn__mm512_mask_storeu_epi64(const WfIsaArgs* a, WfIsaOut* o)
{
    (void)o;
    _mm512_mask_storeu_epi64(a->dst_mem, (__mmask8)a->k[0], wf_isa_ld512(a->v[0]));
}

// --- 4. Bitwise, arithmetic, saturating, min/max, mul, popcnt, AES, ternlog (42) ---
#define BUSTER_ISA_DEF_U512(op) \
    static void wf_isa_fn_##op(const WfIsaArgs* a, WfIsaOut* o) \
    { \
        wf_isa_st512(o, op(wf_isa_ld512(a->v[0]))); \
    }

#define BUSTER_ISA_DEF_B512(op) \
    static void wf_isa_fn_##op(const WfIsaArgs* a, WfIsaOut* o) \
    { \
        wf_isa_st512(o, op(wf_isa_ld512(a->v[0]), wf_isa_ld512(a->v[1]))); \
    }

#define BUSTER_ISA_DEF_B128(op) \
    static void wf_isa_fn_##op(const WfIsaArgs* a, WfIsaOut* o) \
    { \
        wf_isa_st128(o, op(wf_isa_ld128(a->v[0]), wf_isa_ld128(a->v[1]))); \
    }

#define BUSTER_ISA_DEF_KB512(op, ktype) \
    static void wf_isa_fn_##op(const WfIsaArgs* a, WfIsaOut* o) \
    { \
        wf_isa_st512(o, op((ktype)a->k[0], wf_isa_ld512(a->v[0]), wf_isa_ld512(a->v[1]))); \
    }

#define BUSTER_ISA_DEF_VKB512(op, ktype) \
    static void wf_isa_fn_##op(const WfIsaArgs* a, WfIsaOut* o) \
    { \
        wf_isa_st512(o, op(wf_isa_ld512(a->v[0]), (ktype)a->k[0], wf_isa_ld512(a->v[1]), wf_isa_ld512(a->v[2]))); \
    }

#define BUSTER_ISA_DEF_VKB256(op, ktype) \
    static void wf_isa_fn_##op(const WfIsaArgs* a, WfIsaOut* o) \
    { \
        wf_isa_st256(o, op(wf_isa_ld256(a->v[0]), (ktype)a->k[0], wf_isa_ld256(a->v[1]), wf_isa_ld256(a->v[2]))); \
    }

#define BUSTER_ISA_DEF_VKB128(op, ktype) \
    static void wf_isa_fn_##op(const WfIsaArgs* a, WfIsaOut* o) \
    { \
        wf_isa_st128(o, op(wf_isa_ld128(a->v[0]), (ktype)a->k[0], wf_isa_ld128(a->v[1]), wf_isa_ld128(a->v[2]))); \
    }

BUSTER_ISA_DEF_B512(_mm512_and_si512)
BUSTER_ISA_DEF_KB512(_mm512_maskz_and_epi32, __mmask16)
BUSTER_ISA_DEF_B512(_mm512_andnot_si512)
BUSTER_ISA_DEF_B512(_mm512_or_si512)
BUSTER_ISA_DEF_VKB512(_mm512_mask_or_epi32, __mmask16)
BUSTER_ISA_DEF_VKB512(_mm512_mask_or_epi64, __mmask8)
BUSTER_ISA_DEF_KB512(_mm512_maskz_or_epi64, __mmask8)
BUSTER_ISA_DEF_B512(_mm512_xor_si512)

static void wf_isa_fn__mm512_ternarylogic_epi32(const WfIsaArgs* a, WfIsaOut* o)
{
    const __m512i va = wf_isa_ld512(a->v[0]);
    const __m512i vb = wf_isa_ld512(a->v[1]);
    const __m512i vc = wf_isa_ld512(a->v[2]);
    __m512i r = _mm512_setzero_si512();
#define BUSTER_ISA_TL32(imm) _mm512_ternarylogic_epi32(va, vb, vc, (imm))
    switch (a->imm & 0xFFu)
    {
        BUSTER_ISA_CASE256(BUSTER_ISA_TL32);
        default: break;
    }
#undef BUSTER_ISA_TL32
    wf_isa_st512(o, r);
}

static void wf_isa_fn__mm512_ternarylogic_epi64(const WfIsaArgs* a, WfIsaOut* o)
{
    const __m512i va = wf_isa_ld512(a->v[0]);
    const __m512i vb = wf_isa_ld512(a->v[1]);
    const __m512i vc = wf_isa_ld512(a->v[2]);
    __m512i r = _mm512_setzero_si512();
#define BUSTER_ISA_TL64(imm) _mm512_ternarylogic_epi64(va, vb, vc, (imm))
    switch (a->imm & 0xFFu)
    {
        BUSTER_ISA_CASE256(BUSTER_ISA_TL64);
        default: break;
    }
#undef BUSTER_ISA_TL64
    wf_isa_st512(o, r);
}

BUSTER_ISA_DEF_B512(_mm512_add_epi8)
BUSTER_ISA_DEF_VKB512(_mm512_mask_add_epi8, __mmask64)
BUSTER_ISA_DEF_KB512(_mm512_maskz_add_epi8, __mmask64)
BUSTER_ISA_DEF_VKB256(_mm256_mask_add_epi8, __mmask32)
BUSTER_ISA_DEF_VKB128(_mm_mask_add_epi8, __mmask16)
BUSTER_ISA_DEF_B512(_mm512_add_epi16)
BUSTER_ISA_DEF_B512(_mm512_add_epi32)
BUSTER_ISA_DEF_VKB512(_mm512_mask_add_epi32, __mmask16)
BUSTER_ISA_DEF_B512(_mm512_add_epi64)
BUSTER_ISA_DEF_B512(_mm512_sub_epi8)
BUSTER_ISA_DEF_VKB512(_mm512_mask_sub_epi8, __mmask64)
BUSTER_ISA_DEF_VKB128(_mm_mask_sub_epi8, __mmask16)
BUSTER_ISA_DEF_B512(_mm512_subs_epi8)
BUSTER_ISA_DEF_B512(_mm512_subs_epu8)
BUSTER_ISA_DEF_VKB512(_mm512_mask_subs_epu8, __mmask64)
BUSTER_ISA_DEF_VKB128(_mm_mask_subs_epu8, __mmask16)
BUSTER_ISA_DEF_B512(_mm512_sub_epi32)
BUSTER_ISA_DEF_B512(_mm512_sub_epi64)
BUSTER_ISA_DEF_B512(_mm512_max_epu8)
BUSTER_ISA_DEF_VKB512(_mm512_mask_max_epu8, __mmask64)
BUSTER_ISA_DEF_B512(_mm512_min_epu8)
BUSTER_ISA_DEF_VKB512(_mm512_mask_min_epu8, __mmask64)
BUSTER_ISA_DEF_B512(_mm512_max_epi32)
BUSTER_ISA_DEF_B512(_mm512_max_epu32)
BUSTER_ISA_DEF_VKB512(_mm512_mask_max_epu32, __mmask16)
BUSTER_ISA_DEF_B512(_mm512_min_epu32)
BUSTER_ISA_DEF_B512(_mm512_min_epu64)
BUSTER_ISA_DEF_B512(_mm512_madd_epi16)
BUSTER_ISA_DEF_B512(_mm512_maddubs_epi16)
BUSTER_ISA_DEF_B512(_mm512_mullo_epi32)
BUSTER_ISA_DEF_B128(_mm_mullo_epi64)
BUSTER_ISA_DEF_B512(_mm512_mullo_epi64)
BUSTER_ISA_DEF_U512(_mm512_popcnt_epi8)
BUSTER_ISA_DEF_U512(_mm512_popcnt_epi16)
BUSTER_ISA_DEF_U512(_mm512_popcnt_epi64)
BUSTER_ISA_DEF_B512(_mm512_aesenc_epi128)

// --- 5. Shifts & Rotates (19) ---
#define BUSTER_ISA_DEF_SH512(op) \
    static void wf_isa_fn_##op(const WfIsaArgs* a, WfIsaOut* o) \
    { \
        wf_isa_st512(o, op(wf_isa_ld512(a->v[0]), (unsigned int)a->s[0])); \
    }

BUSTER_ISA_DEF_SH512(_mm512_slli_epi16)
BUSTER_ISA_DEF_SH512(_mm512_slli_epi32)
BUSTER_ISA_DEF_SH512(_mm512_slli_epi64)
BUSTER_ISA_DEF_SH512(_mm512_srli_epi16)
BUSTER_ISA_DEF_SH512(_mm512_srli_epi32)
BUSTER_ISA_DEF_SH512(_mm512_srli_epi64)
BUSTER_ISA_DEF_SH512(_mm512_srai_epi32)
BUSTER_ISA_DEF_B128(_mm_sra_epi64)
BUSTER_ISA_DEF_SH512(_mm512_srai_epi64)

static void wf_isa_fn__mm512_maskz_srai_epi64(const WfIsaArgs* a, WfIsaOut* o)
{
    wf_isa_st512(o, _mm512_maskz_srai_epi64((__mmask8)a->k[0], wf_isa_ld512(a->v[0]), (unsigned int)a->s[0]));
}

BUSTER_ISA_DEF_B512(_mm512_sllv_epi32)
BUSTER_ISA_DEF_B512(_mm512_sllv_epi64)
BUSTER_ISA_DEF_KB512(_mm512_maskz_sllv_epi64, __mmask8)
BUSTER_ISA_DEF_B512(_mm512_srlv_epi32)
BUSTER_ISA_DEF_B512(_mm512_srlv_epi64)
BUSTER_ISA_DEF_B512(_mm512_srav_epi32)
BUSTER_ISA_DEF_B512(_mm512_rolv_epi32)

static void wf_isa_fn__mm512_rol_epi32(const WfIsaArgs* a, WfIsaOut* o)
{
    const __m512i va = wf_isa_ld512(a->v[0]);
    __m512i r = _mm512_setzero_si512();
#define BUSTER_ISA_ROL32(imm) _mm512_rol_epi32(va, (imm))
    switch (a->imm & 0xFFu)
    {
        BUSTER_ISA_CASE64(0, BUSTER_ISA_ROL32);
        case 255u: r = _mm512_rol_epi32(va, 255); break;
        default: r = _mm512_rol_epi32(va, 0); break;
    }
#undef BUSTER_ISA_ROL32
    wf_isa_st512(o, r);
}

static void wf_isa_fn__mm512_rol_epi64(const WfIsaArgs* a, WfIsaOut* o)
{
    const __m512i va = wf_isa_ld512(a->v[0]);
    __m512i r = _mm512_setzero_si512();
#define BUSTER_ISA_ROL64(imm) _mm512_rol_epi64(va, (imm))
    switch (a->imm & 0xFFu)
    {
        BUSTER_ISA_CASE64(0, BUSTER_ISA_ROL64);
        case 255u: r = _mm512_rol_epi64(va, 255); break;
        default: r = _mm512_rol_epi64(va, 0); break;
    }
#undef BUSTER_ISA_ROL64
    wf_isa_st512(o, r);
}

static void wf_isa_fn__mm512_bslli_epi128(const WfIsaArgs* a, WfIsaOut* o)
{
    const __m512i va = wf_isa_ld512(a->v[0]);
    __m512i r = _mm512_setzero_si512();
#define BUSTER_ISA_BSLLI(imm) _mm512_bslli_epi128(va, (imm))
    switch (a->imm & 0xFFu)
    {
        BUSTER_ISA_CASE16(0, BUSTER_ISA_BSLLI);
        BUSTER_ISA_CASE16(16, BUSTER_ISA_BSLLI);
        case 255u: r = _mm512_bslli_epi128(va, 255); break;
        default: r = _mm512_bslli_epi128(va, 16); break;
    }
#undef BUSTER_ISA_BSLLI
    wf_isa_st512(o, r);
}

// --- 6. Gathers (3) & FP scalar compare (1) ---
static void wf_isa_fn__mm512_i32gather_epi32(const WfIsaArgs* a, WfIsaOut* o)
{
    const __m512i idx = wf_isa_ld512(a->v[0]);
    __m512i r = _mm512_setzero_si512();
    switch (a->imm)
    {
        case 1u: r = _mm512_i32gather_epi32(idx, a->src_mem, 1); break;
        case 2u: r = _mm512_i32gather_epi32(idx, a->src_mem, 2); break;
        case 4u: r = _mm512_i32gather_epi32(idx, a->src_mem, 4); break;
        default: r = _mm512_i32gather_epi32(idx, a->src_mem, 8); break;
    }
    wf_isa_st512(o, r);
}

static void wf_isa_fn__mm512_mask_i32gather_epi32(const WfIsaArgs* a, WfIsaOut* o)
{
    const __m512i src = wf_isa_ld512(a->v[0]);
    const __m512i idx = wf_isa_ld512(a->v[1]);
    const __mmask16 k = (__mmask16)a->k[0];
    __m512i r = _mm512_setzero_si512();
    switch (a->imm)
    {
        case 1u: r = _mm512_mask_i32gather_epi32(src, k, idx, a->src_mem, 1); break;
        case 2u: r = _mm512_mask_i32gather_epi32(src, k, idx, a->src_mem, 2); break;
        case 4u: r = _mm512_mask_i32gather_epi32(src, k, idx, a->src_mem, 4); break;
        default: r = _mm512_mask_i32gather_epi32(src, k, idx, a->src_mem, 8); break;
    }
    wf_isa_st512(o, r);
}

static void wf_isa_fn__mm512_mask_i32gather_epi64(const WfIsaArgs* a, WfIsaOut* o)
{
    const __m512i src = wf_isa_ld512(a->v[0]);
    const __m256i idx = wf_isa_ld256(a->v[1]);
    const __mmask8 k = (__mmask8)a->k[0];
    __m512i r = _mm512_setzero_si512();
    switch (a->imm)
    {
        case 1u: r = _mm512_mask_i32gather_epi64(src, k, idx, a->src_mem, 1); break;
        case 2u: r = _mm512_mask_i32gather_epi64(src, k, idx, a->src_mem, 2); break;
        case 4u: r = _mm512_mask_i32gather_epi64(src, k, idx, a->src_mem, 4); break;
        default: r = _mm512_mask_i32gather_epi64(src, k, idx, a->src_mem, 8); break;
    }
    wf_isa_st512(o, r);
}

static void wf_isa_fn__mm512_i32gather_epi64(const WfIsaArgs* a, WfIsaOut* o)
{
    const __m256i idx = wf_isa_ld256(a->v[0]);
    __m512i r = _mm512_setzero_si512();
    switch (a->imm)
    {
        case 1u: r = _mm512_i32gather_epi64(idx, a->src_mem, 1); break;
        case 2u: r = _mm512_i32gather_epi64(idx, a->src_mem, 2); break;
        case 4u: r = _mm512_i32gather_epi64(idx, a->src_mem, 4); break;
        default: r = _mm512_i32gather_epi64(idx, a->src_mem, 8); break;
    }
    wf_isa_st512(o, r);
}

static void wf_isa_fn__mm_cmp_sd_mask(const WfIsaArgs* a, WfIsaOut* o)
{
    const __m128d x = _mm_castsi128_pd(wf_isa_ld128(a->v[0]));
    const __m128d y = _mm_castsi128_pd(wf_isa_ld128(a->v[1]));
    __mmask8 r = 0u;
#define BUSTER_ISA_CMPSD(p) _mm_cmp_sd_mask(x, y, (p))
    switch (a->imm & 31u)
    {
        BUSTER_ISA_CASE16(0, BUSTER_ISA_CMPSD);
        BUSTER_ISA_CASE16(16, BUSTER_ISA_CMPSD);
        default: break;
    }
#undef BUSTER_ISA_CMPSD
    o->scalar = (uint64_t)r;
}

// --- 7. Blends, masked moves, mask<->vec conversions (15) ---
BUSTER_ISA_DEF_KB512(_mm512_mask_blend_epi8, __mmask64)
BUSTER_ISA_DEF_KB512(_mm512_mask_blend_epi32, __mmask16)
BUSTER_ISA_DEF_KB512(_mm512_mask_blend_epi64, __mmask8)

#define BUSTER_ISA_DEF_VKU512(op, ktype) \
    static void wf_isa_fn_##op(const WfIsaArgs* a, WfIsaOut* o) \
    { \
        wf_isa_st512(o, op(wf_isa_ld512(a->v[0]), (ktype)a->k[0], wf_isa_ld512(a->v[1]))); \
    }

#define BUSTER_ISA_DEF_KU512(op, ktype) \
    static void wf_isa_fn_##op(const WfIsaArgs* a, WfIsaOut* o) \
    { \
        wf_isa_st512(o, op((ktype)a->k[0], wf_isa_ld512(a->v[0]))); \
    }

#define BUSTER_ISA_DEF_VKU128(op, ktype) \
    static void wf_isa_fn_##op(const WfIsaArgs* a, WfIsaOut* o) \
    { \
        wf_isa_st128(o, op(wf_isa_ld128(a->v[0]), (ktype)a->k[0], wf_isa_ld128(a->v[1]))); \
    }

#define BUSTER_ISA_DEF_KU128(op, ktype) \
    static void wf_isa_fn_##op(const WfIsaArgs* a, WfIsaOut* o) \
    { \
        wf_isa_st128(o, op((ktype)a->k[0], wf_isa_ld128(a->v[0]))); \
    }

BUSTER_ISA_DEF_VKU512(_mm512_mask_mov_epi8, __mmask64)

static void wf_isa_fn__mm256_mask_mov_epi32(const WfIsaArgs* a, WfIsaOut* o)
{
    wf_isa_st256(o, _mm256_mask_mov_epi32(wf_isa_ld256(a->v[0]), (__mmask8)a->k[0], wf_isa_ld256(a->v[1])));
}

static void wf_isa_fn__mm256_mask_mov_epi64(const WfIsaArgs* a, WfIsaOut* o)
{
    wf_isa_st256(o, _mm256_mask_mov_epi64(wf_isa_ld256(a->v[0]), (__mmask8)a->k[0], wf_isa_ld256(a->v[1])));
}

static void wf_isa_fn__mm256_maskz_and_epi64(const WfIsaArgs* a, WfIsaOut* o)
{
    wf_isa_st256(o, _mm256_maskz_and_epi64((__mmask8)a->k[0], wf_isa_ld256(a->v[0]), wf_isa_ld256(a->v[1])));
}

BUSTER_ISA_DEF_KU512(_mm512_maskz_mov_epi8, __mmask64)
BUSTER_ISA_DEF_VKU128(_mm_mask_mov_epi8, __mmask16)
BUSTER_ISA_DEF_KU128(_mm_maskz_mov_epi8, __mmask16)
BUSTER_ISA_DEF_VKU512(_mm512_mask_mov_epi32, __mmask16)
BUSTER_ISA_DEF_KU512(_mm512_maskz_mov_epi32, __mmask16)
BUSTER_ISA_DEF_VKU512(_mm512_mask_mov_epi64, __mmask8)
BUSTER_ISA_DEF_KU512(_mm512_maskz_mov_epi64, __mmask8)

static void wf_isa_fn__mm_movepi8_mask(const WfIsaArgs* a, WfIsaOut* o)
{
    o->scalar = (uint64_t)_mm_movepi8_mask(wf_isa_ld128(a->v[0]));
}

static void wf_isa_fn__mm512_movepi8_mask(const WfIsaArgs* a, WfIsaOut* o)
{
    o->scalar = (uint64_t)_mm512_movepi8_mask(wf_isa_ld512(a->v[0]));
}

static void wf_isa_fn__mm512_movepi32_mask(const WfIsaArgs* a, WfIsaOut* o)
{
    o->scalar = (uint64_t)_mm512_movepi32_mask(wf_isa_ld512(a->v[0]));
}

static void wf_isa_fn__mm512_movm_epi8(const WfIsaArgs* a, WfIsaOut* o)
{
    wf_isa_st512(o, _mm512_movm_epi8((__mmask64)a->k[0]));
}

// --- 8. Compares & tests to masks (63) ---
#define BUSTER_ISA_DEF_C128(op) \
    static void wf_isa_fn_##op(const WfIsaArgs* a, WfIsaOut* o) \
    { \
        o->scalar = (uint64_t)op(wf_isa_ld128(a->v[0]), wf_isa_ld128(a->v[1])); \
    }

#define BUSTER_ISA_DEF_KC128(op, ktype) \
    static void wf_isa_fn_##op(const WfIsaArgs* a, WfIsaOut* o) \
    { \
        o->scalar = (uint64_t)op((ktype)a->k[0], wf_isa_ld128(a->v[0]), wf_isa_ld128(a->v[1])); \
    }

#define BUSTER_ISA_DEF_C256(op) \
    static void wf_isa_fn_##op(const WfIsaArgs* a, WfIsaOut* o) \
    { \
        o->scalar = (uint64_t)op(wf_isa_ld256(a->v[0]), wf_isa_ld256(a->v[1])); \
    }

#define BUSTER_ISA_DEF_KC256(op, ktype) \
    static void wf_isa_fn_##op(const WfIsaArgs* a, WfIsaOut* o) \
    { \
        o->scalar = (uint64_t)op((ktype)a->k[0], wf_isa_ld256(a->v[0]), wf_isa_ld256(a->v[1])); \
    }

#define BUSTER_ISA_DEF_C512(op) \
    static void wf_isa_fn_##op(const WfIsaArgs* a, WfIsaOut* o) \
    { \
        o->scalar = (uint64_t)op(wf_isa_ld512(a->v[0]), wf_isa_ld512(a->v[1])); \
    }

#define BUSTER_ISA_DEF_KC512(op, ktype) \
    static void wf_isa_fn_##op(const WfIsaArgs* a, WfIsaOut* o) \
    { \
        o->scalar = (uint64_t)op((ktype)a->k[0], wf_isa_ld512(a->v[0]), wf_isa_ld512(a->v[1])); \
    }

BUSTER_ISA_DEF_C128(_mm_cmpeq_epi8_mask)
BUSTER_ISA_DEF_KC128(_mm_mask_cmpeq_epi8_mask, __mmask16)
BUSTER_ISA_DEF_C128(_mm_cmplt_epu8_mask)
BUSTER_ISA_DEF_C128(_mm_cmple_epu8_mask)
BUSTER_ISA_DEF_C128(_mm_cmpeq_epi32_mask)
BUSTER_ISA_DEF_C128(_mm_test_epi8_mask)
BUSTER_ISA_DEF_KC128(_mm_mask_test_epi8_mask, __mmask16)
BUSTER_ISA_DEF_C256(_mm256_cmpeq_epi8_mask)
BUSTER_ISA_DEF_KC256(_mm256_mask_cmpeq_epi8_mask, __mmask32)
BUSTER_ISA_DEF_C256(_mm256_cmpneq_epi8_mask)
BUSTER_ISA_DEF_KC256(_mm256_mask_cmpneq_epi8_mask, __mmask32)
BUSTER_ISA_DEF_C256(_mm256_cmplt_epu8_mask)
BUSTER_ISA_DEF_KC256(_mm256_mask_cmple_epu8_mask, __mmask32)
BUSTER_ISA_DEF_C256(_mm256_cmpeq_epi32_mask)
BUSTER_ISA_DEF_C256(_mm256_cmpeq_epi64_mask)
BUSTER_ISA_DEF_C512(_mm512_cmpeq_epi8_mask)
BUSTER_ISA_DEF_KC512(_mm512_mask_cmpeq_epi8_mask, __mmask64)
BUSTER_ISA_DEF_C512(_mm512_cmpeq_epu8_mask)
BUSTER_ISA_DEF_C512(_mm512_cmpneq_epi8_mask)
BUSTER_ISA_DEF_KC512(_mm512_mask_cmpneq_epi8_mask, __mmask64)
BUSTER_ISA_DEF_C512(_mm512_cmpneq_epu8_mask)
BUSTER_ISA_DEF_KC512(_mm512_mask_cmpneq_epu8_mask, __mmask64)
BUSTER_ISA_DEF_C512(_mm512_cmpgt_epi8_mask)
BUSTER_ISA_DEF_C512(_mm512_cmpgt_epu8_mask)
BUSTER_ISA_DEF_KC512(_mm512_mask_cmpgt_epu8_mask, __mmask64)
BUSTER_ISA_DEF_C512(_mm512_cmplt_epu8_mask)
BUSTER_ISA_DEF_KC512(_mm512_mask_cmplt_epu8_mask, __mmask64)
BUSTER_ISA_DEF_C512(_mm512_cmple_epu8_mask)
BUSTER_ISA_DEF_KC512(_mm512_mask_cmple_epu8_mask, __mmask64)
BUSTER_ISA_DEF_C512(_mm512_cmpge_epu8_mask)
BUSTER_ISA_DEF_KC512(_mm512_mask_cmpge_epu8_mask, __mmask64)
BUSTER_ISA_DEF_C512(_mm512_cmpneq_epi16_mask)
BUSTER_ISA_DEF_C512(_mm512_cmpeq_epi32_mask)
BUSTER_ISA_DEF_KC512(_mm512_mask_cmpeq_epi32_mask, __mmask16)
BUSTER_ISA_DEF_C512(_mm512_cmpneq_epi32_mask)
BUSTER_ISA_DEF_KC512(_mm512_mask_cmpneq_epi32_mask, __mmask16)
BUSTER_ISA_DEF_KC512(_mm512_mask_cmpneq_epu32_mask, __mmask16)
BUSTER_ISA_DEF_C512(_mm512_cmpgt_epi32_mask)
BUSTER_ISA_DEF_KC512(_mm512_mask_cmpgt_epi32_mask, __mmask16)
BUSTER_ISA_DEF_KC512(_mm512_mask_cmpge_epi32_mask, __mmask16)
BUSTER_ISA_DEF_C512(_mm512_cmpgt_epu32_mask)
BUSTER_ISA_DEF_KC512(_mm512_mask_cmpgt_epu32_mask, __mmask16)
BUSTER_ISA_DEF_C512(_mm512_cmplt_epu32_mask)
BUSTER_ISA_DEF_KC512(_mm512_mask_cmplt_epu32_mask, __mmask16)
BUSTER_ISA_DEF_KC512(_mm512_mask_cmple_epu32_mask, __mmask16)
BUSTER_ISA_DEF_C512(_mm512_cmpge_epu32_mask)
BUSTER_ISA_DEF_KC512(_mm512_mask_cmpge_epu32_mask, __mmask16)
BUSTER_ISA_DEF_C512(_mm512_cmpeq_epi64_mask)
BUSTER_ISA_DEF_KC512(_mm512_mask_cmpeq_epi64_mask, __mmask8)
BUSTER_ISA_DEF_C512(_mm512_cmpneq_epi64_mask)
BUSTER_ISA_DEF_KC512(_mm512_mask_cmpneq_epi64_mask, __mmask8)
BUSTER_ISA_DEF_C512(_mm512_cmpneq_epu64_mask)
BUSTER_ISA_DEF_KC512(_mm512_mask_cmple_epi64_mask, __mmask8)
BUSTER_ISA_DEF_C512(_mm512_cmpge_epu64_mask)
BUSTER_ISA_DEF_KC512(_mm512_mask_cmplt_epu64_mask, __mmask8)
BUSTER_ISA_DEF_C512(_mm512_test_epi8_mask)
BUSTER_ISA_DEF_KC512(_mm512_mask_test_epi8_mask, __mmask64)
BUSTER_ISA_DEF_C512(_mm512_testn_epi8_mask)
BUSTER_ISA_DEF_KC512(_mm512_mask_testn_epi8_mask, __mmask64)
BUSTER_ISA_DEF_C512(_mm512_test_epi16_mask)
BUSTER_ISA_DEF_C512(_mm512_test_epi32_mask)
BUSTER_ISA_DEF_KC512(_mm512_mask_test_epi32_mask, __mmask16)
BUSTER_ISA_DEF_C256(_mm256_testn_epi32_mask)
BUSTER_ISA_DEF_C256(_mm256_testn_epi64_mask)
BUSTER_ISA_DEF_C256(_mm256_test_epi64_mask)
BUSTER_ISA_DEF_KC256(_mm256_mask_test_epi64_mask, __mmask8)
BUSTER_ISA_DEF_C512(_mm512_testn_epi32_mask)
BUSTER_ISA_DEF_KC512(_mm512_mask_testn_epi32_mask, __mmask16)
BUSTER_ISA_DEF_C512(_mm512_test_epi64_mask)
BUSTER_ISA_DEF_C512(_mm512_testn_epi64_mask)

// --- 9. Truncations & zero-extensions (11) ---
static void wf_isa_fn__mm256_cvtepi16_epi8(const WfIsaArgs* a, WfIsaOut* o)
{
    wf_isa_st128(o, _mm256_cvtepi16_epi8(wf_isa_ld256(a->v[0])));
}

static void wf_isa_fn__mm512_cvtepi16_epi8(const WfIsaArgs* a, WfIsaOut* o)
{
    wf_isa_st256(o, _mm512_cvtepi16_epi8(wf_isa_ld512(a->v[0])));
}

static void wf_isa_fn__mm512_cvtepi32_epi16(const WfIsaArgs* a, WfIsaOut* o)
{
    wf_isa_st256(o, _mm512_cvtepi32_epi16(wf_isa_ld512(a->v[0])));
}

static void wf_isa_fn__mm512_cvtepi32_epi8(const WfIsaArgs* a, WfIsaOut* o)
{
    wf_isa_st128(o, _mm512_cvtepi32_epi8(wf_isa_ld512(a->v[0])));
}

static void wf_isa_fn__mm512_cvtepi64_epi8(const WfIsaArgs* a, WfIsaOut* o)
{
    wf_isa_st128(o, _mm512_cvtepi64_epi8(wf_isa_ld512(a->v[0])));
}

static void wf_isa_fn__mm512_cvtepi64_epi32(const WfIsaArgs* a, WfIsaOut* o)
{
    wf_isa_st256(o, _mm512_cvtepi64_epi32(wf_isa_ld512(a->v[0])));
}

static void wf_isa_fn__mm512_cvtepu8_epi16(const WfIsaArgs* a, WfIsaOut* o)
{
    wf_isa_st512(o, _mm512_cvtepu8_epi16(wf_isa_ld256(a->v[0])));
}

static void wf_isa_fn__mm512_cvtepu8_epi32(const WfIsaArgs* a, WfIsaOut* o)
{
    wf_isa_st512(o, _mm512_cvtepu8_epi32(wf_isa_ld128(a->v[0])));
}

static void wf_isa_fn__mm512_maskz_cvtepu8_epi32(const WfIsaArgs* a, WfIsaOut* o)
{
    wf_isa_st512(o, _mm512_maskz_cvtepu8_epi32((__mmask16)a->k[0], wf_isa_ld128(a->v[0])));
}

static void wf_isa_fn__mm512_cvtepu8_epi64(const WfIsaArgs* a, WfIsaOut* o)
{
    wf_isa_st512(o, _mm512_cvtepu8_epi64(wf_isa_ld128(a->v[0])));
}

static void wf_isa_fn__mm512_cvtepu16_epi32(const WfIsaArgs* a, WfIsaOut* o)
{
    wf_isa_st512(o, _mm512_cvtepu16_epi32(wf_isa_ld256(a->v[0])));
}

static void wf_isa_fn__mm512_cvtepu16_epi64(const WfIsaArgs* a, WfIsaOut* o)
{
    wf_isa_st512(o, _mm512_cvtepu16_epi64(wf_isa_ld128(a->v[0])));
}

static void wf_isa_fn__mm512_cvtepu32_epi64(const WfIsaArgs* a, WfIsaOut* o)
{
    wf_isa_st512(o, _mm512_cvtepu32_epi64(wf_isa_ld256(a->v[0])));
}

// --- 10. Shuffles, permutes, compress, expand, reductions (29) ---
BUSTER_ISA_DEF_B512(_mm512_shuffle_epi8)
BUSTER_ISA_DEF_VKB512(_mm512_mask_shuffle_epi8, __mmask64)
BUSTER_ISA_DEF_B512(_mm512_unpacklo_epi64)
BUSTER_ISA_DEF_B512(_mm512_unpackhi_epi64)

static void wf_isa_fn__mm512_shuffle_i32x4(const WfIsaArgs* a, WfIsaOut* o)
{
    const __m512i va = wf_isa_ld512(a->v[0]);
    const __m512i vb = wf_isa_ld512(a->v[1]);
    __m512i r = _mm512_setzero_si512();
#define BUSTER_ISA_SH32X4(imm) _mm512_shuffle_i32x4(va, vb, (imm))
    switch (a->imm & 0xFFu)
    {
        BUSTER_ISA_CASE256(BUSTER_ISA_SH32X4);
        default: break;
    }
#undef BUSTER_ISA_SH32X4
    wf_isa_st512(o, r);
}

static void wf_isa_fn__mm512_shuffle_i64x2(const WfIsaArgs* a, WfIsaOut* o)
{
    const __m512i va = wf_isa_ld512(a->v[0]);
    const __m512i vb = wf_isa_ld512(a->v[1]);
    __m512i r = _mm512_setzero_si512();
#define BUSTER_ISA_SH64X2(imm) _mm512_shuffle_i64x2(va, vb, (imm))
    switch (a->imm & 0xFFu)
    {
        BUSTER_ISA_CASE256(BUSTER_ISA_SH64X2);
        default: break;
    }
#undef BUSTER_ISA_SH64X2
    wf_isa_st512(o, r);
}

static void wf_isa_fn__mm512_alignr_epi32(const WfIsaArgs* a, WfIsaOut* o)
{
    const __m512i va = wf_isa_ld512(a->v[0]);
    const __m512i vb = wf_isa_ld512(a->v[1]);
    __m512i r = _mm512_setzero_si512();
#define BUSTER_ISA_ALR32(imm) _mm512_alignr_epi32(va, vb, (imm))
    switch (a->imm & 31u)
    {
        BUSTER_ISA_CASE16(0, BUSTER_ISA_ALR32);
        BUSTER_ISA_CASE16(16, BUSTER_ISA_ALR32);
        default: break;
    }
#undef BUSTER_ISA_ALR32
    wf_isa_st512(o, r);
}

BUSTER_ISA_DEF_B512(_mm512_permutexvar_epi8)
BUSTER_ISA_DEF_VKB512(_mm512_mask_permutexvar_epi8, __mmask64)
BUSTER_ISA_DEF_VKB512(_mm512_mask_permutexvar_epi32, __mmask16)
BUSTER_ISA_DEF_B512(_mm512_permutexvar_epi16)
BUSTER_ISA_DEF_KB512(_mm512_maskz_permutexvar_epi8, __mmask64)

static void wf_isa_fn__mm512_permutex2var_epi8(const WfIsaArgs* a, WfIsaOut* o)
{
    wf_isa_st512(o, _mm512_permutex2var_epi8(wf_isa_ld512(a->v[0]), wf_isa_ld512(a->v[1]), wf_isa_ld512(a->v[2])));
}

static void wf_isa_fn__mm512_maskz_permutex2var_epi8(const WfIsaArgs* a, WfIsaOut* o)
{
    wf_isa_st512(o, _mm512_maskz_permutex2var_epi8((__mmask64)a->k[0], wf_isa_ld512(a->v[0]), wf_isa_ld512(a->v[1]), wf_isa_ld512(a->v[2])));
}

static void wf_isa_fn__mm256_maskz_permutex2var_epi8(const WfIsaArgs* a, WfIsaOut* o)
{
    wf_isa_st256(o, _mm256_maskz_permutex2var_epi8((__mmask32)a->k[0], wf_isa_ld256(a->v[0]), wf_isa_ld256(a->v[1]), wf_isa_ld256(a->v[2])));
}

static void wf_isa_fn__mm256_permutexvar_epi16(const WfIsaArgs* a, WfIsaOut* o)
{
    wf_isa_st256(o, _mm256_permutexvar_epi16(wf_isa_ld256(a->v[0]), wf_isa_ld256(a->v[1])));
}

BUSTER_ISA_DEF_B512(_mm512_permutexvar_epi32)

static void wf_isa_fn__mm512_permutex2var_epi32(const WfIsaArgs* a, WfIsaOut* o)
{
    wf_isa_st512(o, _mm512_permutex2var_epi32(wf_isa_ld512(a->v[0]), wf_isa_ld512(a->v[1]), wf_isa_ld512(a->v[2])));
}

static void wf_isa_fn__mm_permutex2var_epi32(const WfIsaArgs* a, WfIsaOut* o)
{
    wf_isa_st128(o, _mm_permutex2var_epi32(wf_isa_ld128(a->v[0]), wf_isa_ld128(a->v[1]), wf_isa_ld128(a->v[2])));
}

static void wf_isa_fn__mm512_permutex2var_epi64(const WfIsaArgs* a, WfIsaOut* o)
{
    wf_isa_st512(o, _mm512_permutex2var_epi64(wf_isa_ld512(a->v[0]), wf_isa_ld512(a->v[1]), wf_isa_ld512(a->v[2])));
}

BUSTER_ISA_DEF_KU512(_mm512_maskz_compress_epi8, __mmask64)
BUSTER_ISA_DEF_KU512(_mm512_maskz_compress_epi32, __mmask16)
BUSTER_ISA_DEF_VKU512(_mm512_mask_compress_epi32, __mmask16)

static void wf_isa_fn__mm_maskz_compress_epi32(const WfIsaArgs* a, WfIsaOut* o)
{
    wf_isa_st128(o, _mm_maskz_compress_epi32((__mmask8)a->k[0], wf_isa_ld128(a->v[0])));
}

static void wf_isa_fn__mm256_maskz_compress_epi64(const WfIsaArgs* a, WfIsaOut* o)
{
    wf_isa_st256(o, _mm256_maskz_compress_epi64((__mmask8)a->k[0], wf_isa_ld256(a->v[0])));
}

static void wf_isa_fn__mm256_mask_compress_epi64(const WfIsaArgs* a, WfIsaOut* o)
{
    wf_isa_st256(o, _mm256_mask_compress_epi64(wf_isa_ld256(a->v[0]), (__mmask8)a->k[0], wf_isa_ld256(a->v[1])));
}

BUSTER_ISA_DEF_KU512(_mm512_maskz_compress_epi64, __mmask8)
BUSTER_ISA_DEF_VKU512(_mm512_mask_compress_epi64, __mmask8)
BUSTER_ISA_DEF_KU512(_mm512_maskz_expand_epi32, __mmask16)
BUSTER_ISA_DEF_KU512(_mm512_maskz_conflict_epi32, __mmask16)

// The low half of v0 through the matrices in the next one.
static void wf_isa_fn__mm_gf2p8affine_epi64_epi8(const WfIsaArgs* a, WfIsaOut* o)
{
    const __m128i x = wf_isa_ld128(a->v[0]);
    const __m128i matrix = wf_isa_ld128(a->v[0] + 16);
    __m128i r = _mm_setzero_si128();
    switch (a->imm)
    {
        case 0u: r = _mm_gf2p8affine_epi64_epi8(x, matrix, 0); break;
        case 1u: r = _mm_gf2p8affine_epi64_epi8(x, matrix, 1); break;
        case 255u: r = _mm_gf2p8affine_epi64_epi8(x, matrix, 255); break;
        default: r = _mm_gf2p8affine_epi64_epi8(x, matrix, 0x63); break;
    }
    wf_isa_st128(o, r);
}

static void wf_isa_fn__mm512_reduce_add_epi32(const WfIsaArgs* a, WfIsaOut* o)
{
    o->scalar = (uint64_t)(uint32_t)_mm512_reduce_add_epi32(wf_isa_ld512(a->v[0]));
}

static void wf_isa_fn__mm512_reduce_add_epi64(const WfIsaArgs* a, WfIsaOut* o)
{
    o->scalar = (uint64_t)_mm512_reduce_add_epi64(wf_isa_ld512(a->v[0]));
}

static void wf_isa_fn__mm512_reduce_max_epu32(const WfIsaArgs* a, WfIsaOut* o)
{
    o->scalar = (uint64_t)_mm512_reduce_max_epu32(wf_isa_ld512(a->v[0]));
}

static void wf_isa_fn__mm512_reduce_min_epu32(const WfIsaArgs* a, WfIsaOut* o)
{
    o->scalar = (uint64_t)_mm512_reduce_min_epu32(wf_isa_ld512(a->v[0]));
}

static void wf_isa_fn__mm512_reduce_or_epi32(const WfIsaArgs* a, WfIsaOut* o)
{
    o->scalar = (uint64_t)(uint32_t)_mm512_reduce_or_epi32(wf_isa_ld512(a->v[0]));
}

static void wf_isa_fn__mm512_reduce_or_epi64(const WfIsaArgs* a, WfIsaOut* o)
{
    o->scalar = (uint64_t)_mm512_reduce_or_epi64(wf_isa_ld512(a->v[0]));
}

// Explicit 16B AES-NI vs 64B VAES multi-round hash agreement check (matching compiler/intern.c's 4-lane pattern).
#if defined(BUSTER_ISA_TEST_REF)
void wf_isa_aes_hash_ref(const uint8_t* data, size_t len, uint8_t out16[64], uint8_t out64[64])
#else
void wf_isa_aes_hash_emu(const uint8_t* data, size_t len, uint8_t out16[64], uint8_t out64[64])
#endif
{
    const __m128i k128 = _mm_set_epi64x((long long)UINT64_C(0x9E3779B97F4A7C15), (long long)UINT64_C(0xBF58476D1CE4E5B9));
    const __m512i k512 = _mm512_broadcast_i32x4(k128);
    __m128i s0 = _mm_set1_epi64x((long long)len);
    __m128i s1 = _mm_set1_epi64x((long long)(len ^ UINT64_C(0x1122334455667788)));
    __m128i s2 = _mm_set1_epi64x((long long)(len ^ UINT64_C(0x99AABBCCDDEEFF00)));
    __m128i s3 = _mm_set1_epi64x((long long)(len ^ UINT64_C(0x0123456789ABCDEF)));
    uint8_t init_buf[64] __attribute__((aligned(64)));
    _mm_storeu_si128((__m128i*)(void*)(init_buf + 0), s0);
    _mm_storeu_si128((__m128i*)(void*)(init_buf + 16), s1);
    _mm_storeu_si128((__m128i*)(void*)(init_buf + 32), s2);
    _mm_storeu_si128((__m128i*)(void*)(init_buf + 48), s3);
    __m512i s512 = _mm512_load_si512((const void*)init_buf);
    for (size_t off = 0u; off < len; off += 64u)
    {
        const size_t rem = len - off;
        const __mmask64 km = rem >= 64u ? ~UINT64_C(0) : ((UINT64_C(1) << rem) - UINT64_C(1));
        const __m512i blk = _mm512_maskz_loadu_epi8(km, (const void*)(data + off));
        uint8_t bbuf[64] __attribute__((aligned(64)));
        _mm512_store_si512((void*)bbuf, blk);
        s0 = _mm_aesenc_si128(_mm_xor_si128(s0, _mm_loadu_si128((const __m128i*)(const void*)(bbuf + 0))), k128);
        s1 = _mm_aesenc_si128(_mm_xor_si128(s1, _mm_loadu_si128((const __m128i*)(const void*)(bbuf + 16))), k128);
        s2 = _mm_aesenc_si128(_mm_xor_si128(s2, _mm_loadu_si128((const __m128i*)(const void*)(bbuf + 32))), k128);
        s3 = _mm_aesenc_si128(_mm_xor_si128(s3, _mm_loadu_si128((const __m128i*)(const void*)(bbuf + 48))), k128);
        s512 = _mm512_aesenc_epi128(_mm512_xor_si512(s512, blk), k512);
    }
    s0 = _mm_aesenc_si128(s0, k128);
    s1 = _mm_aesenc_si128(s1, k128);
    s2 = _mm_aesenc_si128(s2, k128);
    s3 = _mm_aesenc_si128(s3, k128);
    s512 = _mm512_aesenc_epi128(s512, k512);
    _mm_storeu_si128((__m128i*)(void*)(out16 + 0), s0);
    _mm_storeu_si128((__m128i*)(void*)(out16 + 16), s1);
    _mm_storeu_si128((__m128i*)(void*)(out16 + 32), s2);
    _mm_storeu_si128((__m128i*)(void*)(out16 + 48), s3);
    _mm512_storeu_si512((void*)out64, s512);
}

#define BUSTER_ISA_ROW(op, kind, mbits, lbytes, obytes, flg) { #op, wf_isa_fn_##op, (uint8_t)(kind), (uint8_t)(mbits), (uint8_t)(lbytes), (uint8_t)(obytes), (uint8_t)(flg) }

#if defined(BUSTER_ISA_TEST_REF)
const WfIsaEntry wf_isa_entries_ref[] = {
#else
const WfIsaEntry wf_isa_entries_emu[] = {
#endif
    // 1. Mask & scalar conversions (15)
    BUSTER_ISA_ROW(_cvtu32_mask8, WF_ISA_K_MASK_UNARY, 8, 0, 0, 0),
    BUSTER_ISA_ROW(_cvtu32_mask32, WF_ISA_K_MASK_UNARY, 32, 0, 0, 0),
    BUSTER_ISA_ROW(_cvtmask32_u32, WF_ISA_K_MASK_UNARY, 32, 0, 0, 0),
    BUSTER_ISA_ROW(_cvtu64_mask64, WF_ISA_K_MASK_UNARY, 64, 0, 0, 0),
    BUSTER_ISA_ROW(_cvtmask64_u64, WF_ISA_K_MASK_UNARY, 64, 0, 0, 0),
    BUSTER_ISA_ROW(_mm512_kand, WF_ISA_K_MASK_BINARY, 16, 0, 0, 0),
    BUSTER_ISA_ROW(_kand_mask16, WF_ISA_K_MASK_BINARY, 16, 0, 0, 0),
    BUSTER_ISA_ROW(_mm512_kandn, WF_ISA_K_MASK_BINARY, 16, 0, 0, 0),
    BUSTER_ISA_ROW(_kandn_mask16, WF_ISA_K_MASK_BINARY, 16, 0, 0, 0),
    BUSTER_ISA_ROW(_mm512_kor, WF_ISA_K_MASK_BINARY, 16, 0, 0, 0),
    BUSTER_ISA_ROW(_kor_mask16, WF_ISA_K_MASK_BINARY, 16, 0, 0, 0),
    BUSTER_ISA_ROW(_mm512_knot, WF_ISA_K_MASK_UNARY, 16, 0, 0, 0),
    BUSTER_ISA_ROW(_knot_mask16, WF_ISA_K_MASK_UNARY, 16, 0, 0, 0),
    BUSTER_ISA_ROW(_knot_mask8, WF_ISA_K_MASK_UNARY, 8, 0, 0, 0),
    BUSTER_ISA_ROW(_kand_mask8, WF_ISA_K_MASK_BINARY, 8, 0, 0, 0),
    BUSTER_ISA_ROW(_kadd_mask8, WF_ISA_K_MASK_BINARY, 8, 0, 0, 0),
    BUSTER_ISA_ROW(_kandn_mask64, WF_ISA_K_MASK_BINARY, 64, 0, 0, 0),
    BUSTER_ISA_ROW(_kor_mask64, WF_ISA_K_MASK_BINARY, 64, 0, 0, 0),
    BUSTER_ISA_ROW(_kortestz_mask64_u8, WF_ISA_K_MASK_BINARY, 64, 0, 0, 0),
    BUSTER_ISA_ROW(_mm512_kunpackb, WF_ISA_K_MASK_BINARY, 16, 0, 0, 0),
    BUSTER_ISA_ROW(_mm512_kunpackw, WF_ISA_K_MASK_BINARY, 32, 0, 0, 0),
    BUSTER_ISA_ROW(_mm512_kunpackd, WF_ISA_K_MASK_BINARY, 64, 0, 0, 0),
    // 2. Constructors, broadcasts, casts, extracts, inserts (24)
    BUSTER_ISA_ROW(_mm512_setzero_si512, WF_ISA_K_VOID_V, 0, 0, 64, 0),
    BUSTER_ISA_ROW(_mm512_undefined_epi32, WF_ISA_K_VOID_V, 0, 0, 0, BUSTER_ISA_F_UNDEF),
    BUSTER_ISA_ROW(_mm512_set1_epi8, WF_ISA_K_SCALAR_V, 0, 1, 64, 0),
    BUSTER_ISA_ROW(_mm512_set1_epi16, WF_ISA_K_SCALAR_V, 0, 2, 64, 0),
    BUSTER_ISA_ROW(_mm512_set1_epi32, WF_ISA_K_SCALAR_V, 0, 4, 64, 0),
    BUSTER_ISA_ROW(_mm512_set1_epi64, WF_ISA_K_SCALAR_V, 0, 8, 64, 0),
    BUSTER_ISA_ROW(_mm512_maskz_set1_epi8, WF_ISA_K_MASK_SCALAR_V, 64, 1, 64, 0),
    BUSTER_ISA_ROW(_mm512_mask_set1_epi8, WF_ISA_K_VM_SCALAR_V, 64, 1, 64, 0),
    BUSTER_ISA_ROW(_mm512_mask_set1_epi32, WF_ISA_K_VM_SCALAR_V, 16, 4, 64, 0),
    BUSTER_ISA_ROW(_mm512_set_epi8, WF_ISA_K_SET_LANES, 0, 1, 64, 0),
    BUSTER_ISA_ROW(_mm512_set_epi16, WF_ISA_K_SET_LANES, 0, 2, 64, 0),
    BUSTER_ISA_ROW(_mm512_set_epi64, WF_ISA_K_SET_LANES, 0, 8, 64, 0),
    BUSTER_ISA_ROW(_mm512_setr_epi32, WF_ISA_K_SET_LANES, 0, 4, 64, 0),
    BUSTER_ISA_ROW(_mm512_setr_epi64, WF_ISA_K_SET_LANES, 0, 8, 64, 0),
    BUSTER_ISA_ROW(_mm512_castsi128_si512, WF_ISA_K_UNARY_V, 0, 0, 16, 0),
    BUSTER_ISA_ROW(_mm512_zextsi128_si512, WF_ISA_K_UNARY_V, 0, 0, 64, 0),
    BUSTER_ISA_ROW(_mm512_castsi256_si512, WF_ISA_K_UNARY_V, 0, 0, 32, 0),
    BUSTER_ISA_ROW(_mm512_castsi512_si128, WF_ISA_K_UNARY_V, 0, 0, 16, 0),
    BUSTER_ISA_ROW(_mm512_castsi512_si256, WF_ISA_K_UNARY_V, 0, 0, 32, 0),
    BUSTER_ISA_ROW(_mm512_broadcast_i32x4, WF_ISA_K_UNARY_V, 0, 0, 64, 0),
    BUSTER_ISA_ROW(_mm512_broadcast_i64x4, WF_ISA_K_UNARY_V, 0, 0, 64, 0),
    BUSTER_ISA_ROW(_mm512_extracti32x4_epi32, WF_ISA_K_EXT_128, 0, 0, 16, 0),
    BUSTER_ISA_ROW(_mm512_extracti64x4_epi64, WF_ISA_K_EXT_256, 0, 0, 32, 0),
    BUSTER_ISA_ROW(_mm512_inserti64x4, WF_ISA_K_INS_256, 0, 0, 64, 0),
    // 3. Loads & Stores (17)
    BUSTER_ISA_ROW(_mm512_load_si512, WF_ISA_K_LOAD, 0, 64, 64, BUSTER_ISA_F_ALIGNED64),
    BUSTER_ISA_ROW(_mm512_loadu_si512, WF_ISA_K_LOAD, 0, 64, 64, 0),
    BUSTER_ISA_ROW(_mm512_store_si512, WF_ISA_K_STORE, 0, 64, 64, BUSTER_ISA_F_ALIGNED64),
    BUSTER_ISA_ROW(_mm512_storeu_si512, WF_ISA_K_STORE, 0, 64, 64, 0),
    BUSTER_ISA_ROW(_mm_maskz_loadu_epi8, WF_ISA_K_MASK_LOAD, 16, 1, 16, 0),
    BUSTER_ISA_ROW(_mm256_maskz_loadu_epi8, WF_ISA_K_MASK_LOAD, 32, 1, 32, 0),
    BUSTER_ISA_ROW(_mm512_maskz_loadu_epi8, WF_ISA_K_MASK_LOAD, 64, 1, 64, 0),
    BUSTER_ISA_ROW(_mm_mask_storeu_epi8, WF_ISA_K_MASK_STORE, 16, 1, 16, 0),
    BUSTER_ISA_ROW(_mm512_mask_storeu_epi8, WF_ISA_K_MASK_STORE, 64, 1, 64, 0),
    BUSTER_ISA_ROW(_mm512_mask_storeu_epi16, WF_ISA_K_MASK_STORE, 32, 2, 64, 0),
    BUSTER_ISA_ROW(_mm512_maskz_loadu_epi32, WF_ISA_K_MASK_LOAD, 16, 4, 64, 0),
    BUSTER_ISA_ROW(_mm512_maskz_load_epi32, WF_ISA_K_MASK_LOAD, 16, 4, 64, BUSTER_ISA_F_ALIGNED64),
    BUSTER_ISA_ROW(_mm512_mask_loadu_epi32, WF_ISA_K_VM_LOAD, 16, 4, 64, 0),
    BUSTER_ISA_ROW(_mm512_mask_storeu_epi32, WF_ISA_K_MASK_STORE, 16, 4, 64, 0),
    BUSTER_ISA_ROW(_mm256_mask_storeu_epi32, WF_ISA_K_MASK_STORE, 8, 4, 32, 0),
    BUSTER_ISA_ROW(_mm512_mask_store_epi32, WF_ISA_K_MASK_STORE, 16, 4, 64, BUSTER_ISA_F_ALIGNED64),
    BUSTER_ISA_ROW(_mm512_maskz_loadu_epi64, WF_ISA_K_MASK_LOAD, 8, 8, 64, 0),
    BUSTER_ISA_ROW(_mm512_mask_storeu_epi64, WF_ISA_K_MASK_STORE, 8, 8, 64, 0),
    // 4. Bitwise, arithmetic, saturating, min/max, mul, popcnt, AES, ternlog (42)
    BUSTER_ISA_ROW(_mm512_and_si512, WF_ISA_K_BINARY_V, 0, 0, 64, 0),
    BUSTER_ISA_ROW(_mm512_maskz_and_epi32, WF_ISA_K_MASK_BINARY_V, 16, 0, 64, 0),
    BUSTER_ISA_ROW(_mm512_andnot_si512, WF_ISA_K_BINARY_V, 0, 0, 64, 0),
    BUSTER_ISA_ROW(_mm512_or_si512, WF_ISA_K_BINARY_V, 0, 0, 64, 0),
    BUSTER_ISA_ROW(_mm512_mask_or_epi32, WF_ISA_K_VM_BINARY_V, 16, 0, 64, 0),
    BUSTER_ISA_ROW(_mm512_mask_or_epi64, WF_ISA_K_VM_BINARY_V, 8, 0, 64, 0),
    BUSTER_ISA_ROW(_mm512_maskz_or_epi64, WF_ISA_K_MASK_BINARY_V, 8, 0, 64, 0),
    BUSTER_ISA_ROW(_mm512_xor_si512, WF_ISA_K_BINARY_V, 0, 0, 64, 0),
    BUSTER_ISA_ROW(_mm512_ternarylogic_epi32, WF_ISA_K_TERNLOG, 0, 0, 64, 0),
    BUSTER_ISA_ROW(_mm512_ternarylogic_epi64, WF_ISA_K_TERNLOG, 0, 0, 64, 0),
    BUSTER_ISA_ROW(_mm512_add_epi8, WF_ISA_K_BINARY_V, 0, 0, 64, 0),
    BUSTER_ISA_ROW(_mm512_mask_add_epi8, WF_ISA_K_VM_BINARY_V, 64, 0, 64, 0),
    BUSTER_ISA_ROW(_mm512_maskz_add_epi8, WF_ISA_K_MASK_BINARY_V, 64, 0, 64, 0),
    BUSTER_ISA_ROW(_mm256_mask_add_epi8, WF_ISA_K_VM_BINARY_V, 32, 0, 32, 0),
    BUSTER_ISA_ROW(_mm_mask_add_epi8, WF_ISA_K_VM_BINARY_V, 16, 0, 16, 0),
    BUSTER_ISA_ROW(_mm512_add_epi16, WF_ISA_K_BINARY_V, 0, 0, 64, 0),
    BUSTER_ISA_ROW(_mm512_add_epi32, WF_ISA_K_BINARY_V, 0, 0, 64, 0),
    BUSTER_ISA_ROW(_mm512_mask_add_epi32, WF_ISA_K_VM_BINARY_V, 16, 0, 64, 0),
    BUSTER_ISA_ROW(_mm512_add_epi64, WF_ISA_K_BINARY_V, 0, 0, 64, 0),
    BUSTER_ISA_ROW(_mm512_sub_epi8, WF_ISA_K_BINARY_V, 0, 0, 64, 0),
    BUSTER_ISA_ROW(_mm512_mask_sub_epi8, WF_ISA_K_VM_BINARY_V, 64, 0, 64, 0),
    BUSTER_ISA_ROW(_mm_mask_sub_epi8, WF_ISA_K_VM_BINARY_V, 16, 0, 16, 0),
    BUSTER_ISA_ROW(_mm512_subs_epi8, WF_ISA_K_BINARY_V, 0, 0, 64, 0),
    BUSTER_ISA_ROW(_mm512_subs_epu8, WF_ISA_K_BINARY_V, 0, 0, 64, 0),
    BUSTER_ISA_ROW(_mm512_mask_subs_epu8, WF_ISA_K_VM_BINARY_V, 64, 0, 64, 0),
    BUSTER_ISA_ROW(_mm_mask_subs_epu8, WF_ISA_K_VM_BINARY_V, 16, 0, 16, 0),
    BUSTER_ISA_ROW(_mm512_sub_epi32, WF_ISA_K_BINARY_V, 0, 0, 64, 0),
    BUSTER_ISA_ROW(_mm512_sub_epi64, WF_ISA_K_BINARY_V, 0, 0, 64, 0),
    BUSTER_ISA_ROW(_mm512_max_epu8, WF_ISA_K_BINARY_V, 0, 0, 64, 0),
    BUSTER_ISA_ROW(_mm512_mask_max_epu8, WF_ISA_K_VM_BINARY_V, 64, 0, 64, 0),
    BUSTER_ISA_ROW(_mm512_min_epu8, WF_ISA_K_BINARY_V, 0, 0, 64, 0),
    BUSTER_ISA_ROW(_mm512_mask_min_epu8, WF_ISA_K_VM_BINARY_V, 64, 0, 64, 0),
    BUSTER_ISA_ROW(_mm512_max_epi32, WF_ISA_K_BINARY_V, 0, 0, 64, 0),
    BUSTER_ISA_ROW(_mm512_max_epu32, WF_ISA_K_BINARY_V, 0, 0, 64, 0),
    BUSTER_ISA_ROW(_mm512_mask_max_epu32, WF_ISA_K_VM_BINARY_V, 16, 0, 64, 0),
    BUSTER_ISA_ROW(_mm512_min_epu32, WF_ISA_K_BINARY_V, 0, 0, 64, 0),
    BUSTER_ISA_ROW(_mm512_min_epu64, WF_ISA_K_BINARY_V, 0, 0, 64, 0),
    BUSTER_ISA_ROW(_mm512_madd_epi16, WF_ISA_K_BINARY_V, 0, 0, 64, 0),
    BUSTER_ISA_ROW(_mm512_maddubs_epi16, WF_ISA_K_BINARY_V, 0, 0, 64, 0),
    BUSTER_ISA_ROW(_mm512_mullo_epi32, WF_ISA_K_BINARY_V, 0, 0, 64, 0),
    BUSTER_ISA_ROW(_mm_mullo_epi64, WF_ISA_K_BINARY_V, 0, 0, 16, 0),
    BUSTER_ISA_ROW(_mm512_mullo_epi64, WF_ISA_K_BINARY_V, 0, 0, 64, 0),
    BUSTER_ISA_ROW(_mm512_popcnt_epi8, WF_ISA_K_UNARY_V, 0, 0, 64, 0),
    BUSTER_ISA_ROW(_mm512_popcnt_epi16, WF_ISA_K_UNARY_V, 0, 0, 64, 0),
    BUSTER_ISA_ROW(_mm512_popcnt_epi64, WF_ISA_K_UNARY_V, 0, 0, 64, 0),
    BUSTER_ISA_ROW(_mm512_aesenc_epi128, WF_ISA_K_BINARY_V, 0, 0, 64, 0),
    // 5. Shifts & rotates (19)
    BUSTER_ISA_ROW(_mm512_slli_epi16, WF_ISA_K_SHIFT_IMM, 0, 2, 64, 0),
    BUSTER_ISA_ROW(_mm512_slli_epi32, WF_ISA_K_SHIFT_IMM, 0, 4, 64, 0),
    BUSTER_ISA_ROW(_mm512_slli_epi64, WF_ISA_K_SHIFT_IMM, 0, 8, 64, 0),
    BUSTER_ISA_ROW(_mm512_srli_epi16, WF_ISA_K_SHIFT_IMM, 0, 2, 64, 0),
    BUSTER_ISA_ROW(_mm512_srli_epi32, WF_ISA_K_SHIFT_IMM, 0, 4, 64, 0),
    BUSTER_ISA_ROW(_mm512_srli_epi64, WF_ISA_K_SHIFT_IMM, 0, 8, 64, 0),
    BUSTER_ISA_ROW(_mm512_srai_epi32, WF_ISA_K_SHIFT_IMM, 0, 4, 64, 0),
    BUSTER_ISA_ROW(_mm_sra_epi64, WF_ISA_K_BINARY_V, 0, 8, 16, BUSTER_ISA_F_SHIFT_VEC),
    BUSTER_ISA_ROW(_mm512_srai_epi64, WF_ISA_K_SHIFT_IMM, 0, 8, 64, 0),
    BUSTER_ISA_ROW(_mm512_maskz_srai_epi64, WF_ISA_K_MASK_SHIFT_IMM, 8, 8, 64, 0),
    BUSTER_ISA_ROW(_mm512_sllv_epi32, WF_ISA_K_BINARY_V, 0, 4, 64, BUSTER_ISA_F_SHIFT_VEC),
    BUSTER_ISA_ROW(_mm512_sllv_epi64, WF_ISA_K_BINARY_V, 0, 8, 64, BUSTER_ISA_F_SHIFT_VEC),
    BUSTER_ISA_ROW(_mm512_maskz_sllv_epi64, WF_ISA_K_MASK_BINARY_V, 8, 8, 64, BUSTER_ISA_F_SHIFT_VEC),
    BUSTER_ISA_ROW(_mm512_srlv_epi32, WF_ISA_K_BINARY_V, 0, 4, 64, BUSTER_ISA_F_SHIFT_VEC),
    BUSTER_ISA_ROW(_mm512_srlv_epi64, WF_ISA_K_BINARY_V, 0, 8, 64, BUSTER_ISA_F_SHIFT_VEC),
    BUSTER_ISA_ROW(_mm512_srav_epi32, WF_ISA_K_BINARY_V, 0, 4, 64, BUSTER_ISA_F_SHIFT_VEC),
    BUSTER_ISA_ROW(_mm512_rolv_epi32, WF_ISA_K_BINARY_V, 0, 4, 64, BUSTER_ISA_F_SHIFT_VEC),
    BUSTER_ISA_ROW(_mm512_rol_epi32, WF_ISA_K_ROL_IMM, 0, 4, 64, 0),
    BUSTER_ISA_ROW(_mm512_rol_epi64, WF_ISA_K_ROL_IMM, 0, 8, 64, 0),
    BUSTER_ISA_ROW(_mm512_bslli_epi128, WF_ISA_K_BSLLI_IMM, 0, 16, 64, 0),
    // 6. Gathers & FP scalar compare (4)
    BUSTER_ISA_ROW(_mm512_i32gather_epi32, WF_ISA_K_GATHER, 16, 4, 64, 0),
    BUSTER_ISA_ROW(_mm512_mask_i32gather_epi32, WF_ISA_K_MASK_GATHER, 16, 4, 64, 0),
    BUSTER_ISA_ROW(_mm512_mask_i32gather_epi64, WF_ISA_K_MASK_GATHER, 8, 8, 64, 0),
    BUSTER_ISA_ROW(_mm512_i32gather_epi64, WF_ISA_K_GATHER, 8, 8, 64, 0),
    BUSTER_ISA_ROW(_mm_cmp_sd_mask, WF_ISA_K_CMP_SD_MASK, 0, 8, 0, 0),
    // 7. Blends, masked moves, mask<->vec conversions (15)
    BUSTER_ISA_ROW(_mm512_mask_blend_epi8, WF_ISA_K_MASK_BINARY_V, 64, 0, 64, 0),
    BUSTER_ISA_ROW(_mm512_mask_blend_epi32, WF_ISA_K_MASK_BINARY_V, 16, 0, 64, 0),
    BUSTER_ISA_ROW(_mm512_mask_blend_epi64, WF_ISA_K_MASK_BINARY_V, 8, 0, 64, 0),
    BUSTER_ISA_ROW(_mm512_mask_mov_epi8, WF_ISA_K_VM_UNARY_V, 64, 0, 64, 0),
    BUSTER_ISA_ROW(_mm256_mask_mov_epi32, WF_ISA_K_VM_UNARY_V, 8, 0, 32, 0),
    BUSTER_ISA_ROW(_mm256_mask_mov_epi64, WF_ISA_K_VM_UNARY_V, 8, 0, 32, 0),
    BUSTER_ISA_ROW(_mm256_maskz_and_epi64, WF_ISA_K_MASK_BINARY_V, 8, 0, 32, 0),
    BUSTER_ISA_ROW(_mm512_maskz_mov_epi8, WF_ISA_K_MASK_UNARY_V, 64, 0, 64, 0),
    BUSTER_ISA_ROW(_mm_mask_mov_epi8, WF_ISA_K_VM_UNARY_V, 16, 0, 16, 0),
    BUSTER_ISA_ROW(_mm_maskz_mov_epi8, WF_ISA_K_MASK_UNARY_V, 16, 0, 16, 0),
    BUSTER_ISA_ROW(_mm512_mask_mov_epi32, WF_ISA_K_VM_UNARY_V, 16, 0, 64, 0),
    BUSTER_ISA_ROW(_mm512_maskz_mov_epi32, WF_ISA_K_MASK_UNARY_V, 16, 0, 64, 0),
    BUSTER_ISA_ROW(_mm512_mask_mov_epi64, WF_ISA_K_VM_UNARY_V, 8, 0, 64, 0),
    BUSTER_ISA_ROW(_mm512_maskz_mov_epi64, WF_ISA_K_MASK_UNARY_V, 8, 0, 64, 0),
    BUSTER_ISA_ROW(_mm_movepi8_mask, WF_ISA_K_UNARY_S, 0, 0, 0, 0),
    BUSTER_ISA_ROW(_mm512_movepi8_mask, WF_ISA_K_UNARY_S, 0, 0, 0, 0),
    BUSTER_ISA_ROW(_mm512_movepi32_mask, WF_ISA_K_UNARY_S, 0, 0, 0, 0),
    BUSTER_ISA_ROW(_mm512_movm_epi8, WF_ISA_K_MOVM, 64, 0, 64, 0),
    // 8. Compares & tests to masks (63)
    BUSTER_ISA_ROW(_mm_cmpeq_epi8_mask, WF_ISA_K_BINARY_S, 0, 0, 0, 0),
    BUSTER_ISA_ROW(_mm_mask_cmpeq_epi8_mask, WF_ISA_K_MASK_BINARY_S, 16, 0, 0, 0),
    BUSTER_ISA_ROW(_mm_cmplt_epu8_mask, WF_ISA_K_BINARY_S, 0, 0, 0, 0),
    BUSTER_ISA_ROW(_mm_cmple_epu8_mask, WF_ISA_K_BINARY_S, 0, 0, 0, 0),
    BUSTER_ISA_ROW(_mm_cmpeq_epi32_mask, WF_ISA_K_BINARY_S, 0, 0, 0, 0),
    BUSTER_ISA_ROW(_mm_test_epi8_mask, WF_ISA_K_BINARY_S, 0, 0, 0, 0),
    BUSTER_ISA_ROW(_mm_mask_test_epi8_mask, WF_ISA_K_MASK_BINARY_S, 16, 0, 0, 0),
    BUSTER_ISA_ROW(_mm256_cmpeq_epi8_mask, WF_ISA_K_BINARY_S, 0, 0, 0, 0),
    BUSTER_ISA_ROW(_mm256_mask_cmpeq_epi8_mask, WF_ISA_K_MASK_BINARY_S, 32, 0, 0, 0),
    BUSTER_ISA_ROW(_mm256_cmpneq_epi8_mask, WF_ISA_K_BINARY_S, 0, 0, 0, 0),
    BUSTER_ISA_ROW(_mm256_mask_cmpneq_epi8_mask, WF_ISA_K_MASK_BINARY_S, 32, 0, 0, 0),
    BUSTER_ISA_ROW(_mm256_cmplt_epu8_mask, WF_ISA_K_BINARY_S, 0, 0, 0, 0),
    BUSTER_ISA_ROW(_mm256_mask_cmple_epu8_mask, WF_ISA_K_MASK_BINARY_S, 32, 0, 0, 0),
    BUSTER_ISA_ROW(_mm256_cmpeq_epi32_mask, WF_ISA_K_BINARY_S, 0, 0, 0, 0),
    BUSTER_ISA_ROW(_mm256_cmpeq_epi64_mask, WF_ISA_K_BINARY_S, 0, 0, 0, 0),
    BUSTER_ISA_ROW(_mm512_cmpeq_epi8_mask, WF_ISA_K_BINARY_S, 0, 0, 0, 0),
    BUSTER_ISA_ROW(_mm512_mask_cmpeq_epi8_mask, WF_ISA_K_MASK_BINARY_S, 64, 0, 0, 0),
    BUSTER_ISA_ROW(_mm512_cmpeq_epu8_mask, WF_ISA_K_BINARY_S, 0, 0, 0, 0),
    BUSTER_ISA_ROW(_mm512_cmpneq_epi8_mask, WF_ISA_K_BINARY_S, 0, 0, 0, 0),
    BUSTER_ISA_ROW(_mm512_mask_cmpneq_epi8_mask, WF_ISA_K_MASK_BINARY_S, 64, 0, 0, 0),
    BUSTER_ISA_ROW(_mm512_cmpneq_epu8_mask, WF_ISA_K_BINARY_S, 0, 0, 0, 0),
    BUSTER_ISA_ROW(_mm512_mask_cmpneq_epu8_mask, WF_ISA_K_MASK_BINARY_S, 64, 0, 0, 0),
    BUSTER_ISA_ROW(_mm512_cmpgt_epi8_mask, WF_ISA_K_BINARY_S, 0, 0, 0, 0),
    BUSTER_ISA_ROW(_mm512_cmpgt_epu8_mask, WF_ISA_K_BINARY_S, 0, 0, 0, 0),
    BUSTER_ISA_ROW(_mm512_mask_cmpgt_epu8_mask, WF_ISA_K_MASK_BINARY_S, 64, 0, 0, 0),
    BUSTER_ISA_ROW(_mm512_cmplt_epu8_mask, WF_ISA_K_BINARY_S, 0, 0, 0, 0),
    BUSTER_ISA_ROW(_mm512_mask_cmplt_epu8_mask, WF_ISA_K_MASK_BINARY_S, 64, 0, 0, 0),
    BUSTER_ISA_ROW(_mm512_cmple_epu8_mask, WF_ISA_K_BINARY_S, 0, 0, 0, 0),
    BUSTER_ISA_ROW(_mm512_mask_cmple_epu8_mask, WF_ISA_K_MASK_BINARY_S, 64, 0, 0, 0),
    BUSTER_ISA_ROW(_mm512_cmpge_epu8_mask, WF_ISA_K_BINARY_S, 0, 0, 0, 0),
    BUSTER_ISA_ROW(_mm512_mask_cmpge_epu8_mask, WF_ISA_K_MASK_BINARY_S, 64, 0, 0, 0),
    BUSTER_ISA_ROW(_mm512_cmpneq_epi16_mask, WF_ISA_K_BINARY_S, 0, 0, 0, 0),
    BUSTER_ISA_ROW(_mm512_cmpeq_epi32_mask, WF_ISA_K_BINARY_S, 0, 0, 0, 0),
    BUSTER_ISA_ROW(_mm512_mask_cmpeq_epi32_mask, WF_ISA_K_MASK_BINARY_S, 16, 0, 0, 0),
    BUSTER_ISA_ROW(_mm512_cmpneq_epi32_mask, WF_ISA_K_BINARY_S, 0, 0, 0, 0),
    BUSTER_ISA_ROW(_mm512_mask_cmpneq_epi32_mask, WF_ISA_K_MASK_BINARY_S, 16, 0, 0, 0),
    BUSTER_ISA_ROW(_mm512_mask_cmpneq_epu32_mask, WF_ISA_K_MASK_BINARY_S, 16, 0, 0, 0),
    BUSTER_ISA_ROW(_mm512_cmpgt_epi32_mask, WF_ISA_K_BINARY_S, 0, 0, 0, 0),
    BUSTER_ISA_ROW(_mm512_mask_cmpgt_epi32_mask, WF_ISA_K_MASK_BINARY_S, 16, 0, 0, 0),
    BUSTER_ISA_ROW(_mm512_mask_cmpge_epi32_mask, WF_ISA_K_MASK_BINARY_S, 16, 0, 0, 0),
    BUSTER_ISA_ROW(_mm512_cmpgt_epu32_mask, WF_ISA_K_BINARY_S, 0, 0, 0, 0),
    BUSTER_ISA_ROW(_mm512_mask_cmpgt_epu32_mask, WF_ISA_K_MASK_BINARY_S, 16, 0, 0, 0),
    BUSTER_ISA_ROW(_mm512_cmplt_epu32_mask, WF_ISA_K_BINARY_S, 0, 0, 0, 0),
    BUSTER_ISA_ROW(_mm512_mask_cmplt_epu32_mask, WF_ISA_K_MASK_BINARY_S, 16, 0, 0, 0),
    BUSTER_ISA_ROW(_mm512_mask_cmple_epu32_mask, WF_ISA_K_MASK_BINARY_S, 16, 0, 0, 0),
    BUSTER_ISA_ROW(_mm512_cmpge_epu32_mask, WF_ISA_K_BINARY_S, 0, 0, 0, 0),
    BUSTER_ISA_ROW(_mm512_mask_cmpge_epu32_mask, WF_ISA_K_MASK_BINARY_S, 16, 0, 0, 0),
    BUSTER_ISA_ROW(_mm512_cmpeq_epi64_mask, WF_ISA_K_BINARY_S, 0, 0, 0, 0),
    BUSTER_ISA_ROW(_mm512_mask_cmpeq_epi64_mask, WF_ISA_K_MASK_BINARY_S, 8, 0, 0, 0),
    BUSTER_ISA_ROW(_mm512_cmpneq_epi64_mask, WF_ISA_K_BINARY_S, 0, 0, 0, 0),
    BUSTER_ISA_ROW(_mm512_mask_cmpneq_epi64_mask, WF_ISA_K_MASK_BINARY_S, 8, 0, 0, 0),
    BUSTER_ISA_ROW(_mm512_cmpneq_epu64_mask, WF_ISA_K_BINARY_S, 0, 0, 0, 0),
    BUSTER_ISA_ROW(_mm512_mask_cmple_epi64_mask, WF_ISA_K_MASK_BINARY_S, 8, 0, 0, 0),
    BUSTER_ISA_ROW(_mm512_cmpge_epu64_mask, WF_ISA_K_BINARY_S, 0, 0, 0, 0),
    BUSTER_ISA_ROW(_mm512_mask_cmplt_epu64_mask, WF_ISA_K_MASK_BINARY_S, 8, 0, 0, 0),
    BUSTER_ISA_ROW(_mm512_test_epi8_mask, WF_ISA_K_BINARY_S, 0, 0, 0, 0),
    BUSTER_ISA_ROW(_mm512_mask_test_epi8_mask, WF_ISA_K_MASK_BINARY_S, 64, 0, 0, 0),
    BUSTER_ISA_ROW(_mm512_testn_epi8_mask, WF_ISA_K_BINARY_S, 0, 0, 0, 0),
    BUSTER_ISA_ROW(_mm512_mask_testn_epi8_mask, WF_ISA_K_MASK_BINARY_S, 64, 0, 0, 0),
    BUSTER_ISA_ROW(_mm512_test_epi16_mask, WF_ISA_K_BINARY_S, 0, 0, 0, 0),
    BUSTER_ISA_ROW(_mm512_test_epi32_mask, WF_ISA_K_BINARY_S, 0, 0, 0, 0),
    BUSTER_ISA_ROW(_mm512_mask_test_epi32_mask, WF_ISA_K_MASK_BINARY_S, 16, 0, 0, 0),
    BUSTER_ISA_ROW(_mm256_testn_epi32_mask, WF_ISA_K_BINARY_S, 0, 0, 0, 0),
    BUSTER_ISA_ROW(_mm256_testn_epi64_mask, WF_ISA_K_BINARY_S, 0, 0, 0, 0),
    BUSTER_ISA_ROW(_mm256_test_epi64_mask, WF_ISA_K_BINARY_S, 0, 0, 0, 0),
    BUSTER_ISA_ROW(_mm256_mask_test_epi64_mask, WF_ISA_K_MASK_BINARY_S, 8, 0, 0, 0),
    BUSTER_ISA_ROW(_mm512_testn_epi32_mask, WF_ISA_K_BINARY_S, 0, 0, 0, 0),
    BUSTER_ISA_ROW(_mm512_mask_testn_epi32_mask, WF_ISA_K_MASK_BINARY_S, 16, 0, 0, 0),
    BUSTER_ISA_ROW(_mm512_test_epi64_mask, WF_ISA_K_BINARY_S, 0, 0, 0, 0),
    BUSTER_ISA_ROW(_mm512_testn_epi64_mask, WF_ISA_K_BINARY_S, 0, 0, 0, 0),
    // 9. Truncations & zero-extensions (11)
    BUSTER_ISA_ROW(_mm256_cvtepi16_epi8, WF_ISA_K_UNARY_V, 0, 0, 16, 0),
    BUSTER_ISA_ROW(_mm512_cvtepi16_epi8, WF_ISA_K_UNARY_V, 0, 0, 32, 0),
    BUSTER_ISA_ROW(_mm512_cvtepi32_epi16, WF_ISA_K_UNARY_V, 0, 0, 32, 0),
    BUSTER_ISA_ROW(_mm512_cvtepi32_epi8, WF_ISA_K_UNARY_V, 0, 0, 16, 0),
    BUSTER_ISA_ROW(_mm512_cvtepi64_epi8, WF_ISA_K_UNARY_V, 0, 0, 16, 0),
    BUSTER_ISA_ROW(_mm512_cvtepi64_epi32, WF_ISA_K_UNARY_V, 0, 0, 32, 0),
    BUSTER_ISA_ROW(_mm512_cvtepu8_epi16, WF_ISA_K_UNARY_V, 0, 0, 64, 0),
    BUSTER_ISA_ROW(_mm512_cvtepu8_epi32, WF_ISA_K_UNARY_V, 0, 0, 64, 0),
    BUSTER_ISA_ROW(_mm512_maskz_cvtepu8_epi32, WF_ISA_K_MASK_UNARY_V, 16, 0, 64, 0),
    BUSTER_ISA_ROW(_mm512_cvtepu8_epi64, WF_ISA_K_UNARY_V, 0, 0, 64, 0),
    BUSTER_ISA_ROW(_mm512_cvtepu16_epi32, WF_ISA_K_UNARY_V, 0, 0, 64, 0),
    BUSTER_ISA_ROW(_mm512_cvtepu16_epi64, WF_ISA_K_UNARY_V, 0, 0, 64, 0),
    BUSTER_ISA_ROW(_mm512_cvtepu32_epi64, WF_ISA_K_UNARY_V, 0, 0, 64, 0),
    // 10. Shuffles, permutes, compress, expand, reductions (29)
    BUSTER_ISA_ROW(_mm512_shuffle_epi8, WF_ISA_K_BINARY_V, 0, 0, 64, 0),
    BUSTER_ISA_ROW(_mm512_mask_shuffle_epi8, WF_ISA_K_VM_BINARY_V, 64, 0, 64, 0),
    BUSTER_ISA_ROW(_mm512_unpacklo_epi64, WF_ISA_K_BINARY_V, 0, 0, 64, 0),
    BUSTER_ISA_ROW(_mm512_unpackhi_epi64, WF_ISA_K_BINARY_V, 0, 0, 64, 0),
    BUSTER_ISA_ROW(_mm512_shuffle_i32x4, WF_ISA_K_SHUF_IMM, 0, 0, 64, 0),
    BUSTER_ISA_ROW(_mm512_shuffle_i64x2, WF_ISA_K_SHUF_IMM, 0, 0, 64, 0),
    BUSTER_ISA_ROW(_mm512_alignr_epi32, WF_ISA_K_ALIGNR_IMM, 0, 0, 64, 0),
    BUSTER_ISA_ROW(_mm512_permutexvar_epi8, WF_ISA_K_BINARY_V, 0, 0, 64, 0),
    BUSTER_ISA_ROW(_mm512_mask_permutexvar_epi8, WF_ISA_K_VM_BINARY_V, 64, 0, 64, 0),
    BUSTER_ISA_ROW(_mm512_mask_permutexvar_epi32, WF_ISA_K_VM_BINARY_V, 16, 0, 64, 0),
    BUSTER_ISA_ROW(_mm512_permutexvar_epi16, WF_ISA_K_BINARY_V, 0, 0, 64, 0),
    BUSTER_ISA_ROW(_mm512_maskz_permutexvar_epi8, WF_ISA_K_MASK_BINARY_V, 64, 0, 64, 0),
    BUSTER_ISA_ROW(_mm512_permutex2var_epi8, WF_ISA_K_TERNARY_V, 0, 0, 64, 0),
    BUSTER_ISA_ROW(_mm512_maskz_permutex2var_epi8, WF_ISA_K_MASK_TERNARY_V, 64, 0, 64, 0),
    BUSTER_ISA_ROW(_mm256_maskz_permutex2var_epi8, WF_ISA_K_MASK_TERNARY_V, 32, 0, 32, 0),
    BUSTER_ISA_ROW(_mm256_permutexvar_epi16, WF_ISA_K_BINARY_V, 0, 0, 32, 0),
    BUSTER_ISA_ROW(_mm512_permutexvar_epi32, WF_ISA_K_BINARY_V, 0, 0, 64, 0),
    BUSTER_ISA_ROW(_mm512_permutex2var_epi32, WF_ISA_K_TERNARY_V, 0, 0, 64, 0),
    BUSTER_ISA_ROW(_mm_permutex2var_epi32, WF_ISA_K_TERNARY_V, 0, 0, 16, 0),
    BUSTER_ISA_ROW(_mm512_permutex2var_epi64, WF_ISA_K_TERNARY_V, 0, 0, 64, 0),
    BUSTER_ISA_ROW(_mm512_maskz_compress_epi8, WF_ISA_K_MASK_UNARY_V, 64, 0, 64, 0),
    BUSTER_ISA_ROW(_mm512_maskz_compress_epi32, WF_ISA_K_MASK_UNARY_V, 16, 0, 64, 0),
    BUSTER_ISA_ROW(_mm512_mask_compress_epi32, WF_ISA_K_VM_UNARY_V, 16, 0, 64, 0),
    BUSTER_ISA_ROW(_mm256_maskz_compress_epi64, WF_ISA_K_MASK_UNARY_V, 8, 0, 32, 0),
    BUSTER_ISA_ROW(_mm_maskz_compress_epi32, WF_ISA_K_MASK_UNARY_V, 8, 0, 16, 0),
    BUSTER_ISA_ROW(_mm512_maskz_compress_epi64, WF_ISA_K_MASK_UNARY_V, 8, 0, 64, 0),
    BUSTER_ISA_ROW(_mm256_mask_compress_epi64, WF_ISA_K_VM_UNARY_V, 8, 0, 32, 0),
    BUSTER_ISA_ROW(_mm512_mask_compress_epi64, WF_ISA_K_VM_UNARY_V, 8, 0, 64, 0),
    BUSTER_ISA_ROW(_mm512_maskz_expand_epi32, WF_ISA_K_MASK_UNARY_V, 16, 0, 64, 0),
    BUSTER_ISA_ROW(_mm512_maskz_conflict_epi32, WF_ISA_K_MASK_UNARY_V, 16, 0, 64, 0),
    BUSTER_ISA_ROW(_mm_gf2p8affine_epi64_epi8, WF_ISA_K_BSLLI_IMM, 0, 0, 16, 0),
    BUSTER_ISA_ROW(_mm512_reduce_add_epi32, WF_ISA_K_UNARY_S, 0, 0, 0, 0),
    BUSTER_ISA_ROW(_mm512_reduce_add_epi64, WF_ISA_K_UNARY_S, 0, 0, 0, 0),
    BUSTER_ISA_ROW(_mm512_reduce_max_epu32, WF_ISA_K_UNARY_S, 0, 0, 0, 0),
    BUSTER_ISA_ROW(_mm512_reduce_min_epu32, WF_ISA_K_UNARY_S, 0, 0, 0, 0),
    BUSTER_ISA_ROW(_mm512_reduce_or_epi64, WF_ISA_K_UNARY_S, 0, 0, 0, 0),
    BUSTER_ISA_ROW(_mm512_reduce_or_epi32, WF_ISA_K_UNARY_S, 0, 0, 0, 0),
};

#if defined(BUSTER_ISA_TEST_REF)
const uint32_t wf_isa_entry_count_ref = (uint32_t)(sizeof(wf_isa_entries_ref) / sizeof(wf_isa_entries_ref[0]));
#else
const uint32_t wf_isa_entry_count_emu = (uint32_t)(sizeof(wf_isa_entries_emu) / sizeof(wf_isa_entries_emu[0]));
#endif

#endif // BUSTER_ISA_TEST_REF || BUSTER_ISA_TEST_EMU

#if defined(BUSTER_ISA_TEST_MAIN)

extern const WfIsaEntry wf_isa_entries_ref[];
extern const uint32_t wf_isa_entry_count_ref;
extern const WfIsaEntry wf_isa_entries_emu[];
extern const uint32_t wf_isa_entry_count_emu;
extern void wf_isa_aes_hash_ref(const uint8_t* data, size_t len, uint8_t out16[64], uint8_t out64[64]);
extern void wf_isa_aes_hash_emu(const uint8_t* data, size_t len, uint8_t out16[64], uint8_t out64[64]);

#define BUSTER_ISA_VEC_BANK 56u
#define BUSTER_ISA_MASK32_MAX 1024u
#define BUSTER_ISA_MASK64_MAX 3072u

typedef struct WfIsaRng WfIsaRng;
struct WfIsaRng
{
    uint64_t s[4];
};

static uint64_t wf_isa_rotl64(uint64_t x, uint32_t k)
{
    return (x << k) | (x >> (64u - k));
}

static uint64_t wf_isa_rng_next(WfIsaRng* r)
{
    const uint64_t result = wf_isa_rotl64(r->s[1] * 5u, 7u) * 9u;
    const uint64_t t = r->s[1] << 17u;
    r->s[2] ^= r->s[0];
    r->s[3] ^= r->s[1];
    r->s[1] ^= r->s[2];
    r->s[0] ^= r->s[3];
    r->s[2] ^= t;
    r->s[3] = wf_isa_rotl64(r->s[3], 45u);
    return result;
}

static void wf_isa_rng_init(WfIsaRng* r, uint64_t seed)
{
    uint64_t x = seed;
    for (uint32_t i = 0u; i < 4u; i += 1u)
    {
        x += UINT64_C(0x9E3779B97F4A7C15);
        uint64_t z = x;
        z = (z ^ (z >> 30u)) * UINT64_C(0xBF58476D1CE4E5B9);
        z = (z ^ (z >> 27u)) * UINT64_C(0x94D049BB133111EB);
        r->s[i] = z ^ (z >> 31u);
    }
}

static bool wf_isa_cpu_has_zen5_set(void)
{
    return __builtin_cpu_supports("x86-64-v4") != 0 && __builtin_cpu_supports("aes") != 0 &&
           __builtin_cpu_supports("gfni") != 0 && __builtin_cpu_supports("vaes") != 0 &&
           __builtin_cpu_supports("avx512vbmi") != 0 && __builtin_cpu_supports("avx512vbmi2") != 0 &&
           __builtin_cpu_supports("avx512vpopcntdq") != 0 && __builtin_cpu_supports("avx512bitalg") != 0 &&
           __builtin_cpu_supports("avx512vnni") != 0;
}

static bool wf_isa_cpu_has_v3_set(void)
{
    return __builtin_cpu_supports("x86-64-v3") != 0 && __builtin_cpu_supports("aes") != 0;
}

typedef struct WfIsaSuite WfIsaSuite;
struct WfIsaSuite
{
    uint8_t vecs[BUSTER_ISA_VEC_BANK][64] __attribute__((aligned(64)));
    uint8_t shift_vecs[8][64] __attribute__((aligned(64)));
    uint64_t m32[BUSTER_ISA_MASK32_MAX];
    uint32_t m32_count;
    uint64_t m64[BUSTER_ISA_MASK64_MAX];
    uint32_t m64_count;
    size_t page_size;
    uint8_t* guard_src; // 3 pages: PROT_NONE | RW | PROT_NONE
    uint8_t* guard_emu; // 3 pages: PROT_NONE | RW | PROT_NONE
    uint8_t* guard_ref; // 3 pages: PROT_NONE | RW | PROT_NONE
    bool has_zen5;
    bool quiet;
    uint64_t checks;
};

static void wf_isa_add_mask(uint64_t* dst, uint32_t* count, uint32_t cap, uint64_t val)
{
    if (*count < cap)
    {
        dst[*count] = val;
        *count += 1u;
    }
}

static bool wf_isa_guard_alloc(size_t page_size, uint8_t** out_base)
{
    void* const p = mmap(NULL, page_size * 3u, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    bool ok = p != MAP_FAILED;
    if (ok)
    {
        uint8_t* const b = (uint8_t*)p;
        ok = mprotect(b, page_size, PROT_NONE) == 0 && mprotect(b + page_size * 2u, page_size, PROT_NONE) == 0;
        if (ok)
        {
            *out_base = b;
        }
        else
        {
            (void)munmap(p, page_size * 3u);
        }
    }
    return ok;
}

static bool wf_isa_suite_init(WfIsaSuite* st, bool has_zen5, bool quiet)
{
    memset(st, 0, sizeof(*st));
    st->has_zen5 = has_zen5;
    st->quiet = quiet;
    st->page_size = (size_t)sysconf(_SC_PAGESIZE);
    WfIsaRng rng;
    wf_isa_rng_init(&rng, UINT64_C(0x5A3C91E7B42D8F15));

    // Edge vector bank (24 edge + 32 deterministic random = 56)
    memset(st->vecs[0], 0x00, 64u);
    memset(st->vecs[1], 0xFF, 64u);
    memset(st->vecs[2], 0x01, 64u);
    memset(st->vecs[3], 0x80, 64u);
    memset(st->vecs[4], 0x7F, 64u);
    memset(st->vecs[5], 0x55, 64u);
    memset(st->vecs[6], 0xAA, 64u);
    for (uint32_t i = 0u; i < 64u; i += 1u)
    {
        st->vecs[7][i] = (uint8_t)i;
        st->vecs[8][i] = (uint8_t)(63u - i);
        st->vecs[9][i] = (uint8_t)(i * 4u + 1u); // hits high index bits 0..255
        st->vecs[10][i] = (uint8_t)((i & 1u) != 0u ? 0xFFu : 0x00u);
        st->vecs[11][i] = (uint8_t)((i & 1u) != 0u ? 0x80u : 0x7Fu);
        st->vecs[12][i] = (uint8_t)((i & 3u) == 0u ? 0x80u : (i & 0x3Fu)); // pshufb 0x80 zeroing + indices
        st->vecs[13][i] = (uint8_t)(0x40u | (i & 0x3Fu)); // permutex2var selects second vector
        st->vecs[14][i] = (uint8_t)(0xC0u | (i & 0x3Fu)); // permutex2var high bits ignored
    }
    static const uint16_t edge16[8] = { 0x0000u, 0x0001u, 0x7FFFu, 0x8000u, 0x8001u, 0xFFFEu, 0xFFFFu, 0x1234u };
    static const uint32_t edge32[16] = {
        0u, 1u, 2u, 7u, 15u, 16u, 31u, 32u,
        33u, 63u, 64u, 0x7FFFFFFEu, 0x7FFFFFFFu, 0x80000000u, 0xFFFFFFFEu, 0xFFFFFFFFu,
    };
    static const uint64_t edge64[8] = {
        UINT64_C(0), UINT64_C(1), UINT64_C(63), UINT64_C(64),
        UINT64_C(0x7FFFFFFFFFFFFFFF), UINT64_C(0x8000000000000000), UINT64_C(0xFFFFFFFFFFFFFFFE), UINT64_C(0xFFFFFFFFFFFFFFFF),
    };
    static const uint64_t edge_fp64[8] = {
        UINT64_C(0x0000000000000000), // +0.0
        UINT64_C(0x8000000000000000), // -0.0
        UINT64_C(0x3FF0000000000000), // +1.0
        UINT64_C(0xBFF0000000000000), // -1.0
        UINT64_C(0x7FF0000000000000), // +Inf
        UINT64_C(0xFFF0000000000000), // -Inf
        UINT64_C(0x7FF8000000000001), // qNaN
        UINT64_C(0x0000000000000001), // subnormal
    };
    for (uint32_t i = 0u; i < 32u; i += 1u)
    {
        memcpy(st->vecs[15] + i * 2u, &edge16[i & 7u], 2u);
        memcpy(st->vecs[16] + i * 2u, &edge16[(i + 3u) & 7u], 2u);
    }
    memcpy(st->vecs[17], edge32, 64u);
    for (uint32_t i = 0u; i < 16u; i += 1u)
    {
        const uint32_t v = edge32[15u - i];
        memcpy(st->vecs[18] + i * 4u, &v, 4u);
    }
    memcpy(st->vecs[19], edge64, 64u);
    for (uint32_t i = 0u; i < 8u; i += 1u)
    {
        const uint64_t v = edge64[7u - i];
        memcpy(st->vecs[20] + i * 8u, &v, 8u);
    }
    memcpy(st->vecs[21], edge_fp64, 64u);
    for (uint32_t i = 0u; i < 8u; i += 1u)
    {
        const uint64_t v = edge_fp64[7u - i];
        memcpy(st->vecs[22] + i * 8u, &v, 8u);
    }
    for (uint32_t i = 0u; i < 64u; i += 1u)
    {
        st->vecs[23][i] = (uint8_t)((i * 37u + 13u) & 0xFFu);
    }
    for (uint32_t v = 24u; v < BUSTER_ISA_VEC_BANK; v += 1u)
    {
        for (uint32_t w = 0u; w < 8u; w += 1u)
        {
            const uint64_t r = wf_isa_rng_next(&rng);
            memcpy(st->vecs[v] + w * 8u, &r, 8u);
        }
    }

    // Shift/rotate count vectors (counts below, at, and past lane widths 16/32/64)
    static const uint32_t sh32[16] = { 0u, 1u, 2u, 7u, 15u, 16u, 30u, 31u, 32u, 33u, 63u, 64u, 65u, 127u, 255u, 0xFFFFFFFFu };
    static const uint64_t sh64_a[8] = { 0u, 1u, 7u, 31u, 32u, 62u, 63u, 64u };
    static const uint64_t sh64_b[8] = { 65u, 127u, 128u, 255u, 256u, UINT64_C(0x100000000), UINT64_C(0x7FFFFFFFFFFFFFFF), UINT64_C(0xFFFFFFFFFFFFFFFF) };
    memcpy(st->shift_vecs[0], sh32, 64u);
    for (uint32_t i = 0u; i < 16u; i += 1u)
    {
        const uint32_t v = sh32[15u - i];
        memcpy(st->shift_vecs[1] + i * 4u, &v, 4u);
    }
    memcpy(st->shift_vecs[2], sh64_a, 64u);
    memcpy(st->shift_vecs[3], sh64_b, 64u);
    for (uint32_t k = 4u; k < 8u; k += 1u)
    {
        for (uint32_t w = 0u; w < 8u; w += 1u)
        {
            const uint64_t r = (k == 4u) ? (wf_isa_rng_next(&rng) & 0x7Fu) : (k == 5u ? (wf_isa_rng_next(&rng) & 0xFFu) : wf_isa_rng_next(&rng));
            memcpy(st->shift_vecs[k] + w * 8u, &r, 8u);
        }
    }

    // 32-bit wide masks: empty, full, single-on, single-off, alternating, every contiguous run, 8B/16B boundaries, random
    wf_isa_add_mask(st->m32, &st->m32_count, BUSTER_ISA_MASK32_MAX, 0u);
    wf_isa_add_mask(st->m32, &st->m32_count, BUSTER_ISA_MASK32_MAX, 0xFFFFFFFFu);
    static const uint32_t alt32[] = { 0x55555555u, 0xAAAAAAAAu, 0x33333333u, 0xCCCCCCCCu, 0x0F0F0F0Fu, 0xF0F0F0F0u, 0x00FF00FFu, 0xFF00FF00u };
    for (uint32_t i = 0u; i < (uint32_t)(sizeof(alt32) / sizeof(alt32[0])); i += 1u)
    {
        wf_isa_add_mask(st->m32, &st->m32_count, BUSTER_ISA_MASK32_MAX, alt32[i]);
    }
    for (uint32_t b = 0u; b < 16u; b += 1u)
    {
        const uint32_t m = ((b & 1u) ? 0x000000FFu : 0u) | ((b & 2u) ? 0x0000FF00u : 0u) |
                           ((b & 4u) ? 0x00FF0000u : 0u) | ((b & 8u) ? 0xFF000000u : 0u);
        wf_isa_add_mask(st->m32, &st->m32_count, BUSTER_ISA_MASK32_MAX, m);
    }
    for (uint32_t i = 0u; i < 32u; i += 1u)
    {
        wf_isa_add_mask(st->m32, &st->m32_count, BUSTER_ISA_MASK32_MAX, UINT64_C(1) << i);
        wf_isa_add_mask(st->m32, &st->m32_count, BUSTER_ISA_MASK32_MAX, 0xFFFFFFFFu ^ (UINT64_C(1) << i));
    }
    for (uint32_t lo = 0u; lo < 32u; lo += 1u)
    {
        for (uint32_t hi = lo; hi < 32u; hi += 1u)
        {
            const uint32_t width = hi - lo + 1u;
            const uint32_t run = width == 32u ? 0xFFFFFFFFu : (((1u << width) - 1u) << lo);
            wf_isa_add_mask(st->m32, &st->m32_count, BUSTER_ISA_MASK32_MAX, run);
        }
    }
    for (uint32_t i = 0u; i < 256u; i += 1u)
    {
        wf_isa_add_mask(st->m32, &st->m32_count, BUSTER_ISA_MASK32_MAX, wf_isa_rng_next(&rng) & 0xFFFFFFFFu);
    }

    // 64-bit wide masks: empty, full, single-on, single-off, alternating, every contiguous run, 16-byte boundaries, random
    wf_isa_add_mask(st->m64, &st->m64_count, BUSTER_ISA_MASK64_MAX, UINT64_C(0));
    wf_isa_add_mask(st->m64, &st->m64_count, BUSTER_ISA_MASK64_MAX, ~UINT64_C(0));
    static const uint64_t alt64[] = {
        UINT64_C(0x5555555555555555), UINT64_C(0xAAAAAAAAAAAAAAAA),
        UINT64_C(0x3333333333333333), UINT64_C(0xCCCCCCCCCCCCCCCC),
        UINT64_C(0x0F0F0F0F0F0F0F0F), UINT64_C(0xF0F0F0F0F0F0F0F0),
        UINT64_C(0x00FF00FF00FF00FF), UINT64_C(0xFF00FF00FF00FF00),
    };
    for (uint32_t i = 0u; i < (uint32_t)(sizeof(alt64) / sizeof(alt64[0])); i += 1u)
    {
        wf_isa_add_mask(st->m64, &st->m64_count, BUSTER_ISA_MASK64_MAX, alt64[i]);
    }
    for (uint32_t b = 0u; b < 16u; b += 1u)
    {
        const uint64_t m = ((b & 1u) ? UINT64_C(0x000000000000FFFF) : UINT64_C(0)) |
                           ((b & 2u) ? UINT64_C(0x00000000FFFF0000) : UINT64_C(0)) |
                           ((b & 4u) ? UINT64_C(0x0000FFFF00000000) : UINT64_C(0)) |
                           ((b & 8u) ? UINT64_C(0xFFFF000000000000) : UINT64_C(0));
        wf_isa_add_mask(st->m64, &st->m64_count, BUSTER_ISA_MASK64_MAX, m);
    }
    for (uint32_t i = 0u; i < 64u; i += 1u)
    {
        wf_isa_add_mask(st->m64, &st->m64_count, BUSTER_ISA_MASK64_MAX, UINT64_C(1) << i);
        wf_isa_add_mask(st->m64, &st->m64_count, BUSTER_ISA_MASK64_MAX, (~UINT64_C(0)) ^ (UINT64_C(1) << i));
    }
    for (uint32_t lo = 0u; lo < 64u; lo += 1u)
    {
        for (uint32_t hi = lo; hi < 64u; hi += 1u)
        {
            const uint32_t width = hi - lo + 1u;
            const uint64_t run = width == 64u ? ~UINT64_C(0) : (((UINT64_C(1) << width) - UINT64_C(1)) << lo);
            wf_isa_add_mask(st->m64, &st->m64_count, BUSTER_ISA_MASK64_MAX, run);
        }
    }
    for (uint32_t i = 0u; i < 256u; i += 1u)
    {
        wf_isa_add_mask(st->m64, &st->m64_count, BUSTER_ISA_MASK64_MAX, wf_isa_rng_next(&rng));
    }

    const bool ok = wf_isa_guard_alloc(st->page_size, &st->guard_src) &&
                    wf_isa_guard_alloc(st->page_size, &st->guard_emu) &&
                    wf_isa_guard_alloc(st->page_size, &st->guard_ref);
    if (ok)
    {
        uint8_t* const rw = st->guard_src + st->page_size;
        for (size_t i = 0u; i < st->page_size; i += 1u)
        {
            rw[i] = (uint8_t)((i * 131u + 17u) ^ (i >> 5u));
        }
    }
    return ok;
}

static void wf_isa_suite_free(WfIsaSuite* st)
{
    if (st->guard_src != NULL)
    {
        (void)munmap(st->guard_src, st->page_size * 3u);
    }
    if (st->guard_emu != NULL)
    {
        (void)munmap(st->guard_emu, st->page_size * 3u);
    }
    if (st->guard_ref != NULL)
    {
        (void)munmap(st->guard_ref, st->page_size * 3u);
    }
}

static bool wf_isa_compare_call(WfIsaSuite* st, const WfIsaEntry* emu, const WfIsaEntry* ref, const WfIsaArgs* args, const char* ctx)
{
    WfIsaOut o_emu;
    WfIsaOut o_ref;
    memset(&o_emu, 0, sizeof(o_emu));
    memset(&o_ref, 0, sizeof(o_ref));
    emu->fn(args, &o_emu);
    st->checks += 1u;
    bool ok = true;
    if (st->has_zen5 && (emu->flags & BUSTER_ISA_F_UNDEF) == 0u)
    {
        ref->fn(args, &o_ref);
        if (emu->out_bytes > 0u)
        {
            if (memcmp(o_emu.vec, o_ref.vec, emu->out_bytes) != 0)
            {
                fprintf(stderr, "wf_host_isa_test: FAIL %s (%s): k0=0x%llx imm=%u s0=0x%llx\n",
                        emu->name, ctx, (unsigned long long)args->k[0], args->imm, (unsigned long long)args->s[0]);
                fprintf(stderr, "  emu:");
                for (uint32_t i = 0u; i < emu->out_bytes; i += 1u)
                {
                    fprintf(stderr, " %02x", o_emu.vec[i]);
                }
                fprintf(stderr, "\n  ref:");
                for (uint32_t i = 0u; i < emu->out_bytes; i += 1u)
                {
                    fprintf(stderr, " %02x", o_ref.vec[i]);
                }
                fprintf(stderr, "\n");
                ok = false;
            }
        }
        else if (o_emu.scalar != o_ref.scalar)
        {
            fprintf(stderr, "wf_host_isa_test: FAIL %s (%s): k0=0x%llx k1=0x%llx imm=%u emu=0x%llx ref=0x%llx\n",
                    emu->name, ctx, (unsigned long long)args->k[0], (unsigned long long)args->k[1], args->imm,
                    (unsigned long long)o_emu.scalar, (unsigned long long)o_ref.scalar);
            ok = false;
        }
    }
    return ok;
}

static uint32_t wf_isa_mask_count(const WfIsaSuite* st, uint8_t mbits)
{
    uint32_t n = 0u;
    if (mbits == 8u)
    {
        n = 256u;
    }
    else if (mbits == 16u)
    {
        n = 65536u;
    }
    else if (mbits == 32u)
    {
        n = st->m32_count;
    }
    else if (mbits == 64u)
    {
        n = st->m64_count;
    }
    return n;
}

static uint64_t wf_isa_mask_at(const WfIsaSuite* st, uint8_t mbits, uint32_t idx)
{
    uint64_t m = 0u;
    if (mbits <= 16u)
    {
        m = (uint64_t)idx;
    }
    else if (mbits == 32u)
    {
        m = st->m32[idx];
    }
    else if (mbits == 64u)
    {
        m = st->m64[idx];
    }
    return m;
}

static bool wf_isa_test_mask_load(WfIsaSuite* st, const WfIsaEntry* emu, const WfIsaEntry* ref)
{
    const uint8_t mbits = emu->mask_bits;
    const uint8_t lbytes = emu->lane_bytes;
    const bool aligned = (emu->flags & BUSTER_ISA_F_ALIGNED64) != 0u;
    const bool merging = emu->kind == WF_ISA_K_VM_LOAD;
    uint8_t* const rw = st->guard_src + st->page_size;
    uint8_t* const hi_guard = rw + st->page_size;
    const uint32_t mcount = wf_isa_mask_count(st, mbits);
    WfIsaArgs a;
    memset(&a, 0, sizeof(a));
    bool ok = true;

    // 1. k == 0 pointing directly at PROT_NONE guard page must not fault.
    memcpy(a.v[0], st->vecs[7], 64u);
    a.k[0] = 0u;
    a.src_mem = hi_guard;
    ok = ok && wf_isa_compare_call(st, emu, ref, &a, "zero-mask-on-guard-page");

    // 2. Full mask suite on normal buffer (exhaustive for <= 16 bits; wide suite for 32/64 bits).
    for (uint32_t mi = 0u; ok && mi < mcount; mi += 1u)
    {
        const uint64_t k = wf_isa_mask_at(st, mbits, mi);
        const uint32_t off = aligned ? ((mi & 3u) * 64u) : (mi & 63u);
        if (merging)
        {
            memcpy(a.v[0], st->vecs[mi % BUSTER_ISA_VEC_BANK], 64u);
        }
        a.k[0] = k;
        a.src_mem = rw + 256u + off;
        ok = wf_isa_compare_call(st, emu, ref, &a, "mask-load");
    }

    // 3. Guard-page boundary tests: high-edge (next byte after highest active lane is PROT_NONE) and low-edge (bytes before lowest active lane are PROT_NONE).
    const uint32_t step = mbits == 16u ? 257u : 1u;
    for (uint32_t mi = 0u; ok && mi < mcount; mi += step)
    {
        const uint64_t k = wf_isa_mask_at(st, mbits, mi);
        if (k == 0u || aligned)
        {
            continue;
        }
        const uint32_t lo_lane = (uint32_t)__builtin_ctzll(k);
        const uint32_t hi_lane = 63u - (uint32_t)__builtin_clzll(k);
        a.k[0] = k;
        memcpy(a.v[0], st->vecs[mi % BUSTER_ISA_VEC_BANK], 64u);
        // High-edge: highest active lane ends right at hi_guard
        a.src_mem = hi_guard - (size_t)(hi_lane + 1u) * (size_t)lbytes;
        ok = wf_isa_compare_call(st, emu, ref, &a, "guard-high-edge");
        // Low-edge: lowest active lane starts right at rw (inactive lower lanes lie in PROT_NONE page 0)
        if (ok && lo_lane > 0u)
        {
            a.src_mem = rw - (size_t)lo_lane * (size_t)lbytes;
            ok = wf_isa_compare_call(st, emu, ref, &a, "guard-low-edge");
        }
    }
    if (ok && aligned)
    {
        // Aligned load right up against hi_guard
        a.k[0] = 0xFFFFu;
        a.src_mem = hi_guard - 64u;
        ok = wf_isa_compare_call(st, emu, ref, &a, "aligned-guard-edge");
    }
    return ok;
}

static bool wf_isa_check_masked_store_once(WfIsaSuite* st, const WfIsaEntry* emu, const WfIsaEntry* ref,
                                           uint64_t k, const uint8_t data[64], intptr_t rw_off, const char* ctx)
{
    const uint8_t lbytes = emu->lane_bytes;
    const uint8_t mbits = emu->mask_bits;
    const size_t total = (size_t)mbits * (size_t)lbytes;
    uint8_t* const emu_rw = st->guard_emu + st->page_size;
    uint8_t* const ref_rw = st->guard_ref + st->page_size;
    // Check window inside RW page (clipped to [0, page_size))
    const intptr_t win_lo_s = rw_off - 64 > 0 ? rw_off - 64 : 0;
    const intptr_t win_hi_s = rw_off + (intptr_t)total + 64 < (intptr_t)st->page_size ? rw_off + (intptr_t)total + 64 : (intptr_t)st->page_size;
    const size_t win_lo = (size_t)win_lo_s;
    const size_t win_len = (size_t)(win_hi_s - win_lo_s);
    memset(emu_rw + win_lo, 0xCD, win_len);
    WfIsaArgs ae;
    memset(&ae, 0, sizeof(ae));
    memcpy(ae.v[0], data, 64u);
    ae.k[0] = k;
    ae.dst_mem = emu_rw + rw_off;
    WfIsaOut dummy;
    memset(&dummy, 0, sizeof(dummy));
    emu->fn(&ae, &dummy);
    st->checks += 1u;

    // Independent byte-level oracle check (catches untouched-byte clobbers even without AVX-512 ref!)
    bool ok = true;
    for (size_t pos = win_lo; ok && pos < win_lo + win_len; pos += 1u)
    {
        uint8_t want = 0xCDu;
        if ((intptr_t)pos >= rw_off && (intptr_t)pos < rw_off + (intptr_t)total)
        {
            const size_t rel = (size_t)((intptr_t)pos - rw_off);
            const uint32_t lane = (uint32_t)(rel / (size_t)lbytes);
            if (((k >> lane) & UINT64_C(1)) != UINT64_C(0))
            {
                want = data[rel];
            }
        }
        if (emu_rw[pos] != want)
        {
            fprintf(stderr, "wf_host_isa_test: FAIL %s (%s): k=0x%llx byte at pos=%zu is 0x%02x want 0x%02x\n",
                    emu->name, ctx, (unsigned long long)k, pos, emu_rw[pos], want);
            ok = false;
        }
    }
    if (ok && st->has_zen5)
    {
        memset(ref_rw + win_lo, 0xCD, win_len);
        WfIsaArgs ar = ae;
        ar.dst_mem = ref_rw + rw_off;
        ref->fn(&ar, &dummy);
        if (memcmp(emu_rw + win_lo, ref_rw + win_lo, win_len) != 0)
        {
            fprintf(stderr, "wf_host_isa_test: FAIL %s (%s): emu vs ref store mismatch k=0x%llx\n",
                    emu->name, ctx, (unsigned long long)k);
            ok = false;
        }
    }
    return ok;
}

static bool wf_isa_test_mask_store(WfIsaSuite* st, const WfIsaEntry* emu, const WfIsaEntry* ref)
{
    const uint8_t mbits = emu->mask_bits;
    const uint8_t lbytes = emu->lane_bytes;
    const bool aligned = (emu->flags & BUSTER_ISA_F_ALIGNED64) != 0u;
    const uint32_t mcount = wf_isa_mask_count(st, mbits);
    bool ok = true;

    // 1. k == 0 directly at PROT_NONE guard page must not fault.
    ok = ok && wf_isa_check_masked_store_once(st, emu, ref, 0u, st->vecs[7], (intptr_t)st->page_size, "zero-mask-on-guard-page");

    // 2. Full mask suite on RW page (exhaustive for <= 16 bits, wide suite for 32/64 bits).
    for (uint32_t mi = 0u; ok && mi < mcount; mi += 1u)
    {
        const uint64_t k = wf_isa_mask_at(st, mbits, mi);
        const intptr_t off = aligned ? (intptr_t)(256u + (mi & 3u) * 64u) : (intptr_t)(256u + (mi & 63u));
        ok = wf_isa_check_masked_store_once(st, emu, ref, k, st->vecs[mi % BUSTER_ISA_VEC_BANK], off, "mask-store");
    }

    // 3. Guard-page boundary tests (high-edge and low-edge against PROT_NONE).
    const uint32_t step = mbits == 16u ? 257u : 1u;
    for (uint32_t mi = 0u; ok && mi < mcount; mi += step)
    {
        const uint64_t k = wf_isa_mask_at(st, mbits, mi);
        if (k == 0u || aligned)
        {
            continue;
        }
        const uint32_t lo_lane = (uint32_t)__builtin_ctzll(k);
        const uint32_t hi_lane = 63u - (uint32_t)__builtin_clzll(k);
        const intptr_t hi_off = (intptr_t)st->page_size - (intptr_t)(hi_lane + 1u) * (intptr_t)lbytes;
        ok = wf_isa_check_masked_store_once(st, emu, ref, k, st->vecs[mi % BUSTER_ISA_VEC_BANK], hi_off, "guard-high-edge");
        if (ok && lo_lane > 0u)
        {
            const intptr_t lo_off = -(intptr_t)lo_lane * (intptr_t)lbytes;
            ok = wf_isa_check_masked_store_once(st, emu, ref, k, st->vecs[mi % BUSTER_ISA_VEC_BANK], lo_off, "guard-low-edge");
        }
    }
    if (ok && aligned)
    {
        ok = wf_isa_check_masked_store_once(st, emu, ref, 0xFFFFu, st->vecs[7], (intptr_t)(st->page_size - 64u), "aligned-guard-edge");
    }
    return ok;
}

static bool wf_isa_test_gather(WfIsaSuite* st, const WfIsaEntry* emu, const WfIsaEntry* ref)
{
    static const uint32_t scales[4] = { 1u, 2u, 4u, 8u };
    const bool masked = emu->kind == WF_ISA_K_MASK_GATHER;
    const uint8_t lanes = emu->mask_bits;
    const uint8_t lbytes = emu->lane_bytes;
    uint8_t* const rw = st->guard_src + st->page_size;
    // Base in middle of RW page so negative indices work and out-of-page indices land in PROT_NONE pages 0 and 2!
    const uint8_t* const base = rw + st->page_size / 2u;
    const int32_t half = (int32_t)(st->page_size / 2u);
    bool ok = true;

    for (uint32_t si = 0u; ok && si < 4u; si += 1u)
    {
        const uint32_t scale = scales[si];
        // Valid signed indices spanning negative to positive within RW page
        int32_t valid_idx[16];
        for (uint32_t i = 0u; i < 16u; i += 1u)
        {
            const int32_t raw_byte = ((int32_t)i - 8) * 19 + (int32_t)(si * 7u);
            valid_idx[i] = raw_byte / (int32_t)scale;
        }
        // Faulting indices: land squarely in PROT_NONE page 0 (negative) or page 2 (positive)
        const int32_t fault_hi = (half + 128) / (int32_t)scale;
        const int32_t fault_lo = -(half + 128) / (int32_t)scale;

        WfIsaArgs a;
        memset(&a, 0, sizeof(a));
        a.src_mem = base;
        a.imm = scale;
        if (!masked)
        {
            memcpy(a.v[0], valid_idx, 64u);
            ok = wf_isa_compare_call(st, emu, ref, &a, "gather-unmasked");
            if (ok)
            {
                // Right up against the high edge of RW page
                for (uint32_t i = 0u; i < 16u; i += 1u)
                {
                    valid_idx[i] = (half - (int32_t)lbytes) / (int32_t)scale;
                }
                memcpy(a.v[0], valid_idx, 64u);
                ok = wf_isa_compare_call(st, emu, ref, &a, "gather-unmasked-edge");
            }
        }
        else
        {
            const uint32_t mcount = wf_isa_mask_count(st, lanes);
            for (uint32_t mi = 0u; ok && mi < mcount; mi += 1u)
            {
                const uint64_t k = wf_isa_mask_at(st, lanes, mi);
                int32_t idx[16];
                memset(idx, 0, sizeof(idx));
                for (uint32_t i = 0u; i < lanes; i += 1u)
                {
                    if (((k >> i) & UINT64_C(1)) != UINT64_C(0))
                    {
                        idx[i] = valid_idx[(i + mi) & 15u];
                    }
                    else
                    {
                        // Every masked-off lane points directly into a PROT_NONE guard page!
                        idx[i] = ((i ^ mi) & 1u) != 0u ? fault_hi : fault_lo;
                    }
                }
                memcpy(a.v[0], st->vecs[mi % BUSTER_ISA_VEC_BANK], 64u);
                memcpy(a.v[1], idx, 64u);
                a.k[0] = k;
                ok = wf_isa_compare_call(st, emu, ref, &a, "gather-masked-guard");
            }
        }
    }
    return ok;
}

static bool wf_isa_test_entry(WfIsaSuite* st, const WfIsaEntry* emu, const WfIsaEntry* ref)
{
    WfIsaArgs a;
    memset(&a, 0, sizeof(a));
    bool ok = true;

    switch (emu->kind)
    {
        case WF_ISA_K_MASK_UNARY:
        {
            const uint32_t n = wf_isa_mask_count(st, emu->mask_bits);
            for (uint32_t i = 0u; ok && i < n; i += 1u)
            {
                a.k[0] = wf_isa_mask_at(st, emu->mask_bits, i);
                ok = wf_isa_compare_call(st, emu, ref, &a, "mask-unary");
            }
            break;
        }
        case WF_ISA_K_MASK_BINARY:
        {
            const uint32_t n = wf_isa_mask_count(st, emu->mask_bits);
            for (uint32_t i = 0u; ok && i < n; i += 1u)
            {
                a.k[0] = wf_isa_mask_at(st, emu->mask_bits, i);
                a.k[1] = wf_isa_mask_at(st, emu->mask_bits, (i * 131u + 17u) % n);
                ok = wf_isa_compare_call(st, emu, ref, &a, "mask-binary-lhs");
                if (ok)
                {
                    const uint64_t tmp = a.k[0];
                    a.k[0] = a.k[1];
                    a.k[1] = tmp;
                    ok = wf_isa_compare_call(st, emu, ref, &a, "mask-binary-rhs");
                }
            }
            break;
        }
        case WF_ISA_K_VOID_V:
        {
            ok = wf_isa_compare_call(st, emu, ref, &a, "void");
            break;
        }
        case WF_ISA_K_SCALAR_V:
        {
            static const uint64_t svals[] = {
                0u, 1u, 0x7Fu, 0x80u, 0xFFu, 0x7FFFu, 0x8000u, 0xFFFFu,
                0x7FFFFFFFu, 0x80000000u, 0xFFFFFFFFu,
                UINT64_C(0x7FFFFFFFFFFFFFFF), UINT64_C(0x8000000000000000), UINT64_C(0xFFFFFFFFFFFFFFFF),
                UINT64_C(0x0123456789ABCDEF), UINT64_C(0xFEDCBA9876543210),
            };
            const uint32_t n = emu->lane_bytes == 1u ? 256u : (uint32_t)(sizeof(svals) / sizeof(svals[0]));
            for (uint32_t i = 0u; ok && i < n; i += 1u)
            {
                a.s[0] = emu->lane_bytes == 1u ? (uint64_t)i : svals[i];
                ok = wf_isa_compare_call(st, emu, ref, &a, "scalar-v");
            }
            break;
        }
        case WF_ISA_K_MASK_SCALAR_V:
        case WF_ISA_K_VM_SCALAR_V:
        {
            static const uint64_t svals[4] = { 0u, 1u, 0x80808080u, UINT64_C(0xFFFFFFFFFFFFFFFF) };
            const uint32_t n = wf_isa_mask_count(st, emu->mask_bits);
            for (uint32_t i = 0u; ok && i < n; i += 1u)
            {
                memcpy(a.v[0], st->vecs[i % BUSTER_ISA_VEC_BANK], 64u);
                a.k[0] = wf_isa_mask_at(st, emu->mask_bits, i);
                a.s[0] = svals[i & 3u];
                ok = wf_isa_compare_call(st, emu, ref, &a, "mask-scalar");
            }
            break;
        }
        case WF_ISA_K_UNARY_V:
        case WF_ISA_K_UNARY_S:
        case WF_ISA_K_SET_LANES:
        {
            for (uint32_t i = 0u; ok && i < BUSTER_ISA_VEC_BANK; i += 1u)
            {
                memcpy(a.v[0], st->vecs[i], 64u);
                ok = wf_isa_compare_call(st, emu, ref, &a, "unary");
            }
            break;
        }
        case WF_ISA_K_MASK_UNARY_V:
        case WF_ISA_K_VM_UNARY_V:
        case WF_ISA_K_MOVM:
        {
            const uint32_t n = wf_isa_mask_count(st, emu->mask_bits);
            for (uint32_t i = 0u; ok && i < n; i += 1u)
            {
                memcpy(a.v[0], st->vecs[i % BUSTER_ISA_VEC_BANK], 64u);
                memcpy(a.v[1], st->vecs[(i * 7u + 3u) % BUSTER_ISA_VEC_BANK], 64u);
                a.k[0] = wf_isa_mask_at(st, emu->mask_bits, i);
                ok = wf_isa_compare_call(st, emu, ref, &a, "mask-unary");
            }
            break;
        }
        case WF_ISA_K_BINARY_V:
        case WF_ISA_K_BINARY_S:
        {
            const bool shift_v = (emu->flags & BUSTER_ISA_F_SHIFT_VEC) != 0u;
            for (uint32_t i = 0u; ok && i < BUSTER_ISA_VEC_BANK; i += 1u)
            {
                memcpy(a.v[0], st->vecs[i], 64u);
                if (shift_v)
                {
                    for (uint32_t j = 0u; ok && j < 8u; j += 1u)
                    {
                        memcpy(a.v[1], st->shift_vecs[j], 64u);
                        ok = wf_isa_compare_call(st, emu, ref, &a, "binary-shift-vec");
                    }
                }
                else
                {
                    for (uint32_t j = 0u; ok && j < BUSTER_ISA_VEC_BANK; j += 1u)
                    {
                        memcpy(a.v[1], st->vecs[j], 64u);
                        ok = wf_isa_compare_call(st, emu, ref, &a, "binary");
                    }
                }
            }
            break;
        }
        case WF_ISA_K_MASK_BINARY_V:
        case WF_ISA_K_MASK_BINARY_S:
        case WF_ISA_K_VM_BINARY_V:
        {
            const bool shift_v = (emu->flags & BUSTER_ISA_F_SHIFT_VEC) != 0u;
            const uint32_t n = wf_isa_mask_count(st, emu->mask_bits);
            for (uint32_t i = 0u; ok && i < n; i += 1u)
            {
                a.k[0] = wf_isa_mask_at(st, emu->mask_bits, i);
                memcpy(a.v[0], st->vecs[i % BUSTER_ISA_VEC_BANK], 64u);
                if (shift_v)
                {
                    memcpy(a.v[1], st->shift_vecs[i & 7u], 64u);
                }
                else
                {
                    memcpy(a.v[1], st->vecs[(i * 5u + 1u) % BUSTER_ISA_VEC_BANK], 64u);
                }
                memcpy(a.v[2], st->vecs[(i * 11u + 7u) % BUSTER_ISA_VEC_BANK], 64u);
                ok = wf_isa_compare_call(st, emu, ref, &a, "mask-binary");
            }
            break;
        }
        case WF_ISA_K_TERNARY_V:
        {
            for (uint32_t i = 0u; ok && i < BUSTER_ISA_VEC_BANK; i += 1u)
            {
                memcpy(a.v[0], st->vecs[i], 64u);
                memcpy(a.v[1], st->vecs[(i * 3u + 7u) % BUSTER_ISA_VEC_BANK], 64u);
                memcpy(a.v[2], st->vecs[(i * 5u + 13u) % BUSTER_ISA_VEC_BANK], 64u);
                ok = wf_isa_compare_call(st, emu, ref, &a, "ternary");
            }
            break;
        }
        case WF_ISA_K_MASK_TERNARY_V:
        {
            const uint32_t n = wf_isa_mask_count(st, emu->mask_bits);
            for (uint32_t i = 0u; ok && i < n; i += 1u)
            {
                a.k[0] = wf_isa_mask_at(st, emu->mask_bits, i);
                memcpy(a.v[0], st->vecs[i % BUSTER_ISA_VEC_BANK], 64u);
                memcpy(a.v[1], st->vecs[(i * 3u + 7u) % BUSTER_ISA_VEC_BANK], 64u);
                memcpy(a.v[2], st->vecs[(i * 5u + 13u) % BUSTER_ISA_VEC_BANK], 64u);
                ok = wf_isa_compare_call(st, emu, ref, &a, "mask-ternary");
            }
            break;
        }
        case WF_ISA_K_TERNLOG:
        {
            for (uint32_t imm = 0u; ok && imm < 256u; imm += 1u)
            {
                a.imm = imm;
                memcpy(a.v[0], st->vecs[imm % BUSTER_ISA_VEC_BANK], 64u);
                memcpy(a.v[1], st->vecs[(imm * 3u + 5u) % BUSTER_ISA_VEC_BANK], 64u);
                memcpy(a.v[2], st->vecs[(imm * 7u + 11u) % BUSTER_ISA_VEC_BANK], 64u);
                ok = wf_isa_compare_call(st, emu, ref, &a, "ternlog");
            }
            break;
        }
        case WF_ISA_K_SHIFT_IMM:
        case WF_ISA_K_MASK_SHIFT_IMM:
        {
            static const uint32_t counts[] = { 0u, 1u, 2u, 7u, 8u, 15u, 16u, 17u, 31u, 32u, 33u, 62u, 63u, 64u, 65u, 127u, 255u, 256u, 0xFFFFFFFFu };
            const uint32_t nc = (uint32_t)(sizeof(counts) / sizeof(counts[0]));
            if (emu->kind == WF_ISA_K_SHIFT_IMM)
            {
                for (uint32_t ci = 0u; ok && ci < nc; ci += 1u)
                {
                    a.s[0] = counts[ci];
                    for (uint32_t vi = 0u; ok && vi < BUSTER_ISA_VEC_BANK; vi += 1u)
                    {
                        memcpy(a.v[0], st->vecs[vi], 64u);
                        ok = wf_isa_compare_call(st, emu, ref, &a, "shift-imm");
                    }
                }
            }
            else
            {
                const uint32_t n = wf_isa_mask_count(st, emu->mask_bits);
                for (uint32_t mi = 0u; ok && mi < n; mi += 1u)
                {
                    a.k[0] = wf_isa_mask_at(st, emu->mask_bits, mi);
                    a.s[0] = counts[mi % nc];
                    memcpy(a.v[0], st->vecs[mi % BUSTER_ISA_VEC_BANK], 64u);
                    ok = wf_isa_compare_call(st, emu, ref, &a, "mask-shift-imm");
                }
                for (uint32_t ci = 0u; ok && ci < nc; ci += 1u)
                {
                    a.k[0] = 0xFFu;
                    a.s[0] = counts[ci];
                    memcpy(a.v[0], st->vecs[19], 64u);
                    ok = wf_isa_compare_call(st, emu, ref, &a, "mask-shift-imm-edge");
                }
            }
            break;
        }
        case WF_ISA_K_ROL_IMM:
        {
            static const uint32_t imms[] = { 0u, 1u, 2u, 7u, 15u, 16u, 31u, 32u, 33u, 48u, 63u, 255u };
            for (uint32_t ii = 0u; ok && ii < (uint32_t)(sizeof(imms) / sizeof(imms[0])); ii += 1u)
            {
                a.imm = imms[ii];
                for (uint32_t vi = 0u; ok && vi < BUSTER_ISA_VEC_BANK; vi += 1u)
                {
                    memcpy(a.v[0], st->vecs[vi], 64u);
                    ok = wf_isa_compare_call(st, emu, ref, &a, "rol-imm");
                }
            }
            break;
        }
        case WF_ISA_K_BSLLI_IMM:
        {
            static const uint32_t imms[] = { 0u, 1u, 2u, 3u, 4u, 7u, 8u, 12u, 15u, 16u, 17u, 31u, 255u };
            for (uint32_t ii = 0u; ok && ii < (uint32_t)(sizeof(imms) / sizeof(imms[0])); ii += 1u)
            {
                a.imm = imms[ii];
                for (uint32_t vi = 0u; ok && vi < BUSTER_ISA_VEC_BANK; vi += 1u)
                {
                    memcpy(a.v[0], st->vecs[vi], 64u);
                    ok = wf_isa_compare_call(st, emu, ref, &a, "bslli-imm");
                }
            }
            break;
        }
        case WF_ISA_K_EXT_128:
        {
            for (uint32_t imm = 0u; ok && imm < 4u; imm += 1u)
            {
                a.imm = imm;
                for (uint32_t vi = 0u; ok && vi < BUSTER_ISA_VEC_BANK; vi += 1u)
                {
                    memcpy(a.v[0], st->vecs[vi], 64u);
                    ok = wf_isa_compare_call(st, emu, ref, &a, "ext-128");
                }
            }
            break;
        }
        case WF_ISA_K_EXT_256:
        case WF_ISA_K_INS_256:
        {
            for (uint32_t imm = 0u; ok && imm < 2u; imm += 1u)
            {
                a.imm = imm;
                for (uint32_t vi = 0u; ok && vi < BUSTER_ISA_VEC_BANK; vi += 1u)
                {
                    memcpy(a.v[0], st->vecs[vi], 64u);
                    memcpy(a.v[1], st->vecs[(vi * 3u + 1u) % BUSTER_ISA_VEC_BANK], 64u);
                    ok = wf_isa_compare_call(st, emu, ref, &a, "ext-ins-256");
                }
            }
            break;
        }
        case WF_ISA_K_SHUF_IMM:
        {
            for (uint32_t imm = 0u; ok && imm < 256u; imm += 1u)
            {
                a.imm = imm;
                memcpy(a.v[0], st->vecs[imm % BUSTER_ISA_VEC_BANK], 64u);
                memcpy(a.v[1], st->vecs[(imm * 5u + 7u) % BUSTER_ISA_VEC_BANK], 64u);
                ok = wf_isa_compare_call(st, emu, ref, &a, "shuf-imm");
            }
            break;
        }
        case WF_ISA_K_ALIGNR_IMM:
        {
            for (uint32_t imm = 0u; ok && imm < 32u; imm += 1u)
            {
                a.imm = imm;
                for (uint32_t vi = 0u; ok && vi < 16u; vi += 1u)
                {
                    memcpy(a.v[0], st->vecs[vi], 64u);
                    memcpy(a.v[1], st->vecs[(vi + 7u) % BUSTER_ISA_VEC_BANK], 64u);
                    ok = wf_isa_compare_call(st, emu, ref, &a, "alignr-imm");
                }
            }
            break;
        }
        case WF_ISA_K_CMP_SD_MASK:
        {
            static const uint64_t fp[8] = {
                UINT64_C(0x0000000000000000), UINT64_C(0x8000000000000000),
                UINT64_C(0x3FF0000000000000), UINT64_C(0xBFF0000000000000),
                UINT64_C(0x4000000000000000), UINT64_C(0x7FF0000000000000),
                UINT64_C(0xFFF0000000000000), UINT64_C(0x7FF8000000000001),
            };
            for (uint32_t p = 0u; ok && p < 32u; p += 1u)
            {
                a.imm = p;
                for (uint32_t xi = 0u; ok && xi < 8u; xi += 1u)
                {
                    for (uint32_t yi = 0u; ok && yi < 8u; yi += 1u)
                    {
                        memcpy(a.v[0], &fp[xi], 8u);
                        memcpy(a.v[1], &fp[yi], 8u);
                        ok = wf_isa_compare_call(st, emu, ref, &a, "cmp-sd-mask");
                    }
                }
            }
            break;
        }
        case WF_ISA_K_LOAD:
        {
            const bool aligned = (emu->flags & BUSTER_ISA_F_ALIGNED64) != 0u;
            uint8_t* const rw = st->guard_src + st->page_size;
            const uint32_t step = aligned ? 64u : 1u;
            for (uint32_t off = 0u; ok && off <= 64u; off += step)
            {
                a.src_mem = rw + st->page_size - 64u - off;
                ok = wf_isa_compare_call(st, emu, ref, &a, "load");
            }
            break;
        }
        case WF_ISA_K_STORE:
        {
            const bool aligned = (emu->flags & BUSTER_ISA_F_ALIGNED64) != 0u;
            uint8_t* const emu_rw = st->guard_emu + st->page_size;
            uint8_t* const ref_rw = st->guard_ref + st->page_size;
            const uint32_t step = aligned ? 64u : 1u;
            for (uint32_t off = 0u; ok && off <= 64u; off += step)
            {
                const size_t at = st->page_size - 64u - off;
                memset(emu_rw + at - 64u, 0xCD, 128u + off);
                WfIsaArgs ae;
                memset(&ae, 0, sizeof(ae));
                memcpy(ae.v[0], st->vecs[off % BUSTER_ISA_VEC_BANK], 64u);
                ae.dst_mem = emu_rw + at;
                WfIsaOut dummy;
                memset(&dummy, 0, sizeof(dummy));
                emu->fn(&ae, &dummy);
                st->checks += 1u;
                if (memcmp(emu_rw + at, ae.v[0], 64u) != 0)
                {
                    fprintf(stderr, "wf_host_isa_test: FAIL %s: stored bytes mismatch\n", emu->name);
                    ok = false;
                }
                else if (st->has_zen5)
                {
                    memset(ref_rw + at - 64u, 0xCD, 128u + off);
                    WfIsaArgs ar = ae;
                    ar.dst_mem = ref_rw + at;
                    ref->fn(&ar, &dummy);
                    if (memcmp(emu_rw + at - 64u, ref_rw + at - 64u, 128u + off) != 0)
                    {
                        fprintf(stderr, "wf_host_isa_test: FAIL %s: emu vs ref unmasked store mismatch\n", emu->name);
                        ok = false;
                    }
                }
            }
            break;
        }
        case WF_ISA_K_MASK_LOAD:
        case WF_ISA_K_VM_LOAD:
        {
            ok = wf_isa_test_mask_load(st, emu, ref);
            break;
        }
        case WF_ISA_K_MASK_STORE:
        {
            ok = wf_isa_test_mask_store(st, emu, ref);
            break;
        }
        case WF_ISA_K_GATHER:
        case WF_ISA_K_MASK_GATHER:
        {
            ok = wf_isa_test_gather(st, emu, ref);
            break;
        }
        default:
        {
            fprintf(stderr, "wf_host_isa_test: FAIL %s: unhandled kind %u\n", emu->name, emu->kind);
            ok = false;
            break;
        }
    }
    return ok;
}

static bool wf_isa_test_aes_agreement(WfIsaSuite* st)
{
    static const size_t lens[] = { 0u, 1u, 7u, 15u, 16u, 17u, 31u, 32u, 48u, 63u, 64u, 65u, 127u, 128u, 256u };
    uint8_t buf[256];
    for (uint32_t i = 0u; i < 256u; i += 1u)
    {
        buf[i] = (uint8_t)((i * 73u + 29u) & 0xFFu);
    }
    bool ok = true;
    for (uint32_t li = 0u; ok && li < (uint32_t)(sizeof(lens) / sizeof(lens[0])); li += 1u)
    {
        uint8_t emu16[64];
        uint8_t emu64[64];
        wf_isa_aes_hash_emu(buf, lens[li], emu16, emu64);
        st->checks += 1u;
        if (memcmp(emu16, emu64, 64u) != 0)
        {
            fprintf(stderr, "wf_host_isa_test: FAIL AES 16B vs 64B hash mismatch in emu (len=%zu)\n", lens[li]);
            ok = false;
        }
        else if (st->has_zen5)
        {
            uint8_t ref16[64];
            uint8_t ref64[64];
            wf_isa_aes_hash_ref(buf, lens[li], ref16, ref64);
            st->checks += 1u;
            if (memcmp(ref16, ref64, 64u) != 0 || memcmp(emu64, ref64, 64u) != 0)
            {
                fprintf(stderr, "wf_host_isa_test: FAIL AES 16B vs 64B hash mismatch emu vs ref (len=%zu)\n", lens[li]);
                ok = false;
            }
        }
    }
    return ok;
}

// --- Source-coverage audit ---

static char* wf_isa_read_file(const char* path, size_t* out_len)
{
    FILE* const fp = fopen(path, "rb");
    char* buf = NULL;
    if (fp != NULL)
    {
        if (fseek(fp, 0, SEEK_END) == 0)
        {
            const long sz = ftell(fp);
            if (sz >= 0 && fseek(fp, 0, SEEK_SET) == 0)
            {
                buf = (char*)malloc((size_t)sz + 1u);
                if (buf != NULL)
                {
                    const size_t got = fread(buf, 1u, (size_t)sz, fp);
                    buf[got] = '\0';
                    if (out_len != NULL)
                    {
                        *out_len = got;
                    }
                }
            }
        }
        (void)fclose(fp);
    }
    return buf;
}

static bool wf_isa_table_has(const char* name, size_t len)
{
    bool found = false;
    for (uint32_t i = 0u; !found && i < wf_isa_entry_count_emu; i += 1u)
    {
        found = strlen(wf_isa_entries_emu[i].name) == len && memcmp(wf_isa_entries_emu[i].name, name, len) == 0;
    }
    return found;
}

static bool wf_isa_is_ident_char(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}

static bool wf_isa_needs_v3_layer(const char* tok, size_t len)
{
    bool needs = false;
    if (len >= 6u)
    {
        char tmp[128];
        if (len < sizeof(tmp))
        {
            memcpy(tmp, tok, len);
            tmp[len] = '\0';
            const bool is_mm512 = strncmp(tmp, "_mm512_", 7u) == 0;
            const bool is_k = strncmp(tmp, "_cvtu", 5u) == 0 || strncmp(tmp, "_cvtmask", 8u) == 0 ||
                              strncmp(tmp, "_kand", 5u) == 0 || strncmp(tmp, "_kor", 4u) == 0 ||
                              strncmp(tmp, "_knot", 5u) == 0 || strncmp(tmp, "_kadd", 5u) == 0 || strncmp(tmp, "_kortest", 8u) == 0;
            // AVX2 has the gathers whose mask is a vector itself.
            const bool is_vl = (strncmp(tmp, "_mm_", 4u) == 0 || strncmp(tmp, "_mm256_", 7u) == 0) && strstr(tmp, "_mask_i32gather") == NULL &&
                               (strstr(tmp, "_mask") != NULL || strstr(tmp, "_mmask") != NULL || strstr(tmp, "_gf2p8") != NULL || strstr(tmp, "_permutex") != NULL ||
                                strstr(tmp, "_compress") != NULL || strstr(tmp, "_expand") != NULL ||
                                strcmp(tmp, "_mm_mullo_epi64") == 0 || strcmp(tmp, "_mm_sra_epi64") == 0 ||
                                strcmp(tmp, "_mm_movepi8_mask") == 0 || strcmp(tmp, "_mm256_cvtepi16_epi8") == 0);
            needs = is_mm512 || is_k || is_vl;
        }
    }
    return needs;
}

static bool wf_isa_audit_source_file(const char* path, uint32_t* missing_count)
{
    size_t len = 0u;
    char* const text = wf_isa_read_file(path, &len);
    bool ok = text != NULL;
    if (!ok)
    {
        fprintf(stderr, "wf_host_isa_test: FAIL cannot read %s for source audit\n", path);
    }
    else
    {
        size_t i = 0u;
        while (i < len)
        {
            if (text[i] == '/' && i + 1u < len && text[i + 1u] == '/')
            {
                i += 2u;
                while (i < len && text[i] != '\n')
                {
                    i += 1u;
                }
            }
            else if (text[i] == '/' && i + 1u < len && text[i + 1u] == '*')
            {
                i += 2u;
                while (i + 1u < len && !(text[i] == '*' && text[i + 1u] == '/'))
                {
                    i += 1u;
                }
                i = i + 2u <= len ? i + 2u : len;
            }
            else if (text[i] == '"' || text[i] == '\'')
            {
                const char q = text[i++];
                while (i < len && text[i] != q)
                {
                    if (text[i] == '\\' && i + 1u < len)
                    {
                        i += 1u;
                    }
                    i += 1u;
                }
                if (i < len)
                {
                    i += 1u;
                }
            }
            else if (text[i] == '_')
            {
                const size_t start = i;
                while (i < len && wf_isa_is_ident_char(text[i]))
                {
                    i += 1u;
                }
                const size_t tlen = i - start;
                if (wf_isa_needs_v3_layer(text + start, tlen) && !wf_isa_table_has(text + start, tlen))
                {
                    fprintf(stderr, "wf_host_isa_test: FAIL source audit: %s uses '%.*s', missing from test table\n",
                            path, (int)tlen, text + start);
                    *missing_count += 1u;
                    ok = false;
                }
            }
            else
            {
                i += 1u;
            }
        }
        free(text);
    }
    return ok;
}

static bool wf_isa_audit_repo(const char* repo, uint32_t* out_header_ops, uint32_t* out_files_scanned)
{
    char path[4096];
    snprintf(path, sizeof(path), "%s/src/buster/isa.h", repo);
    size_t hlen = 0u;
    char* const htext = wf_isa_read_file(path, &hlen);
    bool ok = htext != NULL;
    uint32_t header_ops = 0u;
    uint32_t files_scanned = 0u;
    uint32_t missing = 0u;

    if (!ok)
    {
        fprintf(stderr, "wf_host_isa_test: FAIL cannot read %s\n", path);
    }
    else
    {
        const char* const sec_start = strstr(htext, "#elif defined(__AVX2__)");
        const char* const sec_end = sec_start != NULL ? strstr(sec_start, "\n#else\n") : NULL;
        if (sec_start == NULL || sec_end == NULL)
        {
            fprintf(stderr, "wf_host_isa_test: FAIL cannot locate #elif defined(__AVX2__) section in isa.h\n");
            ok = false;
        }
        else
        {
            bool* const seen = (bool*)calloc(wf_isa_entry_count_emu, sizeof(bool));
            if (seen == NULL)
            {
                ok = false;
            }
            else
            {
                const char* p = sec_start;
                while (p < sec_end)
                {
                    const char* nl = (const char*)memchr(p, '\n', (size_t)(sec_end - p));
                    const char* const line_end = nl != NULL ? nl : sec_end;
                    if (strncmp(p, "#define ", 8u) == 0)
                    {
                        const char* name = p + 8;
                        const char* end = name;
                        while (end < line_end && wf_isa_is_ident_char(*end))
                        {
                            end += 1;
                        }
                        const size_t nlen = (size_t)(end - name);
                        if (nlen >= 3u && (strncmp(name, "_mm", 3u) == 0 || strncmp(name, "_cvt", 4u) == 0 ||
                                           strncmp(name, "_k", 2u) == 0))
                        {
                            header_ops += 1u;
                            bool found = false;
                            for (uint32_t ti = 0u; !found && ti < wf_isa_entry_count_emu; ti += 1u)
                            {
                                if (strlen(wf_isa_entries_emu[ti].name) == nlen &&
                                    memcmp(wf_isa_entries_emu[ti].name, name, nlen) == 0)
                                {
                                    seen[ti] = true;
                                    found = true;
                                }
                            }
                            if (!found)
                            {
                                fprintf(stderr, "wf_host_isa_test: FAIL header audit: isa.h defines '%.*s' which is missing from test table\n",
                                        (int)nlen, name);
                                missing += 1u;
                                ok = false;
                            }
                        }
                    }
                    p = nl != NULL ? nl + 1 : sec_end;
                }
                for (uint32_t ti = 0u; ti < wf_isa_entry_count_emu; ti += 1u)
                {
                    if (!seen[ti])
                    {
                        fprintf(stderr, "wf_host_isa_test: FAIL header audit: table entry '%s' not defined in isa.h v3 layer\n",
                                wf_isa_entries_emu[ti].name);
                        ok = false;
                    }
                }
                free(seen);
            }
        }
        free(htext);
    }

    // Scan all sources of the compiler. Each of its directories has to have some, so that one that moves isn't left out.
    static const char* const directories[] = {
        "src/buster/compiler",
        "src/buster/compiler/cxx",
        "src/buster/compiler/opt",
        "src/buster/compiler/opt/x86_64",
    };
    for (size_t d = 0u; ok && d < sizeof(directories) / sizeof(directories[0]); d += 1u)
    {
        snprintf(path, sizeof(path), "%s/%s", repo, directories[d]);
        const uint32_t before = files_scanned;
        DIR* const dir = opendir(path);
        for (const struct dirent* de = dir != NULL ? readdir(dir) : NULL; de != NULL; de = readdir(dir))
        {
            const char* const fn = de->d_name;
            const size_t flen = strlen(fn);
            if (flen > 2u && (strcmp(fn + flen - 2u, ".c") == 0 || strcmp(fn + flen - 2u, ".h") == 0))
            {
                char fpath[4096];
                snprintf(fpath, sizeof(fpath), "%s/%s", path, fn);
                files_scanned += 1u;
                ok = wf_isa_audit_source_file(fpath, &missing) && ok;
            }
        }
        if (dir != NULL)
        {
            (void)closedir(dir);
        }
        if (files_scanned == before)
        {
            fprintf(stderr, "wf_host_isa_test: FAIL no sources in %s\n", path);
            ok = false;
        }
    }

    // Scan the drivers and the base's modules that the engine is built with. isa.h isn't one of them: it defines the operations.
    static const char* const driver_files[] = {
        "src/buster/base.h",
        "src/buster/os.h",
        "src/buster/os.c",
        "src/buster/cpu.h",
        "src/buster/cpu.c",
        "src/buster/app/cc.c",
        "src/buster/app/cc_start.c",
        "src/buster/app/opt.c",
        "src/buster/app/cxx.c",
        "src/tests/compiler/driver.c",
    };
    for (uint32_t fi = 0u; ok && fi < (uint32_t)(sizeof(driver_files) / sizeof(driver_files[0])); fi += 1u)
    {
        snprintf(path, sizeof(path), "%s/%s", repo, driver_files[fi]);
        files_scanned += 1u;
        ok = wf_isa_audit_source_file(path, &missing) && ok;
    }

    *out_header_ops = header_ops;
    *out_files_scanned = files_scanned;
    return ok && missing == 0u;
}

int main(int argc, char** argv)
{
    const char* repo = ".";
    const char* only = NULL;
    bool require_avx512 = false;
    bool quiet = false;
    bool ok = true;

    for (int i = 1; i < argc && ok; i += 1)
    {
        if (strcmp(argv[i], "--repo") == 0 && i + 1 < argc)
        {
            repo = argv[++i];
        }
        else if (strcmp(argv[i], "--only") == 0 && i + 1 < argc)
        {
            only = argv[++i];
        }
        else if (strcmp(argv[i], "--require-avx512") == 0)
        {
            require_avx512 = true;
        }
        else if (strcmp(argv[i], "--quiet") == 0)
        {
            quiet = true;
        }
        else
        {
            fprintf(stderr, "usage: wf_host_isa_test [--repo DIR] [--require-avx512] [--only NAME] [--quiet]\n");
            ok = false;
        }
    }

    const bool has_v3 = wf_isa_cpu_has_v3_set();
    const bool has_zen5 = wf_isa_cpu_has_zen5_set();
    if (ok && !has_v3)
    {
        fprintf(stderr, "wf_host_isa_test: FAIL host CPU lacks x86-64-v3 + AES-NI\n");
        ok = false;
    }
    if (ok && require_avx512 && !has_zen5)
    {
        fprintf(stderr, "wf_host_isa_test: FAIL --require-avx512 requested, but host CPU lacks the Zen 5 AVX-512 feature set\n");
        ok = false;
    }
    if (ok && wf_isa_entry_count_emu != wf_isa_entry_count_ref)
    {
        fprintf(stderr, "wf_host_isa_test: FAIL table count mismatch emu=%u ref=%u\n", wf_isa_entry_count_emu, wf_isa_entry_count_ref);
        ok = false;
    }
    for (uint32_t i = 0u; ok && i < wf_isa_entry_count_emu; i += 1u)
    {
        if (strcmp(wf_isa_entries_emu[i].name, wf_isa_entries_ref[i].name) != 0)
        {
            fprintf(stderr, "wf_host_isa_test: FAIL table alignment mismatch at %u: %s vs %s\n",
                    i, wf_isa_entries_emu[i].name, wf_isa_entries_ref[i].name);
            ok = false;
        }
    }

    uint32_t header_ops = 0u;
    uint32_t files_scanned = 0u;
    if (ok)
    {
        ok = wf_isa_audit_repo(repo, &header_ops, &files_scanned);
    }

    WfIsaSuite st;
    bool initialized = false;
    if (ok)
    {
        initialized = wf_isa_suite_init(&st, has_zen5, quiet);
        ok = initialized;
    }

    uint32_t tested = 0u;
    for (uint32_t i = 0u; ok && i < wf_isa_entry_count_emu; i += 1u)
    {
        if (only != NULL && strcmp(wf_isa_entries_emu[i].name, only) != 0)
        {
            continue;
        }
        tested += 1u;
        ok = wf_isa_test_entry(&st, &wf_isa_entries_emu[i], &wf_isa_entries_ref[i]);
    }
    if (ok && only != NULL && tested == 0u)
    {
        fprintf(stderr, "wf_host_isa_test: FAIL --only '%s' matched no operation\n", only);
        ok = false;
    }
    if (ok && only == NULL)
    {
        ok = wf_isa_test_aes_agreement(&st);
    }

    if (ok && !quiet)
    {
        printf("wf_host_isa_test: PASS (%u ops, %u header ops, %u source files audited, %llu checks, mode=%s)\n",
               tested, header_ops, files_scanned, (unsigned long long)st.checks,
               has_zen5 ? "v3-vs-avx512-silicon" : "v3-guard-aes-audit-only");
    }
    if (initialized)
    {
        wf_isa_suite_free(&st);
    }
    return ok ? 0 : 1;
}

#endif // BUSTER_ISA_TEST_MAIN
