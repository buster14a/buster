// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Wavefront optimizing path 16-wide AVX-512 16B-lane EVEX/VEX/legacy encoder, ELF64 ET_REL emitter,
// canonical AT&T asm oracle printer, and deterministic WFEVEX1 fixture codec (#5525, #5287).
//
// Layout:
//   1. 64-byte ZMM-resident opcode lookup tables (wf_wenc_tbl_*) & validation metadata (wf_wenc_meta).
//   2. Pre-encode legality & ISA-mask validator (wf_wide_enc_required_isa, wf_wide_enc_validate_insn).
//   3. Single vectorized 16-wide AVX-512 16B-lane encoder (wf_wide_enc_encode_batch).
//   4. Standalone ELF64 ET_REL writer (wf_wide_enc_write_elf).
//   5. Canonical AT&T assembly printer for LLVM MC oracle parity (wf_wide_enc_emit_asm).
//   6. Deterministic WFEVEX1 + CRC32C binary fixture serializer/reader (wf_wide_enc_fixture_*).
#pragma once

#include <elf.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <buster/compiler/c_wavefront_opt_enc_wide.h>
#include <buster/compiler/host_isa.h>

// Encoding family & packed table bit layouts for 1-uop VPERMB lookups.
#define BUSTER_WF_WENC_K_NONE 0u
#define BUSTER_WF_WENC_K_EVEX 1u
#define BUSTER_WF_WENC_K_VEX 2u
#define BUSTER_WF_WENC_K_LEGACY 3u

#define BUSTER_WF_WENC_MM_NONE 0u
#define BUSTER_WF_WENC_MM_0F 1u
#define BUSTER_WF_WENC_MM_0F38 2u
#define BUSTER_WF_WENC_MM_0F3A 3u

#define BUSTER_WF_WENC_PP_NONE 0u
#define BUSTER_WF_WENC_PP_66 1u
#define BUSTER_WF_WENC_PP_F3 2u
#define BUSTER_WF_WENC_PP_F2 3u

#define BUSTER_WF_WENC_ENC(kind, mm, pp, w, imm)                                                                               \
    ((uint8_t)(((kind) & 3u) | (((mm) & 3u) << 2) | (((pp) & 3u) << 4) | (((w) & 1u) << 6) | (((imm) & 1u) << 7)))

#define BUSTER_WF_WENC_TM_SCALE1 0u
#define BUSTER_WF_WENC_TM_SCALE4 1u
#define BUSTER_WF_WENC_TM_SCALE8 2u
#define BUSTER_WF_WENC_TM_FVM 3u
#define BUSTER_WF_WENC_TM_FV32 4u
#define BUSTER_WF_WENC_TM_FV64 5u

#define BUSTER_WF_WENC_REXT_NONE 0u
#define BUSTER_WF_WENC_REXT_1 1u
#define BUSTER_WF_WENC_REXT_3 2u

#define BUSTER_WF_WENC_DISP(tm, rext, vvvv, vex_vl, no_mrm)                                                                    \
    ((uint8_t)(((tm) & 7u) | (((rext) & 3u) << 3) | (((vvvv) & 1u) << 5) | (((vex_vl) & 1u) << 6) | (((no_mrm) & 1u) << 7)))

// Validation & assembly formatting flags.
#define BUSTER_WF_WMF_STORE_MEM (UINT16_C(1) << 0)
#define BUSTER_WF_WMF_REG_ONLY (UINT16_C(1) << 1)
#define BUSTER_WF_WMF_MEM_ONLY (UINT16_C(1) << 2)
#define BUSTER_WF_WMF_MASK_OK (UINT16_C(1) << 3)
#define BUSTER_WF_WMF_ZERO_OK (UINT16_C(1) << 4)
#define BUSTER_WF_WMF_MASK_DST (UINT16_C(1) << 5)
#define BUSTER_WF_WMF_BCAST_OK (UINT16_C(1) << 6)
#define BUSTER_WF_WMF_USES_VL (UINT16_C(1) << 7)
#define BUSTER_WF_WMF_VEX_VL12 (UINT16_C(1) << 8)
#define BUSTER_WF_WMF_EVEX_DUAL_VEX (UINT16_C(1) << 9)
#define BUSTER_WF_WMF_USES_VVVV (UINT16_C(1) << 10)
#define BUSTER_WF_WMF_HAS_IMM8 (UINT16_C(1) << 11)
#define BUSTER_WF_WMF_MR_DIR (UINT16_C(1) << 12)
#define BUSTER_WF_WMF_RMV_ORDER (UINT16_C(1) << 13)
#define BUSTER_WF_WMF_VM_EXT (UINT16_C(1) << 14)

typedef enum WfWideEncRegKind
{
    WF_WENC_RK_NONE = 0,
    WF_WENC_RK_VEC32 = 1,
    WF_WENC_RK_VEC16 = 2,
    WF_WENC_RK_GPR32 = 3,
    WF_WENC_RK_GPR64 = 4,
    WF_WENC_RK_KMASK = 5,
} WfWideEncRegKind;

typedef struct WfWideEncOpMeta WfWideEncOpMeta;
struct WfWideEncOpMeta
{
    const char* mnemonic;
    uint64_t base_isa;
    uint16_t flags;
    uint8_t reg_kind;
    uint8_t rm_reg_kind;
    uint8_t vvvv_kind;
    uint8_t bcast_elem;
};

static const uint8_t wf_wenc_tbl_op[64] __attribute__((aligned(64))) = {
    [WF_WENC_NOP] = 0x00u,
    [WF_WENC_RET] = 0xC3u,
    [WF_WENC_VMOVDQU8_LOAD] = 0x6Fu,
    [WF_WENC_VMOVDQU8_STORE] = 0x7Fu,
    [WF_WENC_VMOVDQU16_LOAD] = 0x6Fu,
    [WF_WENC_VMOVDQU16_STORE] = 0x7Fu,
    [WF_WENC_VMOVDQU32_LOAD] = 0x6Fu,
    [WF_WENC_VMOVDQU32_STORE] = 0x7Fu,
    [WF_WENC_VMOVDQU64_LOAD] = 0x6Fu,
    [WF_WENC_VMOVDQU64_STORE] = 0x7Fu,
    [WF_WENC_VPXORD] = 0xEFu,
    [WF_WENC_VPXORQ] = 0xEFu,
    [WF_WENC_VFMADD231PS] = 0xB8u,
    [WF_WENC_VFMADD231PD] = 0xB8u,
    [WF_WENC_VPCOMPRESSB] = 0x63u,
    [WF_WENC_VPCOMPRESSD] = 0x8Bu,
    [WF_WENC_VPCOMPRESSQ] = 0x8Bu,
    [WF_WENC_VPCMPEQB] = 0x74u,
    [WF_WENC_VPCMPEQD] = 0x76u,
    [WF_WENC_VPCMPEQQ] = 0x29u,
    [WF_WENC_VPSHUFB] = 0x00u,
    [WF_WENC_VPERMB] = 0x8Du,
    [WF_WENC_VPCLMULQDQ] = 0x44u,
    [WF_WENC_VPMOVMSKB] = 0xD7u,
    [WF_WENC_KMOVB_LOAD] = 0x90u,
    [WF_WENC_KMOVB_STORE] = 0x91u,
    [WF_WENC_KMOVB_FROM_GPR] = 0x92u,
    [WF_WENC_KMOVB_TO_GPR] = 0x93u,
    [WF_WENC_KMOVW_LOAD] = 0x90u,
    [WF_WENC_KMOVW_STORE] = 0x91u,
    [WF_WENC_KMOVW_FROM_GPR] = 0x92u,
    [WF_WENC_KMOVW_TO_GPR] = 0x93u,
    [WF_WENC_KMOVD_LOAD] = 0x90u,
    [WF_WENC_KMOVD_STORE] = 0x91u,
    [WF_WENC_KMOVD_FROM_GPR] = 0x92u,
    [WF_WENC_KMOVD_TO_GPR] = 0x93u,
    [WF_WENC_KMOVQ_LOAD] = 0x90u,
    [WF_WENC_KMOVQ_STORE] = 0x91u,
    [WF_WENC_KMOVQ_FROM_GPR] = 0x92u,
    [WF_WENC_KMOVQ_TO_GPR] = 0x93u,
    [WF_WENC_SHLX32] = 0xF7u,
    [WF_WENC_SHLX64] = 0xF7u,
    [WF_WENC_SHRX32] = 0xF7u,
    [WF_WENC_SHRX64] = 0xF7u,
    [WF_WENC_SARX32] = 0xF7u,
    [WF_WENC_SARX64] = 0xF7u,
    [WF_WENC_ANDN32] = 0xF2u,
    [WF_WENC_ANDN64] = 0xF2u,
    [WF_WENC_BLSR32] = 0xF3u,
    [WF_WENC_BLSR64] = 0xF3u,
    [WF_WENC_BLSI32] = 0xF3u,
    [WF_WENC_BLSI64] = 0xF3u,
    [WF_WENC_PCLMULQDQ] = 0x44u,
    [WF_WENC_TZCNT32] = 0xBCu,
    [WF_WENC_TZCNT64] = 0xBCu,
    [WF_WENC_LZCNT32] = 0xBDu,
    [WF_WENC_LZCNT64] = 0xBDu,
    [WF_WENC_POPCNT32] = 0xB8u,
    [WF_WENC_POPCNT64] = 0xB8u,
    [WF_WENC_MOVUPS_LOAD] = 0x10u,
    [WF_WENC_MOVUPS_STORE] = 0x11u,
    [WF_WENC_XORPS] = 0x57u,
};

static const uint8_t wf_wenc_tbl_enc[64] __attribute__((aligned(64))) = {
    [WF_WENC_NOP] = BUSTER_WF_WENC_ENC(BUSTER_WF_WENC_K_NONE, BUSTER_WF_WENC_MM_NONE, BUSTER_WF_WENC_PP_NONE, 0u, 0u),
    [WF_WENC_RET] = BUSTER_WF_WENC_ENC(BUSTER_WF_WENC_K_NONE, BUSTER_WF_WENC_MM_NONE, BUSTER_WF_WENC_PP_NONE, 0u, 0u),
    [WF_WENC_VMOVDQU8_LOAD] = BUSTER_WF_WENC_ENC(BUSTER_WF_WENC_K_EVEX, BUSTER_WF_WENC_MM_0F, BUSTER_WF_WENC_PP_F2, 0u, 0u),
    [WF_WENC_VMOVDQU8_STORE] = BUSTER_WF_WENC_ENC(BUSTER_WF_WENC_K_EVEX, BUSTER_WF_WENC_MM_0F, BUSTER_WF_WENC_PP_F2, 0u, 0u),
    [WF_WENC_VMOVDQU16_LOAD] = BUSTER_WF_WENC_ENC(BUSTER_WF_WENC_K_EVEX, BUSTER_WF_WENC_MM_0F, BUSTER_WF_WENC_PP_F2, 1u, 0u),
    [WF_WENC_VMOVDQU16_STORE] = BUSTER_WF_WENC_ENC(BUSTER_WF_WENC_K_EVEX, BUSTER_WF_WENC_MM_0F, BUSTER_WF_WENC_PP_F2, 1u, 0u),
    [WF_WENC_VMOVDQU32_LOAD] = BUSTER_WF_WENC_ENC(BUSTER_WF_WENC_K_EVEX, BUSTER_WF_WENC_MM_0F, BUSTER_WF_WENC_PP_F3, 0u, 0u),
    [WF_WENC_VMOVDQU32_STORE] = BUSTER_WF_WENC_ENC(BUSTER_WF_WENC_K_EVEX, BUSTER_WF_WENC_MM_0F, BUSTER_WF_WENC_PP_F3, 0u, 0u),
    [WF_WENC_VMOVDQU64_LOAD] = BUSTER_WF_WENC_ENC(BUSTER_WF_WENC_K_EVEX, BUSTER_WF_WENC_MM_0F, BUSTER_WF_WENC_PP_F3, 1u, 0u),
    [WF_WENC_VMOVDQU64_STORE] = BUSTER_WF_WENC_ENC(BUSTER_WF_WENC_K_EVEX, BUSTER_WF_WENC_MM_0F, BUSTER_WF_WENC_PP_F3, 1u, 0u),
    [WF_WENC_VPXORD] = BUSTER_WF_WENC_ENC(BUSTER_WF_WENC_K_EVEX, BUSTER_WF_WENC_MM_0F, BUSTER_WF_WENC_PP_66, 0u, 0u),
    [WF_WENC_VPXORQ] = BUSTER_WF_WENC_ENC(BUSTER_WF_WENC_K_EVEX, BUSTER_WF_WENC_MM_0F, BUSTER_WF_WENC_PP_66, 1u, 0u),
    [WF_WENC_VFMADD231PS] = BUSTER_WF_WENC_ENC(BUSTER_WF_WENC_K_EVEX, BUSTER_WF_WENC_MM_0F38, BUSTER_WF_WENC_PP_66, 0u, 0u),
    [WF_WENC_VFMADD231PD] = BUSTER_WF_WENC_ENC(BUSTER_WF_WENC_K_EVEX, BUSTER_WF_WENC_MM_0F38, BUSTER_WF_WENC_PP_66, 1u, 0u),
    [WF_WENC_VPCOMPRESSB] = BUSTER_WF_WENC_ENC(BUSTER_WF_WENC_K_EVEX, BUSTER_WF_WENC_MM_0F38, BUSTER_WF_WENC_PP_66, 0u, 0u),
    [WF_WENC_VPCOMPRESSD] = BUSTER_WF_WENC_ENC(BUSTER_WF_WENC_K_EVEX, BUSTER_WF_WENC_MM_0F38, BUSTER_WF_WENC_PP_66, 0u, 0u),
    [WF_WENC_VPCOMPRESSQ] = BUSTER_WF_WENC_ENC(BUSTER_WF_WENC_K_EVEX, BUSTER_WF_WENC_MM_0F38, BUSTER_WF_WENC_PP_66, 1u, 0u),
    [WF_WENC_VPCMPEQB] = BUSTER_WF_WENC_ENC(BUSTER_WF_WENC_K_EVEX, BUSTER_WF_WENC_MM_0F, BUSTER_WF_WENC_PP_66, 0u, 0u),
    [WF_WENC_VPCMPEQD] = BUSTER_WF_WENC_ENC(BUSTER_WF_WENC_K_EVEX, BUSTER_WF_WENC_MM_0F, BUSTER_WF_WENC_PP_66, 0u, 0u),
    [WF_WENC_VPCMPEQQ] = BUSTER_WF_WENC_ENC(BUSTER_WF_WENC_K_EVEX, BUSTER_WF_WENC_MM_0F38, BUSTER_WF_WENC_PP_66, 1u, 0u),
    [WF_WENC_VPSHUFB] = BUSTER_WF_WENC_ENC(BUSTER_WF_WENC_K_EVEX, BUSTER_WF_WENC_MM_0F38, BUSTER_WF_WENC_PP_66, 0u, 0u),
    [WF_WENC_VPERMB] = BUSTER_WF_WENC_ENC(BUSTER_WF_WENC_K_EVEX, BUSTER_WF_WENC_MM_0F38, BUSTER_WF_WENC_PP_66, 0u, 0u),
    [WF_WENC_VPCLMULQDQ] = BUSTER_WF_WENC_ENC(BUSTER_WF_WENC_K_EVEX, BUSTER_WF_WENC_MM_0F3A, BUSTER_WF_WENC_PP_66, 0u, 1u),
    [WF_WENC_VPMOVMSKB] = BUSTER_WF_WENC_ENC(BUSTER_WF_WENC_K_VEX, BUSTER_WF_WENC_MM_0F, BUSTER_WF_WENC_PP_66, 0u, 0u),
    [WF_WENC_KMOVB_LOAD] = BUSTER_WF_WENC_ENC(BUSTER_WF_WENC_K_VEX, BUSTER_WF_WENC_MM_0F, BUSTER_WF_WENC_PP_66, 0u, 0u),
    [WF_WENC_KMOVB_STORE] = BUSTER_WF_WENC_ENC(BUSTER_WF_WENC_K_VEX, BUSTER_WF_WENC_MM_0F, BUSTER_WF_WENC_PP_66, 0u, 0u),
    [WF_WENC_KMOVB_FROM_GPR] = BUSTER_WF_WENC_ENC(BUSTER_WF_WENC_K_VEX, BUSTER_WF_WENC_MM_0F, BUSTER_WF_WENC_PP_66, 0u, 0u),
    [WF_WENC_KMOVB_TO_GPR] = BUSTER_WF_WENC_ENC(BUSTER_WF_WENC_K_VEX, BUSTER_WF_WENC_MM_0F, BUSTER_WF_WENC_PP_66, 0u, 0u),
    [WF_WENC_KMOVW_LOAD] = BUSTER_WF_WENC_ENC(BUSTER_WF_WENC_K_VEX, BUSTER_WF_WENC_MM_0F, BUSTER_WF_WENC_PP_NONE, 0u, 0u),
    [WF_WENC_KMOVW_STORE] = BUSTER_WF_WENC_ENC(BUSTER_WF_WENC_K_VEX, BUSTER_WF_WENC_MM_0F, BUSTER_WF_WENC_PP_NONE, 0u, 0u),
    [WF_WENC_KMOVW_FROM_GPR] = BUSTER_WF_WENC_ENC(BUSTER_WF_WENC_K_VEX, BUSTER_WF_WENC_MM_0F, BUSTER_WF_WENC_PP_NONE, 0u, 0u),
    [WF_WENC_KMOVW_TO_GPR] = BUSTER_WF_WENC_ENC(BUSTER_WF_WENC_K_VEX, BUSTER_WF_WENC_MM_0F, BUSTER_WF_WENC_PP_NONE, 0u, 0u),
    [WF_WENC_KMOVD_LOAD] = BUSTER_WF_WENC_ENC(BUSTER_WF_WENC_K_VEX, BUSTER_WF_WENC_MM_0F, BUSTER_WF_WENC_PP_66, 1u, 0u),
    [WF_WENC_KMOVD_STORE] = BUSTER_WF_WENC_ENC(BUSTER_WF_WENC_K_VEX, BUSTER_WF_WENC_MM_0F, BUSTER_WF_WENC_PP_66, 1u, 0u),
    [WF_WENC_KMOVD_FROM_GPR] = BUSTER_WF_WENC_ENC(BUSTER_WF_WENC_K_VEX, BUSTER_WF_WENC_MM_0F, BUSTER_WF_WENC_PP_F2, 0u, 0u),
    [WF_WENC_KMOVD_TO_GPR] = BUSTER_WF_WENC_ENC(BUSTER_WF_WENC_K_VEX, BUSTER_WF_WENC_MM_0F, BUSTER_WF_WENC_PP_F2, 0u, 0u),
    [WF_WENC_KMOVQ_LOAD] = BUSTER_WF_WENC_ENC(BUSTER_WF_WENC_K_VEX, BUSTER_WF_WENC_MM_0F, BUSTER_WF_WENC_PP_NONE, 1u, 0u),
    [WF_WENC_KMOVQ_STORE] = BUSTER_WF_WENC_ENC(BUSTER_WF_WENC_K_VEX, BUSTER_WF_WENC_MM_0F, BUSTER_WF_WENC_PP_NONE, 1u, 0u),
    [WF_WENC_KMOVQ_FROM_GPR] = BUSTER_WF_WENC_ENC(BUSTER_WF_WENC_K_VEX, BUSTER_WF_WENC_MM_0F, BUSTER_WF_WENC_PP_F2, 1u, 0u),
    [WF_WENC_KMOVQ_TO_GPR] = BUSTER_WF_WENC_ENC(BUSTER_WF_WENC_K_VEX, BUSTER_WF_WENC_MM_0F, BUSTER_WF_WENC_PP_F2, 1u, 0u),
    [WF_WENC_SHLX32] = BUSTER_WF_WENC_ENC(BUSTER_WF_WENC_K_VEX, BUSTER_WF_WENC_MM_0F38, BUSTER_WF_WENC_PP_66, 0u, 0u),
    [WF_WENC_SHLX64] = BUSTER_WF_WENC_ENC(BUSTER_WF_WENC_K_VEX, BUSTER_WF_WENC_MM_0F38, BUSTER_WF_WENC_PP_66, 1u, 0u),
    [WF_WENC_SHRX32] = BUSTER_WF_WENC_ENC(BUSTER_WF_WENC_K_VEX, BUSTER_WF_WENC_MM_0F38, BUSTER_WF_WENC_PP_F2, 0u, 0u),
    [WF_WENC_SHRX64] = BUSTER_WF_WENC_ENC(BUSTER_WF_WENC_K_VEX, BUSTER_WF_WENC_MM_0F38, BUSTER_WF_WENC_PP_F2, 1u, 0u),
    [WF_WENC_SARX32] = BUSTER_WF_WENC_ENC(BUSTER_WF_WENC_K_VEX, BUSTER_WF_WENC_MM_0F38, BUSTER_WF_WENC_PP_F3, 0u, 0u),
    [WF_WENC_SARX64] = BUSTER_WF_WENC_ENC(BUSTER_WF_WENC_K_VEX, BUSTER_WF_WENC_MM_0F38, BUSTER_WF_WENC_PP_F3, 1u, 0u),
    [WF_WENC_ANDN32] = BUSTER_WF_WENC_ENC(BUSTER_WF_WENC_K_VEX, BUSTER_WF_WENC_MM_0F38, BUSTER_WF_WENC_PP_NONE, 0u, 0u),
    [WF_WENC_ANDN64] = BUSTER_WF_WENC_ENC(BUSTER_WF_WENC_K_VEX, BUSTER_WF_WENC_MM_0F38, BUSTER_WF_WENC_PP_NONE, 1u, 0u),
    [WF_WENC_BLSR32] = BUSTER_WF_WENC_ENC(BUSTER_WF_WENC_K_VEX, BUSTER_WF_WENC_MM_0F38, BUSTER_WF_WENC_PP_NONE, 0u, 0u),
    [WF_WENC_BLSR64] = BUSTER_WF_WENC_ENC(BUSTER_WF_WENC_K_VEX, BUSTER_WF_WENC_MM_0F38, BUSTER_WF_WENC_PP_NONE, 1u, 0u),
    [WF_WENC_BLSI32] = BUSTER_WF_WENC_ENC(BUSTER_WF_WENC_K_VEX, BUSTER_WF_WENC_MM_0F38, BUSTER_WF_WENC_PP_NONE, 0u, 0u),
    [WF_WENC_BLSI64] = BUSTER_WF_WENC_ENC(BUSTER_WF_WENC_K_VEX, BUSTER_WF_WENC_MM_0F38, BUSTER_WF_WENC_PP_NONE, 1u, 0u),
    [WF_WENC_PCLMULQDQ] = BUSTER_WF_WENC_ENC(BUSTER_WF_WENC_K_LEGACY, BUSTER_WF_WENC_MM_0F3A, BUSTER_WF_WENC_PP_66, 0u, 1u),
    [WF_WENC_TZCNT32] = BUSTER_WF_WENC_ENC(BUSTER_WF_WENC_K_LEGACY, BUSTER_WF_WENC_MM_0F, BUSTER_WF_WENC_PP_F3, 0u, 0u),
    [WF_WENC_TZCNT64] = BUSTER_WF_WENC_ENC(BUSTER_WF_WENC_K_LEGACY, BUSTER_WF_WENC_MM_0F, BUSTER_WF_WENC_PP_F3, 1u, 0u),
    [WF_WENC_LZCNT32] = BUSTER_WF_WENC_ENC(BUSTER_WF_WENC_K_LEGACY, BUSTER_WF_WENC_MM_0F, BUSTER_WF_WENC_PP_F3, 0u, 0u),
    [WF_WENC_LZCNT64] = BUSTER_WF_WENC_ENC(BUSTER_WF_WENC_K_LEGACY, BUSTER_WF_WENC_MM_0F, BUSTER_WF_WENC_PP_F3, 1u, 0u),
    [WF_WENC_POPCNT32] = BUSTER_WF_WENC_ENC(BUSTER_WF_WENC_K_LEGACY, BUSTER_WF_WENC_MM_0F, BUSTER_WF_WENC_PP_F3, 0u, 0u),
    [WF_WENC_POPCNT64] = BUSTER_WF_WENC_ENC(BUSTER_WF_WENC_K_LEGACY, BUSTER_WF_WENC_MM_0F, BUSTER_WF_WENC_PP_F3, 1u, 0u),
    [WF_WENC_MOVUPS_LOAD] = BUSTER_WF_WENC_ENC(BUSTER_WF_WENC_K_LEGACY, BUSTER_WF_WENC_MM_0F, BUSTER_WF_WENC_PP_NONE, 0u, 0u),
    [WF_WENC_MOVUPS_STORE] = BUSTER_WF_WENC_ENC(BUSTER_WF_WENC_K_LEGACY, BUSTER_WF_WENC_MM_0F, BUSTER_WF_WENC_PP_NONE, 0u, 0u),
    [WF_WENC_XORPS] = BUSTER_WF_WENC_ENC(BUSTER_WF_WENC_K_LEGACY, BUSTER_WF_WENC_MM_0F, BUSTER_WF_WENC_PP_NONE, 0u, 0u),
};

static const uint8_t wf_wenc_tbl_disp[64] __attribute__((aligned(64))) = {
    [WF_WENC_NOP] = BUSTER_WF_WENC_DISP(BUSTER_WF_WENC_TM_SCALE1, BUSTER_WF_WENC_REXT_NONE, 0u, 0u, 1u),
    [WF_WENC_RET] = BUSTER_WF_WENC_DISP(BUSTER_WF_WENC_TM_SCALE1, BUSTER_WF_WENC_REXT_NONE, 0u, 0u, 1u),
    [WF_WENC_VMOVDQU8_LOAD] = BUSTER_WF_WENC_DISP(BUSTER_WF_WENC_TM_FVM, BUSTER_WF_WENC_REXT_NONE, 0u, 0u, 0u),
    [WF_WENC_VMOVDQU8_STORE] = BUSTER_WF_WENC_DISP(BUSTER_WF_WENC_TM_FVM, BUSTER_WF_WENC_REXT_NONE, 0u, 0u, 0u),
    [WF_WENC_VMOVDQU16_LOAD] = BUSTER_WF_WENC_DISP(BUSTER_WF_WENC_TM_FVM, BUSTER_WF_WENC_REXT_NONE, 0u, 0u, 0u),
    [WF_WENC_VMOVDQU16_STORE] = BUSTER_WF_WENC_DISP(BUSTER_WF_WENC_TM_FVM, BUSTER_WF_WENC_REXT_NONE, 0u, 0u, 0u),
    [WF_WENC_VMOVDQU32_LOAD] = BUSTER_WF_WENC_DISP(BUSTER_WF_WENC_TM_FVM, BUSTER_WF_WENC_REXT_NONE, 0u, 0u, 0u),
    [WF_WENC_VMOVDQU32_STORE] = BUSTER_WF_WENC_DISP(BUSTER_WF_WENC_TM_FVM, BUSTER_WF_WENC_REXT_NONE, 0u, 0u, 0u),
    [WF_WENC_VMOVDQU64_LOAD] = BUSTER_WF_WENC_DISP(BUSTER_WF_WENC_TM_FVM, BUSTER_WF_WENC_REXT_NONE, 0u, 0u, 0u),
    [WF_WENC_VMOVDQU64_STORE] = BUSTER_WF_WENC_DISP(BUSTER_WF_WENC_TM_FVM, BUSTER_WF_WENC_REXT_NONE, 0u, 0u, 0u),
    [WF_WENC_VPXORD] = BUSTER_WF_WENC_DISP(BUSTER_WF_WENC_TM_FV32, BUSTER_WF_WENC_REXT_NONE, 1u, 0u, 0u),
    [WF_WENC_VPXORQ] = BUSTER_WF_WENC_DISP(BUSTER_WF_WENC_TM_FV64, BUSTER_WF_WENC_REXT_NONE, 1u, 0u, 0u),
    [WF_WENC_VFMADD231PS] = BUSTER_WF_WENC_DISP(BUSTER_WF_WENC_TM_FV32, BUSTER_WF_WENC_REXT_NONE, 1u, 0u, 0u),
    [WF_WENC_VFMADD231PD] = BUSTER_WF_WENC_DISP(BUSTER_WF_WENC_TM_FV64, BUSTER_WF_WENC_REXT_NONE, 1u, 0u, 0u),
    [WF_WENC_VPCOMPRESSB] = BUSTER_WF_WENC_DISP(BUSTER_WF_WENC_TM_SCALE1, BUSTER_WF_WENC_REXT_NONE, 0u, 0u, 0u),
    [WF_WENC_VPCOMPRESSD] = BUSTER_WF_WENC_DISP(BUSTER_WF_WENC_TM_SCALE4, BUSTER_WF_WENC_REXT_NONE, 0u, 0u, 0u),
    [WF_WENC_VPCOMPRESSQ] = BUSTER_WF_WENC_DISP(BUSTER_WF_WENC_TM_SCALE8, BUSTER_WF_WENC_REXT_NONE, 0u, 0u, 0u),
    [WF_WENC_VPCMPEQB] = BUSTER_WF_WENC_DISP(BUSTER_WF_WENC_TM_FVM, BUSTER_WF_WENC_REXT_NONE, 1u, 0u, 0u),
    [WF_WENC_VPCMPEQD] = BUSTER_WF_WENC_DISP(BUSTER_WF_WENC_TM_FV32, BUSTER_WF_WENC_REXT_NONE, 1u, 0u, 0u),
    [WF_WENC_VPCMPEQQ] = BUSTER_WF_WENC_DISP(BUSTER_WF_WENC_TM_FV64, BUSTER_WF_WENC_REXT_NONE, 1u, 0u, 0u),
    [WF_WENC_VPSHUFB] = BUSTER_WF_WENC_DISP(BUSTER_WF_WENC_TM_FVM, BUSTER_WF_WENC_REXT_NONE, 1u, 0u, 0u),
    [WF_WENC_VPERMB] = BUSTER_WF_WENC_DISP(BUSTER_WF_WENC_TM_FVM, BUSTER_WF_WENC_REXT_NONE, 1u, 0u, 0u),
    [WF_WENC_VPCLMULQDQ] = BUSTER_WF_WENC_DISP(BUSTER_WF_WENC_TM_FVM, BUSTER_WF_WENC_REXT_NONE, 1u, 0u, 0u),
    [WF_WENC_VPMOVMSKB] = BUSTER_WF_WENC_DISP(BUSTER_WF_WENC_TM_SCALE1, BUSTER_WF_WENC_REXT_NONE, 0u, 1u, 0u),
    [WF_WENC_KMOVB_LOAD] = BUSTER_WF_WENC_DISP(BUSTER_WF_WENC_TM_SCALE1, BUSTER_WF_WENC_REXT_NONE, 0u, 0u, 0u),
    [WF_WENC_KMOVB_STORE] = BUSTER_WF_WENC_DISP(BUSTER_WF_WENC_TM_SCALE1, BUSTER_WF_WENC_REXT_NONE, 0u, 0u, 0u),
    [WF_WENC_KMOVB_FROM_GPR] = BUSTER_WF_WENC_DISP(BUSTER_WF_WENC_TM_SCALE1, BUSTER_WF_WENC_REXT_NONE, 0u, 0u, 0u),
    [WF_WENC_KMOVB_TO_GPR] = BUSTER_WF_WENC_DISP(BUSTER_WF_WENC_TM_SCALE1, BUSTER_WF_WENC_REXT_NONE, 0u, 0u, 0u),
    [WF_WENC_KMOVW_LOAD] = BUSTER_WF_WENC_DISP(BUSTER_WF_WENC_TM_SCALE1, BUSTER_WF_WENC_REXT_NONE, 0u, 0u, 0u),
    [WF_WENC_KMOVW_STORE] = BUSTER_WF_WENC_DISP(BUSTER_WF_WENC_TM_SCALE1, BUSTER_WF_WENC_REXT_NONE, 0u, 0u, 0u),
    [WF_WENC_KMOVW_FROM_GPR] = BUSTER_WF_WENC_DISP(BUSTER_WF_WENC_TM_SCALE1, BUSTER_WF_WENC_REXT_NONE, 0u, 0u, 0u),
    [WF_WENC_KMOVW_TO_GPR] = BUSTER_WF_WENC_DISP(BUSTER_WF_WENC_TM_SCALE1, BUSTER_WF_WENC_REXT_NONE, 0u, 0u, 0u),
    [WF_WENC_KMOVD_LOAD] = BUSTER_WF_WENC_DISP(BUSTER_WF_WENC_TM_SCALE1, BUSTER_WF_WENC_REXT_NONE, 0u, 0u, 0u),
    [WF_WENC_KMOVD_STORE] = BUSTER_WF_WENC_DISP(BUSTER_WF_WENC_TM_SCALE1, BUSTER_WF_WENC_REXT_NONE, 0u, 0u, 0u),
    [WF_WENC_KMOVD_FROM_GPR] = BUSTER_WF_WENC_DISP(BUSTER_WF_WENC_TM_SCALE1, BUSTER_WF_WENC_REXT_NONE, 0u, 0u, 0u),
    [WF_WENC_KMOVD_TO_GPR] = BUSTER_WF_WENC_DISP(BUSTER_WF_WENC_TM_SCALE1, BUSTER_WF_WENC_REXT_NONE, 0u, 0u, 0u),
    [WF_WENC_KMOVQ_LOAD] = BUSTER_WF_WENC_DISP(BUSTER_WF_WENC_TM_SCALE1, BUSTER_WF_WENC_REXT_NONE, 0u, 0u, 0u),
    [WF_WENC_KMOVQ_STORE] = BUSTER_WF_WENC_DISP(BUSTER_WF_WENC_TM_SCALE1, BUSTER_WF_WENC_REXT_NONE, 0u, 0u, 0u),
    [WF_WENC_KMOVQ_FROM_GPR] = BUSTER_WF_WENC_DISP(BUSTER_WF_WENC_TM_SCALE1, BUSTER_WF_WENC_REXT_NONE, 0u, 0u, 0u),
    [WF_WENC_KMOVQ_TO_GPR] = BUSTER_WF_WENC_DISP(BUSTER_WF_WENC_TM_SCALE1, BUSTER_WF_WENC_REXT_NONE, 0u, 0u, 0u),
    [WF_WENC_SHLX32] = BUSTER_WF_WENC_DISP(BUSTER_WF_WENC_TM_SCALE1, BUSTER_WF_WENC_REXT_NONE, 1u, 0u, 0u),
    [WF_WENC_SHLX64] = BUSTER_WF_WENC_DISP(BUSTER_WF_WENC_TM_SCALE1, BUSTER_WF_WENC_REXT_NONE, 1u, 0u, 0u),
    [WF_WENC_SHRX32] = BUSTER_WF_WENC_DISP(BUSTER_WF_WENC_TM_SCALE1, BUSTER_WF_WENC_REXT_NONE, 1u, 0u, 0u),
    [WF_WENC_SHRX64] = BUSTER_WF_WENC_DISP(BUSTER_WF_WENC_TM_SCALE1, BUSTER_WF_WENC_REXT_NONE, 1u, 0u, 0u),
    [WF_WENC_SARX32] = BUSTER_WF_WENC_DISP(BUSTER_WF_WENC_TM_SCALE1, BUSTER_WF_WENC_REXT_NONE, 1u, 0u, 0u),
    [WF_WENC_SARX64] = BUSTER_WF_WENC_DISP(BUSTER_WF_WENC_TM_SCALE1, BUSTER_WF_WENC_REXT_NONE, 1u, 0u, 0u),
    [WF_WENC_ANDN32] = BUSTER_WF_WENC_DISP(BUSTER_WF_WENC_TM_SCALE1, BUSTER_WF_WENC_REXT_NONE, 1u, 0u, 0u),
    [WF_WENC_ANDN64] = BUSTER_WF_WENC_DISP(BUSTER_WF_WENC_TM_SCALE1, BUSTER_WF_WENC_REXT_NONE, 1u, 0u, 0u),
    [WF_WENC_BLSR32] = BUSTER_WF_WENC_DISP(BUSTER_WF_WENC_TM_SCALE1, BUSTER_WF_WENC_REXT_1, 1u, 0u, 0u),
    [WF_WENC_BLSR64] = BUSTER_WF_WENC_DISP(BUSTER_WF_WENC_TM_SCALE1, BUSTER_WF_WENC_REXT_1, 1u, 0u, 0u),
    [WF_WENC_BLSI32] = BUSTER_WF_WENC_DISP(BUSTER_WF_WENC_TM_SCALE1, BUSTER_WF_WENC_REXT_3, 1u, 0u, 0u),
    [WF_WENC_BLSI64] = BUSTER_WF_WENC_DISP(BUSTER_WF_WENC_TM_SCALE1, BUSTER_WF_WENC_REXT_3, 1u, 0u, 0u),
    [WF_WENC_PCLMULQDQ] = BUSTER_WF_WENC_DISP(BUSTER_WF_WENC_TM_SCALE1, BUSTER_WF_WENC_REXT_NONE, 0u, 0u, 0u),
    [WF_WENC_TZCNT32] = BUSTER_WF_WENC_DISP(BUSTER_WF_WENC_TM_SCALE1, BUSTER_WF_WENC_REXT_NONE, 0u, 0u, 0u),
    [WF_WENC_TZCNT64] = BUSTER_WF_WENC_DISP(BUSTER_WF_WENC_TM_SCALE1, BUSTER_WF_WENC_REXT_NONE, 0u, 0u, 0u),
    [WF_WENC_LZCNT32] = BUSTER_WF_WENC_DISP(BUSTER_WF_WENC_TM_SCALE1, BUSTER_WF_WENC_REXT_NONE, 0u, 0u, 0u),
    [WF_WENC_LZCNT64] = BUSTER_WF_WENC_DISP(BUSTER_WF_WENC_TM_SCALE1, BUSTER_WF_WENC_REXT_NONE, 0u, 0u, 0u),
    [WF_WENC_POPCNT32] = BUSTER_WF_WENC_DISP(BUSTER_WF_WENC_TM_SCALE1, BUSTER_WF_WENC_REXT_NONE, 0u, 0u, 0u),
    [WF_WENC_POPCNT64] = BUSTER_WF_WENC_DISP(BUSTER_WF_WENC_TM_SCALE1, BUSTER_WF_WENC_REXT_NONE, 0u, 0u, 0u),
    [WF_WENC_MOVUPS_LOAD] = BUSTER_WF_WENC_DISP(BUSTER_WF_WENC_TM_SCALE1, BUSTER_WF_WENC_REXT_NONE, 0u, 0u, 0u),
    [WF_WENC_MOVUPS_STORE] = BUSTER_WF_WENC_DISP(BUSTER_WF_WENC_TM_SCALE1, BUSTER_WF_WENC_REXT_NONE, 0u, 0u, 0u),
    [WF_WENC_XORPS] = BUSTER_WF_WENC_DISP(BUSTER_WF_WENC_TM_SCALE1, BUSTER_WF_WENC_REXT_NONE, 0u, 0u, 0u),
};

static const uint16_t wf_wenc_len_mask16[16] __attribute__((aligned(32))) = {
    0x0000u,
    0x0001u,
    0x0003u,
    0x0007u,
    0x000Fu,
    0x001Fu,
    0x003Fu,
    0x007Fu,
    0x00FFu,
    0x01FFu,
    0x03FFu,
    0x07FFu,
    0x0FFFu,
    0x1FFFu,
    0x3FFFu,
    0x7FFFu,
};

static const WfWideEncOpMeta wf_wenc_meta[WF_WENC_OP_COUNT] = {
    [WF_WENC_NOP] = {
        .mnemonic = "",
        .base_isa = 0u,
        .flags = 0u,
        .reg_kind = WF_WENC_RK_NONE,
        .rm_reg_kind = WF_WENC_RK_NONE,
        .vvvv_kind = WF_WENC_RK_NONE,
        .bcast_elem = 0u,
    },
    [WF_WENC_RET] = {
        .mnemonic = "ret",
        .base_isa = 0u,
        .flags = 0u,
        .reg_kind = WF_WENC_RK_NONE,
        .rm_reg_kind = WF_WENC_RK_NONE,
        .vvvv_kind = WF_WENC_RK_NONE,
        .bcast_elem = 0u,
    },
    [WF_WENC_VMOVDQU8_LOAD] = {
        .mnemonic = "vmovdqu8",
        .base_isa = BUSTER_WF_ISA_AVX512BW,
        .flags = BUSTER_WF_WMF_MASK_OK | BUSTER_WF_WMF_ZERO_OK | BUSTER_WF_WMF_USES_VL,
        .reg_kind = WF_WENC_RK_VEC32,
        .rm_reg_kind = WF_WENC_RK_VEC32,
        .vvvv_kind = WF_WENC_RK_NONE,
        .bcast_elem = 0u,
    },
    [WF_WENC_VMOVDQU8_STORE] = {
        .mnemonic = "vmovdqu8",
        .base_isa = BUSTER_WF_ISA_AVX512BW,
        .flags = BUSTER_WF_WMF_STORE_MEM | BUSTER_WF_WMF_MEM_ONLY | BUSTER_WF_WMF_MASK_OK | BUSTER_WF_WMF_USES_VL |
                 BUSTER_WF_WMF_MR_DIR,
        .reg_kind = WF_WENC_RK_VEC32,
        .rm_reg_kind = WF_WENC_RK_NONE,
        .vvvv_kind = WF_WENC_RK_NONE,
        .bcast_elem = 0u,
    },
    [WF_WENC_VMOVDQU16_LOAD] = {
        .mnemonic = "vmovdqu16",
        .base_isa = BUSTER_WF_ISA_AVX512BW,
        .flags = BUSTER_WF_WMF_MASK_OK | BUSTER_WF_WMF_ZERO_OK | BUSTER_WF_WMF_USES_VL,
        .reg_kind = WF_WENC_RK_VEC32,
        .rm_reg_kind = WF_WENC_RK_VEC32,
        .vvvv_kind = WF_WENC_RK_NONE,
        .bcast_elem = 0u,
    },
    [WF_WENC_VMOVDQU16_STORE] = {
        .mnemonic = "vmovdqu16",
        .base_isa = BUSTER_WF_ISA_AVX512BW,
        .flags = BUSTER_WF_WMF_STORE_MEM | BUSTER_WF_WMF_MEM_ONLY | BUSTER_WF_WMF_MASK_OK | BUSTER_WF_WMF_USES_VL |
                 BUSTER_WF_WMF_MR_DIR,
        .reg_kind = WF_WENC_RK_VEC32,
        .rm_reg_kind = WF_WENC_RK_NONE,
        .vvvv_kind = WF_WENC_RK_NONE,
        .bcast_elem = 0u,
    },
    [WF_WENC_VMOVDQU32_LOAD] = {
        .mnemonic = "vmovdqu32",
        .base_isa = BUSTER_WF_ISA_AVX512F,
        .flags = BUSTER_WF_WMF_MASK_OK | BUSTER_WF_WMF_ZERO_OK | BUSTER_WF_WMF_USES_VL,
        .reg_kind = WF_WENC_RK_VEC32,
        .rm_reg_kind = WF_WENC_RK_VEC32,
        .vvvv_kind = WF_WENC_RK_NONE,
        .bcast_elem = 0u,
    },
    [WF_WENC_VMOVDQU32_STORE] = {
        .mnemonic = "vmovdqu32",
        .base_isa = BUSTER_WF_ISA_AVX512F,
        .flags = BUSTER_WF_WMF_STORE_MEM | BUSTER_WF_WMF_MEM_ONLY | BUSTER_WF_WMF_MASK_OK | BUSTER_WF_WMF_USES_VL |
                 BUSTER_WF_WMF_MR_DIR,
        .reg_kind = WF_WENC_RK_VEC32,
        .rm_reg_kind = WF_WENC_RK_NONE,
        .vvvv_kind = WF_WENC_RK_NONE,
        .bcast_elem = 0u,
    },
    [WF_WENC_VMOVDQU64_LOAD] = {
        .mnemonic = "vmovdqu64",
        .base_isa = BUSTER_WF_ISA_AVX512F,
        .flags = BUSTER_WF_WMF_MASK_OK | BUSTER_WF_WMF_ZERO_OK | BUSTER_WF_WMF_USES_VL,
        .reg_kind = WF_WENC_RK_VEC32,
        .rm_reg_kind = WF_WENC_RK_VEC32,
        .vvvv_kind = WF_WENC_RK_NONE,
        .bcast_elem = 0u,
    },
    [WF_WENC_VMOVDQU64_STORE] = {
        .mnemonic = "vmovdqu64",
        .base_isa = BUSTER_WF_ISA_AVX512F,
        .flags = BUSTER_WF_WMF_STORE_MEM | BUSTER_WF_WMF_MEM_ONLY | BUSTER_WF_WMF_MASK_OK | BUSTER_WF_WMF_USES_VL |
                 BUSTER_WF_WMF_MR_DIR,
        .reg_kind = WF_WENC_RK_VEC32,
        .rm_reg_kind = WF_WENC_RK_NONE,
        .vvvv_kind = WF_WENC_RK_NONE,
        .bcast_elem = 0u,
    },
    [WF_WENC_VPXORD] = {
        .mnemonic = "vpxord",
        .base_isa = BUSTER_WF_ISA_AVX512F,
        .flags = BUSTER_WF_WMF_MASK_OK | BUSTER_WF_WMF_ZERO_OK | BUSTER_WF_WMF_BCAST_OK | BUSTER_WF_WMF_USES_VL |
                 BUSTER_WF_WMF_USES_VVVV,
        .reg_kind = WF_WENC_RK_VEC32,
        .rm_reg_kind = WF_WENC_RK_VEC32,
        .vvvv_kind = WF_WENC_RK_VEC32,
        .bcast_elem = 4u,
    },
    [WF_WENC_VPXORQ] = {
        .mnemonic = "vpxorq",
        .base_isa = BUSTER_WF_ISA_AVX512F,
        .flags = BUSTER_WF_WMF_MASK_OK | BUSTER_WF_WMF_ZERO_OK | BUSTER_WF_WMF_BCAST_OK | BUSTER_WF_WMF_USES_VL |
                 BUSTER_WF_WMF_USES_VVVV,
        .reg_kind = WF_WENC_RK_VEC32,
        .rm_reg_kind = WF_WENC_RK_VEC32,
        .vvvv_kind = WF_WENC_RK_VEC32,
        .bcast_elem = 8u,
    },
    [WF_WENC_VFMADD231PS] = {
        .mnemonic = "vfmadd231ps",
        .base_isa = BUSTER_WF_ISA_AVX512F,
        .flags = BUSTER_WF_WMF_MASK_OK | BUSTER_WF_WMF_ZERO_OK | BUSTER_WF_WMF_BCAST_OK | BUSTER_WF_WMF_USES_VL |
                 BUSTER_WF_WMF_EVEX_DUAL_VEX | BUSTER_WF_WMF_USES_VVVV,
        .reg_kind = WF_WENC_RK_VEC32,
        .rm_reg_kind = WF_WENC_RK_VEC32,
        .vvvv_kind = WF_WENC_RK_VEC32,
        .bcast_elem = 4u,
    },
    [WF_WENC_VFMADD231PD] = {
        .mnemonic = "vfmadd231pd",
        .base_isa = BUSTER_WF_ISA_AVX512F,
        .flags = BUSTER_WF_WMF_MASK_OK | BUSTER_WF_WMF_ZERO_OK | BUSTER_WF_WMF_BCAST_OK | BUSTER_WF_WMF_USES_VL |
                 BUSTER_WF_WMF_EVEX_DUAL_VEX | BUSTER_WF_WMF_USES_VVVV,
        .reg_kind = WF_WENC_RK_VEC32,
        .rm_reg_kind = WF_WENC_RK_VEC32,
        .vvvv_kind = WF_WENC_RK_VEC32,
        .bcast_elem = 8u,
    },
    [WF_WENC_VPCOMPRESSB] = {
        .mnemonic = "vpcompressb",
        .base_isa = BUSTER_WF_ISA_AVX512F | BUSTER_WF_ISA_AVX512VBMI2,
        .flags = BUSTER_WF_WMF_STORE_MEM | BUSTER_WF_WMF_MASK_OK | BUSTER_WF_WMF_ZERO_OK | BUSTER_WF_WMF_USES_VL |
                 BUSTER_WF_WMF_MR_DIR,
        .reg_kind = WF_WENC_RK_VEC32,
        .rm_reg_kind = WF_WENC_RK_VEC32,
        .vvvv_kind = WF_WENC_RK_NONE,
        .bcast_elem = 0u,
    },
    [WF_WENC_VPCOMPRESSD] = {
        .mnemonic = "vpcompressd",
        .base_isa = BUSTER_WF_ISA_AVX512F,
        .flags = BUSTER_WF_WMF_STORE_MEM | BUSTER_WF_WMF_MASK_OK | BUSTER_WF_WMF_ZERO_OK | BUSTER_WF_WMF_USES_VL |
                 BUSTER_WF_WMF_MR_DIR,
        .reg_kind = WF_WENC_RK_VEC32,
        .rm_reg_kind = WF_WENC_RK_VEC32,
        .vvvv_kind = WF_WENC_RK_NONE,
        .bcast_elem = 0u,
    },
    [WF_WENC_VPCOMPRESSQ] = {
        .mnemonic = "vpcompressq",
        .base_isa = BUSTER_WF_ISA_AVX512F,
        .flags = BUSTER_WF_WMF_STORE_MEM | BUSTER_WF_WMF_MASK_OK | BUSTER_WF_WMF_ZERO_OK | BUSTER_WF_WMF_USES_VL |
                 BUSTER_WF_WMF_MR_DIR,
        .reg_kind = WF_WENC_RK_VEC32,
        .rm_reg_kind = WF_WENC_RK_VEC32,
        .vvvv_kind = WF_WENC_RK_NONE,
        .bcast_elem = 0u,
    },
    [WF_WENC_VPCMPEQB] = {
        .mnemonic = "vpcmpeqb",
        .base_isa = BUSTER_WF_ISA_AVX512BW,
        .flags = BUSTER_WF_WMF_MASK_OK | BUSTER_WF_WMF_MASK_DST | BUSTER_WF_WMF_USES_VL | BUSTER_WF_WMF_USES_VVVV,
        .reg_kind = WF_WENC_RK_KMASK,
        .rm_reg_kind = WF_WENC_RK_VEC32,
        .vvvv_kind = WF_WENC_RK_VEC32,
        .bcast_elem = 0u,
    },
    [WF_WENC_VPCMPEQD] = {
        .mnemonic = "vpcmpeqd",
        .base_isa = BUSTER_WF_ISA_AVX512F,
        .flags = BUSTER_WF_WMF_MASK_OK | BUSTER_WF_WMF_MASK_DST | BUSTER_WF_WMF_BCAST_OK | BUSTER_WF_WMF_USES_VL |
                 BUSTER_WF_WMF_USES_VVVV,
        .reg_kind = WF_WENC_RK_KMASK,
        .rm_reg_kind = WF_WENC_RK_VEC32,
        .vvvv_kind = WF_WENC_RK_VEC32,
        .bcast_elem = 4u,
    },
    [WF_WENC_VPCMPEQQ] = {
        .mnemonic = "vpcmpeqq",
        .base_isa = BUSTER_WF_ISA_AVX512F,
        .flags = BUSTER_WF_WMF_MASK_OK | BUSTER_WF_WMF_MASK_DST | BUSTER_WF_WMF_BCAST_OK | BUSTER_WF_WMF_USES_VL |
                 BUSTER_WF_WMF_USES_VVVV,
        .reg_kind = WF_WENC_RK_KMASK,
        .rm_reg_kind = WF_WENC_RK_VEC32,
        .vvvv_kind = WF_WENC_RK_VEC32,
        .bcast_elem = 8u,
    },
    [WF_WENC_VPSHUFB] = {
        .mnemonic = "vpshufb",
        .base_isa = BUSTER_WF_ISA_AVX512BW,
        .flags = BUSTER_WF_WMF_MASK_OK | BUSTER_WF_WMF_ZERO_OK | BUSTER_WF_WMF_USES_VL | BUSTER_WF_WMF_EVEX_DUAL_VEX |
                 BUSTER_WF_WMF_USES_VVVV,
        .reg_kind = WF_WENC_RK_VEC32,
        .rm_reg_kind = WF_WENC_RK_VEC32,
        .vvvv_kind = WF_WENC_RK_VEC32,
        .bcast_elem = 0u,
    },
    [WF_WENC_VPERMB] = {
        .mnemonic = "vpermb",
        .base_isa = BUSTER_WF_ISA_AVX512F | BUSTER_WF_ISA_AVX512VBMI,
        .flags = BUSTER_WF_WMF_MASK_OK | BUSTER_WF_WMF_ZERO_OK | BUSTER_WF_WMF_USES_VL | BUSTER_WF_WMF_USES_VVVV,
        .reg_kind = WF_WENC_RK_VEC32,
        .rm_reg_kind = WF_WENC_RK_VEC32,
        .vvvv_kind = WF_WENC_RK_VEC32,
        .bcast_elem = 0u,
    },
    [WF_WENC_VPCLMULQDQ] = {
        .mnemonic = "vpclmulqdq",
        .base_isa = BUSTER_WF_ISA_AVX512F | BUSTER_WF_ISA_VPCLMULQDQ,
        .flags = BUSTER_WF_WMF_USES_VL | BUSTER_WF_WMF_EVEX_DUAL_VEX | BUSTER_WF_WMF_USES_VVVV | BUSTER_WF_WMF_HAS_IMM8,
        .reg_kind = WF_WENC_RK_VEC32,
        .rm_reg_kind = WF_WENC_RK_VEC32,
        .vvvv_kind = WF_WENC_RK_VEC32,
        .bcast_elem = 0u,
    },
    [WF_WENC_VPMOVMSKB] = {
        .mnemonic = "vpmovmskb",
        .base_isa = BUSTER_WF_ISA_AVX,
        .flags = BUSTER_WF_WMF_REG_ONLY | BUSTER_WF_WMF_VEX_VL12,
        .reg_kind = WF_WENC_RK_GPR32,
        .rm_reg_kind = WF_WENC_RK_VEC16,
        .vvvv_kind = WF_WENC_RK_NONE,
        .bcast_elem = 0u,
    },
    [WF_WENC_KMOVB_LOAD] = {
        .mnemonic = "kmovb",
        .base_isa = BUSTER_WF_ISA_AVX512DQ,
        .flags = 0u,
        .reg_kind = WF_WENC_RK_KMASK,
        .rm_reg_kind = WF_WENC_RK_KMASK,
        .vvvv_kind = WF_WENC_RK_NONE,
        .bcast_elem = 0u,
    },
    [WF_WENC_KMOVB_STORE] = {
        .mnemonic = "kmovb",
        .base_isa = BUSTER_WF_ISA_AVX512DQ,
        .flags = BUSTER_WF_WMF_MEM_ONLY | BUSTER_WF_WMF_MR_DIR,
        .reg_kind = WF_WENC_RK_KMASK,
        .rm_reg_kind = WF_WENC_RK_NONE,
        .vvvv_kind = WF_WENC_RK_NONE,
        .bcast_elem = 0u,
    },
    [WF_WENC_KMOVB_FROM_GPR] = {
        .mnemonic = "kmovb",
        .base_isa = BUSTER_WF_ISA_AVX512DQ,
        .flags = BUSTER_WF_WMF_REG_ONLY,
        .reg_kind = WF_WENC_RK_KMASK,
        .rm_reg_kind = WF_WENC_RK_GPR32,
        .vvvv_kind = WF_WENC_RK_NONE,
        .bcast_elem = 0u,
    },
    [WF_WENC_KMOVB_TO_GPR] = {
        .mnemonic = "kmovb",
        .base_isa = BUSTER_WF_ISA_AVX512DQ,
        .flags = BUSTER_WF_WMF_REG_ONLY,
        .reg_kind = WF_WENC_RK_GPR32,
        .rm_reg_kind = WF_WENC_RK_KMASK,
        .vvvv_kind = WF_WENC_RK_NONE,
        .bcast_elem = 0u,
    },
    [WF_WENC_KMOVW_LOAD] = {
        .mnemonic = "kmovw",
        .base_isa = BUSTER_WF_ISA_AVX512F,
        .flags = 0u,
        .reg_kind = WF_WENC_RK_KMASK,
        .rm_reg_kind = WF_WENC_RK_KMASK,
        .vvvv_kind = WF_WENC_RK_NONE,
        .bcast_elem = 0u,
    },
    [WF_WENC_KMOVW_STORE] = {
        .mnemonic = "kmovw",
        .base_isa = BUSTER_WF_ISA_AVX512F,
        .flags = BUSTER_WF_WMF_MEM_ONLY | BUSTER_WF_WMF_MR_DIR,
        .reg_kind = WF_WENC_RK_KMASK,
        .rm_reg_kind = WF_WENC_RK_NONE,
        .vvvv_kind = WF_WENC_RK_NONE,
        .bcast_elem = 0u,
    },
    [WF_WENC_KMOVW_FROM_GPR] = {
        .mnemonic = "kmovw",
        .base_isa = BUSTER_WF_ISA_AVX512F,
        .flags = BUSTER_WF_WMF_REG_ONLY,
        .reg_kind = WF_WENC_RK_KMASK,
        .rm_reg_kind = WF_WENC_RK_GPR32,
        .vvvv_kind = WF_WENC_RK_NONE,
        .bcast_elem = 0u,
    },
    [WF_WENC_KMOVW_TO_GPR] = {
        .mnemonic = "kmovw",
        .base_isa = BUSTER_WF_ISA_AVX512F,
        .flags = BUSTER_WF_WMF_REG_ONLY,
        .reg_kind = WF_WENC_RK_GPR32,
        .rm_reg_kind = WF_WENC_RK_KMASK,
        .vvvv_kind = WF_WENC_RK_NONE,
        .bcast_elem = 0u,
    },
    [WF_WENC_KMOVD_LOAD] = {
        .mnemonic = "kmovd",
        .base_isa = BUSTER_WF_ISA_AVX512BW,
        .flags = 0u,
        .reg_kind = WF_WENC_RK_KMASK,
        .rm_reg_kind = WF_WENC_RK_KMASK,
        .vvvv_kind = WF_WENC_RK_NONE,
        .bcast_elem = 0u,
    },
    [WF_WENC_KMOVD_STORE] = {
        .mnemonic = "kmovd",
        .base_isa = BUSTER_WF_ISA_AVX512BW,
        .flags = BUSTER_WF_WMF_MEM_ONLY | BUSTER_WF_WMF_MR_DIR,
        .reg_kind = WF_WENC_RK_KMASK,
        .rm_reg_kind = WF_WENC_RK_NONE,
        .vvvv_kind = WF_WENC_RK_NONE,
        .bcast_elem = 0u,
    },
    [WF_WENC_KMOVD_FROM_GPR] = {
        .mnemonic = "kmovd",
        .base_isa = BUSTER_WF_ISA_AVX512BW,
        .flags = BUSTER_WF_WMF_REG_ONLY,
        .reg_kind = WF_WENC_RK_KMASK,
        .rm_reg_kind = WF_WENC_RK_GPR32,
        .vvvv_kind = WF_WENC_RK_NONE,
        .bcast_elem = 0u,
    },
    [WF_WENC_KMOVD_TO_GPR] = {
        .mnemonic = "kmovd",
        .base_isa = BUSTER_WF_ISA_AVX512BW,
        .flags = BUSTER_WF_WMF_REG_ONLY,
        .reg_kind = WF_WENC_RK_GPR32,
        .rm_reg_kind = WF_WENC_RK_KMASK,
        .vvvv_kind = WF_WENC_RK_NONE,
        .bcast_elem = 0u,
    },
    [WF_WENC_KMOVQ_LOAD] = {
        .mnemonic = "kmovq",
        .base_isa = BUSTER_WF_ISA_AVX512BW,
        .flags = 0u,
        .reg_kind = WF_WENC_RK_KMASK,
        .rm_reg_kind = WF_WENC_RK_KMASK,
        .vvvv_kind = WF_WENC_RK_NONE,
        .bcast_elem = 0u,
    },
    [WF_WENC_KMOVQ_STORE] = {
        .mnemonic = "kmovq",
        .base_isa = BUSTER_WF_ISA_AVX512BW,
        .flags = BUSTER_WF_WMF_MEM_ONLY | BUSTER_WF_WMF_MR_DIR,
        .reg_kind = WF_WENC_RK_KMASK,
        .rm_reg_kind = WF_WENC_RK_NONE,
        .vvvv_kind = WF_WENC_RK_NONE,
        .bcast_elem = 0u,
    },
    [WF_WENC_KMOVQ_FROM_GPR] = {
        .mnemonic = "kmovq",
        .base_isa = BUSTER_WF_ISA_AVX512BW,
        .flags = BUSTER_WF_WMF_REG_ONLY,
        .reg_kind = WF_WENC_RK_KMASK,
        .rm_reg_kind = WF_WENC_RK_GPR64,
        .vvvv_kind = WF_WENC_RK_NONE,
        .bcast_elem = 0u,
    },
    [WF_WENC_KMOVQ_TO_GPR] = {
        .mnemonic = "kmovq",
        .base_isa = BUSTER_WF_ISA_AVX512BW,
        .flags = BUSTER_WF_WMF_REG_ONLY,
        .reg_kind = WF_WENC_RK_GPR64,
        .rm_reg_kind = WF_WENC_RK_KMASK,
        .vvvv_kind = WF_WENC_RK_NONE,
        .bcast_elem = 0u,
    },
    [WF_WENC_SHLX32] = {
        .mnemonic = "shlxl",
        .base_isa = BUSTER_WF_ISA_BMI2,
        .flags = BUSTER_WF_WMF_USES_VVVV | BUSTER_WF_WMF_RMV_ORDER,
        .reg_kind = WF_WENC_RK_GPR32,
        .rm_reg_kind = WF_WENC_RK_GPR32,
        .vvvv_kind = WF_WENC_RK_GPR32,
        .bcast_elem = 0u,
    },
    [WF_WENC_SHLX64] = {
        .mnemonic = "shlxq",
        .base_isa = BUSTER_WF_ISA_BMI2,
        .flags = BUSTER_WF_WMF_USES_VVVV | BUSTER_WF_WMF_RMV_ORDER,
        .reg_kind = WF_WENC_RK_GPR64,
        .rm_reg_kind = WF_WENC_RK_GPR64,
        .vvvv_kind = WF_WENC_RK_GPR64,
        .bcast_elem = 0u,
    },
    [WF_WENC_SHRX32] = {
        .mnemonic = "shrxl",
        .base_isa = BUSTER_WF_ISA_BMI2,
        .flags = BUSTER_WF_WMF_USES_VVVV | BUSTER_WF_WMF_RMV_ORDER,
        .reg_kind = WF_WENC_RK_GPR32,
        .rm_reg_kind = WF_WENC_RK_GPR32,
        .vvvv_kind = WF_WENC_RK_GPR32,
        .bcast_elem = 0u,
    },
    [WF_WENC_SHRX64] = {
        .mnemonic = "shrxq",
        .base_isa = BUSTER_WF_ISA_BMI2,
        .flags = BUSTER_WF_WMF_USES_VVVV | BUSTER_WF_WMF_RMV_ORDER,
        .reg_kind = WF_WENC_RK_GPR64,
        .rm_reg_kind = WF_WENC_RK_GPR64,
        .vvvv_kind = WF_WENC_RK_GPR64,
        .bcast_elem = 0u,
    },
    [WF_WENC_SARX32] = {
        .mnemonic = "sarxl",
        .base_isa = BUSTER_WF_ISA_BMI2,
        .flags = BUSTER_WF_WMF_USES_VVVV | BUSTER_WF_WMF_RMV_ORDER,
        .reg_kind = WF_WENC_RK_GPR32,
        .rm_reg_kind = WF_WENC_RK_GPR32,
        .vvvv_kind = WF_WENC_RK_GPR32,
        .bcast_elem = 0u,
    },
    [WF_WENC_SARX64] = {
        .mnemonic = "sarxq",
        .base_isa = BUSTER_WF_ISA_BMI2,
        .flags = BUSTER_WF_WMF_USES_VVVV | BUSTER_WF_WMF_RMV_ORDER,
        .reg_kind = WF_WENC_RK_GPR64,
        .rm_reg_kind = WF_WENC_RK_GPR64,
        .vvvv_kind = WF_WENC_RK_GPR64,
        .bcast_elem = 0u,
    },
    [WF_WENC_ANDN32] = {
        .mnemonic = "andnl",
        .base_isa = BUSTER_WF_ISA_BMI,
        .flags = BUSTER_WF_WMF_USES_VVVV,
        .reg_kind = WF_WENC_RK_GPR32,
        .rm_reg_kind = WF_WENC_RK_GPR32,
        .vvvv_kind = WF_WENC_RK_GPR32,
        .bcast_elem = 0u,
    },
    [WF_WENC_ANDN64] = {
        .mnemonic = "andnq",
        .base_isa = BUSTER_WF_ISA_BMI,
        .flags = BUSTER_WF_WMF_USES_VVVV,
        .reg_kind = WF_WENC_RK_GPR64,
        .rm_reg_kind = WF_WENC_RK_GPR64,
        .vvvv_kind = WF_WENC_RK_GPR64,
        .bcast_elem = 0u,
    },
    [WF_WENC_BLSR32] = {
        .mnemonic = "blsrl",
        .base_isa = BUSTER_WF_ISA_BMI,
        .flags = BUSTER_WF_WMF_VM_EXT,
        .reg_kind = WF_WENC_RK_GPR32,
        .rm_reg_kind = WF_WENC_RK_GPR32,
        .vvvv_kind = WF_WENC_RK_NONE,
        .bcast_elem = 0u,
    },
    [WF_WENC_BLSR64] = {
        .mnemonic = "blsrq",
        .base_isa = BUSTER_WF_ISA_BMI,
        .flags = BUSTER_WF_WMF_VM_EXT,
        .reg_kind = WF_WENC_RK_GPR64,
        .rm_reg_kind = WF_WENC_RK_GPR64,
        .vvvv_kind = WF_WENC_RK_NONE,
        .bcast_elem = 0u,
    },
    [WF_WENC_BLSI32] = {
        .mnemonic = "blsil",
        .base_isa = BUSTER_WF_ISA_BMI,
        .flags = BUSTER_WF_WMF_VM_EXT,
        .reg_kind = WF_WENC_RK_GPR32,
        .rm_reg_kind = WF_WENC_RK_GPR32,
        .vvvv_kind = WF_WENC_RK_NONE,
        .bcast_elem = 0u,
    },
    [WF_WENC_BLSI64] = {
        .mnemonic = "blsiq",
        .base_isa = BUSTER_WF_ISA_BMI,
        .flags = BUSTER_WF_WMF_VM_EXT,
        .reg_kind = WF_WENC_RK_GPR64,
        .rm_reg_kind = WF_WENC_RK_GPR64,
        .vvvv_kind = WF_WENC_RK_NONE,
        .bcast_elem = 0u,
    },
    [WF_WENC_PCLMULQDQ] = {
        .mnemonic = "pclmulqdq",
        .base_isa = BUSTER_WF_ISA_SSE2 | BUSTER_WF_ISA_PCLMUL,
        .flags = BUSTER_WF_WMF_HAS_IMM8,
        .reg_kind = WF_WENC_RK_VEC16,
        .rm_reg_kind = WF_WENC_RK_VEC16,
        .vvvv_kind = WF_WENC_RK_NONE,
        .bcast_elem = 0u,
    },
    [WF_WENC_TZCNT32] = {
        .mnemonic = "tzcntl",
        .base_isa = BUSTER_WF_ISA_BMI,
        .flags = 0u,
        .reg_kind = WF_WENC_RK_GPR32,
        .rm_reg_kind = WF_WENC_RK_GPR32,
        .vvvv_kind = WF_WENC_RK_NONE,
        .bcast_elem = 0u,
    },
    [WF_WENC_TZCNT64] = {
        .mnemonic = "tzcntq",
        .base_isa = BUSTER_WF_ISA_BMI,
        .flags = 0u,
        .reg_kind = WF_WENC_RK_GPR64,
        .rm_reg_kind = WF_WENC_RK_GPR64,
        .vvvv_kind = WF_WENC_RK_NONE,
        .bcast_elem = 0u,
    },
    [WF_WENC_LZCNT32] = {
        .mnemonic = "lzcntl",
        .base_isa = BUSTER_WF_ISA_LZCNT,
        .flags = 0u,
        .reg_kind = WF_WENC_RK_GPR32,
        .rm_reg_kind = WF_WENC_RK_GPR32,
        .vvvv_kind = WF_WENC_RK_NONE,
        .bcast_elem = 0u,
    },
    [WF_WENC_LZCNT64] = {
        .mnemonic = "lzcntq",
        .base_isa = BUSTER_WF_ISA_LZCNT,
        .flags = 0u,
        .reg_kind = WF_WENC_RK_GPR64,
        .rm_reg_kind = WF_WENC_RK_GPR64,
        .vvvv_kind = WF_WENC_RK_NONE,
        .bcast_elem = 0u,
    },
    [WF_WENC_POPCNT32] = {
        .mnemonic = "popcntl",
        .base_isa = BUSTER_WF_ISA_POPCNT,
        .flags = 0u,
        .reg_kind = WF_WENC_RK_GPR32,
        .rm_reg_kind = WF_WENC_RK_GPR32,
        .vvvv_kind = WF_WENC_RK_NONE,
        .bcast_elem = 0u,
    },
    [WF_WENC_POPCNT64] = {
        .mnemonic = "popcntq",
        .base_isa = BUSTER_WF_ISA_POPCNT,
        .flags = 0u,
        .reg_kind = WF_WENC_RK_GPR64,
        .rm_reg_kind = WF_WENC_RK_GPR64,
        .vvvv_kind = WF_WENC_RK_NONE,
        .bcast_elem = 0u,
    },
    [WF_WENC_MOVUPS_LOAD] = {
        .mnemonic = "movups",
        .base_isa = BUSTER_WF_ISA_SSE2,
        .flags = 0u,
        .reg_kind = WF_WENC_RK_VEC16,
        .rm_reg_kind = WF_WENC_RK_VEC16,
        .vvvv_kind = WF_WENC_RK_NONE,
        .bcast_elem = 0u,
    },
    [WF_WENC_MOVUPS_STORE] = {
        .mnemonic = "movups",
        .base_isa = BUSTER_WF_ISA_SSE2,
        .flags = BUSTER_WF_WMF_MEM_ONLY | BUSTER_WF_WMF_MR_DIR,
        .reg_kind = WF_WENC_RK_VEC16,
        .rm_reg_kind = WF_WENC_RK_NONE,
        .vvvv_kind = WF_WENC_RK_NONE,
        .bcast_elem = 0u,
    },
    [WF_WENC_XORPS] = {
        .mnemonic = "xorps",
        .base_isa = BUSTER_WF_ISA_SSE2,
        .flags = 0u,
        .reg_kind = WF_WENC_RK_VEC16,
        .rm_reg_kind = WF_WENC_RK_VEC16,
        .vvvv_kind = WF_WENC_RK_NONE,
        .bcast_elem = 0u,
    },
};

// ---------------------------------------------------------------------------
// 2. ISA Feature Gating & Instruction Legality Validation
// ---------------------------------------------------------------------------

static bool wf_wenc_reg_ok(uint8_t reg_kind, uint8_t reg)
{
    bool ok = false;
    if (reg_kind == WF_WENC_RK_NONE)
    {
        ok = (reg == 0u);
    }
    else if (reg_kind == WF_WENC_RK_VEC32)
    {
        ok = (reg < 32u);
    }
    else if (reg_kind == WF_WENC_RK_VEC16 || reg_kind == WF_WENC_RK_GPR32 || reg_kind == WF_WENC_RK_GPR64)
    {
        ok = (reg < 16u);
    }
    else if (reg_kind == WF_WENC_RK_KMASK)
    {
        ok = (reg < 8u);
    }
    return ok;
}

static uint64_t wf_wide_enc_required_isa(const WfWideEncInsn* insn)
{
    uint64_t req = 0u;
    if (insn != NULL && insn->op < WF_WENC_OP_COUNT)
    {
        const WfWideEncOpMeta* const meta = &wf_wenc_meta[insn->op];
        const uint8_t vl = (uint8_t)(insn->vl_mask & BUSTER_WF_WENC_VL_MASK);
        req = meta->base_isa;
        if ((meta->flags & BUSTER_WF_WMF_USES_VL) != 0u && vl < WF_WENC_VL_512)
        {
            req |= BUSTER_WF_ISA_AVX512VL;
        }
        if ((meta->flags & BUSTER_WF_WMF_VEX_VL12) != 0u && vl == WF_WENC_VL_256)
        {
            req |= BUSTER_WF_ISA_AVX2;
        }
    }
    return req;
}

static WfWideEncStatus wf_wide_enc_validate_insn(const WfWideEncInsn* insn, uint64_t isa_mask, const char** out_msg)
{
    WfWideEncStatus st = WF_WENC_OK;
    const char* msg = NULL;
    if (insn->op >= WF_WENC_OP_COUNT)
    {
        st = WF_WENC_ERR_BAD_OP;
        msg = "unknown wide-encoder opcode";
    }
    else if (insn->op == WF_WENC_NOP || insn->op == WF_WENC_RET)
    {
        if (insn->vl_mask != 0u || insn->mode_scale != 0u || insn->dst_or_reg != 0u || insn->vvvv != 0u ||
            insn->base_or_rm != 0u || insn->index != 0u || insn->imm8 != 0u || insn->disp != 0 || insn->sym_idx != 0u)
        {
            st = WF_WENC_ERR_BAD_ADDR_MODE;
            msg = "NOP/RET must have zeroed operand and flag fields";
        }
    }
    else
    {
        const WfWideEncOpMeta* const meta = &wf_wenc_meta[insn->op];
        const uint16_t flags = meta->flags;
        const uint8_t vl = (uint8_t)(insn->vl_mask & BUSTER_WF_WENC_VL_MASK);
        const uint8_t kmask = (uint8_t)((insn->vl_mask & BUSTER_WF_WENC_KMASK_MASK) >> BUSTER_WF_WENC_KMASK_SHIFT);
        const bool zeroing = (insn->vl_mask & BUSTER_WF_WENC_F_ZEROING) != 0u;
        const bool bcast = (insn->vl_mask & BUSTER_WF_WENC_F_BROADCAST) != 0u;
        const bool force_d32 = (insn->vl_mask & BUSTER_WF_WENC_F_FORCE_DISP32) != 0u;
        const uint8_t mode = (uint8_t)(insn->mode_scale & BUSTER_WF_WENC_ADDR_MASK);
        const bool has_reloc = (insn->mode_scale & BUSTER_WF_WENC_F_RELOC) != 0u;
        const uint64_t req_isa = wf_wide_enc_required_isa(insn);

        if ((flags & BUSTER_WF_WMF_USES_VL) != 0u)
        {
            if (vl > WF_WENC_VL_512)
            {
                st = WF_WENC_ERR_BAD_VL;
                msg = "EVEX vector length must be 128, 256, or 512";
            }
        }
        else if ((flags & BUSTER_WF_WMF_VEX_VL12) != 0u)
        {
            if (vl > WF_WENC_VL_256)
            {
                st = WF_WENC_ERR_BAD_VL;
                msg = "VEX vector length must be 128 or 256";
            }
        }
        else if (vl != WF_WENC_VL_128)
        {
            st = WF_WENC_ERR_BAD_VL;
            msg = "non-VL opcode requires vl == 0";
        }

        if (st == WF_WENC_OK && mode > WF_WENC_ADDR_RIP)
        {
            st = WF_WENC_ERR_BAD_ADDR_MODE;
            msg = "invalid addressing mode";
        }
        if (st == WF_WENC_OK && (flags & BUSTER_WF_WMF_REG_ONLY) != 0u && mode != WF_WENC_ADDR_REG)
        {
            st = WF_WENC_ERR_BAD_ADDR_MODE;
            msg = "register-only opcode does not accept memory operands";
        }
        if (st == WF_WENC_OK && (flags & BUSTER_WF_WMF_MEM_ONLY) != 0u && mode == WF_WENC_ADDR_REG)
        {
            st = WF_WENC_ERR_BAD_ADDR_MODE;
            msg = "memory-only store opcode requires a memory operand";
        }
        if (st == WF_WENC_OK && has_reloc && mode != WF_WENC_ADDR_RIP)
        {
            st = WF_WENC_ERR_BAD_RELOC;
            msg = "relocation flag requires RIP-relative addressing mode";
        }
        if (st == WF_WENC_OK && force_d32 && mode != WF_WENC_ADDR_BASE && mode != WF_WENC_ADDR_BASE_INDEX)
        {
            st = WF_WENC_ERR_BAD_ADDR_MODE;
            msg = "force_disp32 is only valid with BASE or BASE_INDEX addressing";
        }
        if (st == WF_WENC_OK && (isa_mask & req_isa) != req_isa)
        {
            st = WF_WENC_ERR_ISA_GATED;
            msg = "instruction requires target ISA feature not enabled in isa_mask";
        }
        if (st == WF_WENC_OK && (kmask != 0u || zeroing))
        {
            if ((flags & BUSTER_WF_WMF_MASK_OK) == 0u)
            {
                st = WF_WENC_ERR_MASK_UNSUPPORTED;
                msg = "opcode does not support EVEX opmasking";
            }
            else if (zeroing)
            {
                if (kmask == 0u)
                {
                    st = WF_WENC_ERR_ZERO_MASK_K0;
                    msg = "EVEX zero-masking {z} requires k1..k7 (k0 is illegal)";
                }
                else if ((flags & BUSTER_WF_WMF_MASK_DST) != 0u)
                {
                    st = WF_WENC_ERR_ZERO_MASK_DEST;
                    msg = "EVEX compare into mask register does not support zero-masking {z}";
                }
                else if ((flags & BUSTER_WF_WMF_STORE_MEM) != 0u && mode != WF_WENC_ADDR_REG)
                {
                    st = WF_WENC_ERR_ZERO_MASK_MEM;
                    msg = "EVEX memory-destination store does not support zero-masking {z}";
                }
            }
        }
        if (st == WF_WENC_OK && bcast)
        {
            if ((flags & BUSTER_WF_WMF_BCAST_OK) == 0u || mode == WF_WENC_ADDR_REG)
            {
                st = WF_WENC_ERR_BAD_BROADCAST;
                msg = "EVEX broadcast {1toN} requires a broadcast-capable FV memory operand";
            }
        }
        if (st == WF_WENC_OK && !wf_wenc_reg_ok(meta->reg_kind, insn->dst_or_reg))
        {
            st = WF_WENC_ERR_REG_RANGE;
            msg = "dst_or_reg out of range for opcode register class";
        }
        if (st == WF_WENC_OK && !wf_wenc_reg_ok(meta->vvvv_kind, insn->vvvv))
        {
            st = WF_WENC_ERR_REG_RANGE;
            msg = "vvvv register out of range or unused";
        }
        if (st == WF_WENC_OK)
        {
            if (mode == WF_WENC_ADDR_REG)
            {
                if (!wf_wenc_reg_ok(meta->rm_reg_kind, insn->base_or_rm))
                {
                    st = WF_WENC_ERR_REG_RANGE;
                    msg = "base_or_rm register out of range for opcode";
                }
            }
            else if (mode == WF_WENC_ADDR_BASE || mode == WF_WENC_ADDR_BASE_INDEX)
            {
                if (insn->base_or_rm >= 16u)
                {
                    st = WF_WENC_ERR_REG_RANGE;
                    msg = "memory base GPR must be in 0..15";
                }
            }
            if (st == WF_WENC_OK && (mode == WF_WENC_ADDR_BASE_INDEX || mode == WF_WENC_ADDR_INDEX_DISP32))
            {
                if (insn->index >= 16u)
                {
                    st = WF_WENC_ERR_REG_RANGE;
                    msg = "SIB index GPR must be in 0..15";
                }
                else if (insn->index == 4u)
                {
                    st = WF_WENC_ERR_SIB_INDEX_RSP;
                    msg = "SIB index register cannot be rsp (4)";
                }
            }
        }
    }
    *out_msg = msg;
    return st;
}

// ---------------------------------------------------------------------------
// 3. 16-Wide Branch-Free AVX-512 16B-Lane Machine Encoder
// ---------------------------------------------------------------------------

static inline __m512i wf_wenc_pack_lo64_8(__m256i lo32, __m256i hi32)
{
    const __m512i vlo = _mm512_cvtepu32_epi64(lo32);
    const __m512i vhi = _mm512_cvtepu32_epi64(hi32);
    return _mm512_or_si512(vlo, _mm512_slli_epi64(vhi, 32));
}

static inline void wf_wenc_build_8lanes_16b(
    __m256i c0_h, __m256i c1_h, __m256i v_enc_h, __m256i v_op_h, __m256i v_disp_meta_h, __m256i v_modrm_h,
    __m256i v_sib_h, __m256i v_q_h, __m256i v_disp_h, __mmask8 km_sib_h, __mmask8 km_no_mrm_h, __mmask8 km_d8_h,
    __mmask8 km_d32_h, __m512i* out_blk0, __m512i* out_blk1, __m256i* out_head_len, __m256i* out_total_len)
{
    const __m256i v0 = _mm256_setzero_si256();
    const __m256i v1 = _mm256_set1_epi32(1);
    const __m256i v2 = _mm256_set1_epi32(2);
    const __m256i v3 = _mm256_set1_epi32(3);
    const __m256i v4 = _mm256_set1_epi32(4);
    const __m256i v5 = _mm256_set1_epi32(5);
    const __m256i v7 = _mm256_set1_epi32(7);
    const __m256i v15 = _mm256_set1_epi32(15);
    const __m256i v31 = _mm256_set1_epi32(31);
    const __m256i vff = _mm256_set1_epi32(0xFF);
    const __m512i v64_q = _mm512_set1_epi64(64);
    const __m512i v_ilo64 = _mm512_setr_epi64(0, 8, 1, 9, 2, 10, 3, 11);
    const __m512i v_ihi64 = _mm512_setr_epi64(4, 12, 5, 13, 6, 14, 7, 15);

    // Derive per-half operand bits locally to keep 16-lane cross-half ZMM live set minimal (eliminates Zen 5 spills).
    const __m256i v_vl_h = _mm256_and_si256(_mm256_srli_epi32(c0_h, 8), v3);
    const __m256i v_aaa_h = _mm256_and_si256(_mm256_srli_epi32(c0_h, 10), v7);
    const __mmask8 km_zero_h = _mm256_test_epi32_mask(c0_h, _mm256_set1_epi32(1 << 13));
    const __mmask8 km_bcast_h = _mm256_test_epi32_mask(c0_h, _mm256_set1_epi32(1 << 14));
    const __m256i v_mode_h = _mm256_and_si256(_mm256_srli_epi32(c0_h, 16), v7);
    const __m256i v_dst_h = _mm256_and_si256(_mm256_srli_epi32(c0_h, 24), v31);
    const __m256i v_vvvv_raw_h = _mm256_and_si256(c1_h, v31);
    const __m256i v_rm_h = _mm256_and_si256(_mm256_srli_epi32(c1_h, 8), v31);
    const __m256i v_idx_h = _mm256_and_si256(_mm256_srli_epi32(c1_h, 16), v15);
    const __m256i v_imm8_h = _mm256_and_si256(_mm256_srli_epi32(c1_h, 24), vff);

    const __m256i v_rext_h = _mm256_and_si256(_mm256_srli_epi32(v_disp_meta_h, 3), v3);
    const __mmask8 km_ext_h = _mm256_cmpneq_epi32_mask(v_rext_h, v0);
    const __mmask8 km_use_vvvv_h = _mm256_test_epi32_mask(v_disp_meta_h, _mm256_set1_epi32(0x20));
    const __m256i v_vvvv_h = _mm256_maskz_mov_epi32(km_use_vvvv_h, _mm256_mask_mov_epi32(v_vvvv_raw_h, km_ext_h, v_dst_h));
    const __m256i v_reg_h = _mm256_maskz_mov_epi32(_knot_mask8(km_ext_h), v_dst_h);

    const __mmask8 km_mreg_h = _kandn_mask8(km_no_mrm_h, _mm256_cmpeq_epi32_mask(v_mode_h, v0));
    const __mmask8 km_mbidx_h = _mm256_cmpeq_epi32_mask(v_mode_h, v2);
    const __mmask8 km_midx_h = _mm256_cmpeq_epi32_mask(v_mode_h, v3);
    const __mmask8 km_d32_only_h = _mm256_cmpge_epu32_mask(v_mode_h, v3);

    const __m256i v_r3_h = _mm256_and_si256(_mm256_srli_epi32(v_reg_h, 3), v1);
    const __m256i v_r4_h = _mm256_and_si256(_mm256_srli_epi32(v_reg_h, 4), v1);
    const __m256i v_b3_h = _mm256_maskz_mov_epi32(_knot_mask8(km_d32_only_h), _mm256_and_si256(_mm256_srli_epi32(v_rm_h, 3), v1));
    __m256i v_x3_h = _mm256_maskz_mov_epi32(km_mreg_h, _mm256_and_si256(_mm256_srli_epi32(v_rm_h, 4), v1));
    v_x3_h = _mm256_mask_mov_epi32(v_x3_h, _kor_mask8(km_mbidx_h, km_midx_h), _mm256_and_si256(_mm256_srli_epi32(v_idx_h, 3), v1));

    const __m256i v_kind = _mm256_and_si256(v_enc_h, v3);
    const __m256i v_mm = _mm256_and_si256(_mm256_srli_epi32(v_enc_h, 2), v3);
    const __m256i v_pp = _mm256_and_si256(_mm256_srli_epi32(v_enc_h, 4), v3);
    const __m256i v_w = _mm256_and_si256(_mm256_srli_epi32(v_enc_h, 6), v1);
    const __mmask8 km_imm = _mm256_test_epi32_mask(v_enc_h, _mm256_set1_epi32(0x80));

    const __mmask8 km_evex = _mm256_cmpeq_epi32_mask(v_kind, v1);
    const __mmask8 km_vex = _mm256_cmpeq_epi32_mask(v_kind, v2);
    const __mmask8 km_leg = _mm256_cmpeq_epi32_mask(v_kind, v3);
    const __mmask8 km_ret = _mm256_mask_cmpneq_epi32_mask(km_no_mrm_h, v_op_h, v0);

    // Inverted register extension bits for EVEX/VEX.
    const __m256i v_inv_r3 = _mm256_xor_si256(v_r3_h, v1);
    const __m256i v_inv_r4 = _mm256_xor_si256(v_r4_h, v1);
    const __m256i v_inv_x3 = _mm256_xor_si256(v_x3_h, v1);
    const __m256i v_inv_b3 = _mm256_xor_si256(v_b3_h, v1);
    const __m256i v_inv_vvvv = _mm256_xor_si256(_mm256_and_si256(v_vvvv_h, v15), v15);
    const __m256i v_inv_v4 = _mm256_xor_si256(_mm256_srli_epi32(v_vvvv_h, 4), v1);

    // 1. EVEX head (5 B: 0x62, P0, P1, P2, opbyte) — always hot path.
    const __m256i ev_p0 = _mm256_or_si256(
        _mm256_or_si256(_mm256_slli_epi32(v_inv_r3, 7), _mm256_slli_epi32(v_inv_x3, 6)),
        _mm256_or_si256(_mm256_slli_epi32(v_inv_b3, 5), _mm256_or_si256(_mm256_slli_epi32(v_inv_r4, 4), v_mm)));
    const __m256i ev_p1 = _mm256_or_si256(
        _mm256_or_si256(_mm256_slli_epi32(v_w, 7), _mm256_slli_epi32(v_inv_vvvv, 3)),
        _mm256_or_si256(v4, v_pp));
    const __m256i v_zbit = _mm256_maskz_mov_epi32(km_zero_h, _mm256_set1_epi32(0x80));
    const __m256i v_bbit = _mm256_maskz_mov_epi32(km_bcast_h, _mm256_set1_epi32(0x10));
    const __m256i ev_p2 = _mm256_or_si256(
        _mm256_or_si256(v_zbit, _mm256_slli_epi32(v_vl_h, 5)),
        _mm256_or_si256(v_bbit, _mm256_or_si256(_mm256_slli_epi32(v_inv_v4, 3), v_aaa_h)));
    const __m256i ev_d0 = _mm256_or_si256(
        _mm256_or_si256(_mm256_set1_epi32(0x62), _mm256_slli_epi32(ev_p0, 8)),
        _mm256_or_si256(_mm256_slli_epi32(ev_p1, 16), _mm256_slli_epi32(ev_p2, 24)));

    __m512i head64 = _mm512_maskz_mov_epi64(km_ret, _mm512_set1_epi64(0xC3));
    head64 = _mm512_mask_mov_epi64(head64, km_evex, wf_wenc_pack_lo64_8(ev_d0, v_op_h));
    __m256i hlen = _mm256_maskz_mov_epi32(km_ret, v1);
    hlen = _mm256_mask_mov_epi32(hlen, km_evex, v5);

    // 2. VEX head (canonical shortest: 3 B C5 when mm==1 && W==0 && x3==0 && b3==0; else 4 B C4).
    if (km_vex != 0u)
    {
        const __mmask8 km_vex_vl = _mm256_test_epi32_mask(v_disp_meta_h, _mm256_set1_epi32(0x40));
        const __m256i vex_l = _mm256_maskz_mov_epi32(km_vex_vl, _mm256_and_si256(v_vl_h, v1));
        const __mmask8 km_vex2 = _kand_mask8(
            km_vex,
            _kand_mask8(
                _mm256_cmpeq_epi32_mask(v_mm, v1),
                _mm256_testn_epi32_mask(_mm256_or_si256(v_w, _mm256_or_si256(v_x3_h, v_b3_h)), v1)));
        const __m256i vex_p1 = _mm256_or_si256(
            _mm256_or_si256(_mm256_slli_epi32(v_inv_vvvv, 3), _mm256_slli_epi32(vex_l, 2)),
            v_pp);
        const __m256i c5_p0 = _mm256_or_si256(_mm256_slli_epi32(v_inv_r3, 7), vex_p1);
        const __m256i c5_d0 = _mm256_or_si256(
            _mm256_set1_epi32(0xC5),
            _mm256_or_si256(_mm256_slli_epi32(c5_p0, 8), _mm256_slli_epi32(v_op_h, 16)));
        const __m256i c4_p0 = _mm256_or_si256(
            _mm256_or_si256(_mm256_slli_epi32(v_inv_r3, 7), _mm256_slli_epi32(v_inv_x3, 6)),
            _mm256_or_si256(_mm256_slli_epi32(v_inv_b3, 5), v_mm));
        const __m256i c4_p1 = _mm256_or_si256(_mm256_slli_epi32(v_w, 7), vex_p1);
        const __m256i c4_d0 = _mm256_or_si256(
            _mm256_or_si256(_mm256_set1_epi32(0xC4), _mm256_slli_epi32(c4_p0, 8)),
            _mm256_or_si256(_mm256_slli_epi32(c4_p1, 16), _mm256_slli_epi32(v_op_h, 24)));
        head64 = _mm512_mask_mov_epi64(head64, km_vex, _mm512_cvtepu32_epi64(_mm256_mask_mov_epi32(c4_d0, km_vex2, c5_d0)));
        hlen = _mm256_mask_mov_epi32(hlen, km_vex, _mm256_mask_mov_epi32(v4, km_vex2, v3));
    }

    // 3. Legacy head ([66|F3|F2] [REX] 0F [38|3A] opbyte, length 2..5 B).
    if (km_leg != 0u)
    {
        const __mmask8 km_pp1 = _mm256_cmpeq_epi32_mask(v_pp, v1);
        const __mmask8 km_pp2 = _mm256_cmpeq_epi32_mask(v_pp, v2);
        const __mmask8 km_pp3 = _mm256_cmpeq_epi32_mask(v_pp, v3);
        __m256i leg_pp = v0;
        leg_pp = _mm256_mask_mov_epi32(leg_pp, km_pp1, _mm256_set1_epi32(0x66));
        leg_pp = _mm256_mask_mov_epi32(leg_pp, km_pp2, _mm256_set1_epi32(0xF3));
        leg_pp = _mm256_mask_mov_epi32(leg_pp, km_pp3, _mm256_set1_epi32(0xF2));
        const __mmask8 km_has_pp = _mm256_cmpneq_epi32_mask(v_pp, v0);
        const __m256i leg_pp_len = _mm256_maskz_mov_epi32(km_has_pp, v1);

        const __m256i rex_low = _mm256_or_si256(
            _mm256_or_si256(_mm256_slli_epi32(v_w, 3), _mm256_slli_epi32(v_r3_h, 2)),
            _mm256_or_si256(_mm256_slli_epi32(v_x3_h, 1), v_b3_h));
        const __mmask8 km_has_rex = _mm256_cmpneq_epi32_mask(rex_low, v0);
        const __m256i leg_rex = _mm256_maskz_mov_epi32(km_has_rex, _mm256_or_si256(_mm256_set1_epi32(0x40), rex_low));
        const __m256i leg_rex_len = _mm256_maskz_mov_epi32(km_has_rex, v1);

        const __m256i leg_pre = _mm256_or_si256(leg_pp, _mm256_sllv_epi32(leg_rex, _mm256_slli_epi32(leg_pp_len, 3)));
        const __m256i leg_pre_len = _mm256_add_epi32(leg_pp_len, leg_rex_len);

        const __mmask8 km_mm2 = _mm256_cmpeq_epi32_mask(v_mm, v2);
        const __mmask8 km_mm3 = _mm256_cmpeq_epi32_mask(v_mm, v3);
        const __mmask8 km_mm3b = _kor_mask8(km_mm2, km_mm3);
        const __m256i esc_0f = _mm256_or_si256(_mm256_set1_epi32(0x0F), _mm256_slli_epi32(v_op_h, 8));
        const __m256i esc_mid = _mm256_mask_mov_epi32(_mm256_set1_epi32(0x38), km_mm3, _mm256_set1_epi32(0x3A));
        const __m256i esc_0f3x = _mm256_or_si256(
            _mm256_set1_epi32(0x0F),
            _mm256_or_si256(_mm256_slli_epi32(esc_mid, 8), _mm256_slli_epi32(v_op_h, 16)));
        const __m256i leg_esc = _mm256_mask_mov_epi32(esc_0f, km_mm3b, esc_0f3x);
        const __m256i leg_esc_len = _mm256_mask_mov_epi32(v2, km_mm3b, v3);

        const __m512i leg_head64 = _mm512_or_si512(
            _mm512_cvtepu32_epi64(leg_pre),
            _mm512_sllv_epi64(_mm512_cvtepu32_epi64(leg_esc), _mm512_cvtepu32_epi64(_mm256_slli_epi32(leg_pre_len, 3))));
        head64 = _mm512_mask_mov_epi64(head64, km_leg, leg_head64);
        hlen = _mm256_mask_mov_epi32(hlen, km_leg, _mm256_add_epi32(leg_pre_len, leg_esc_len));
    }

    // 4. Unified tail64: [modrm] [sib] [disp0|disp8|disp32] [imm8] (length 0 or 1..7 B).
    __m256i dlen = _mm256_maskz_mov_epi32(km_d8_h, v1);
    dlen = _mm256_mask_mov_epi32(dlen, km_d32_h, v4);
    __m256i dval = _mm256_maskz_mov_epi32(km_d8_h, _mm256_and_si256(v_q_h, vff));
    dval = _mm256_mask_mov_epi32(dval, km_d32_h, v_disp_h);

    const __m512i imm_q = _mm512_maskz_mov_epi64(km_imm, _mm512_cvtepu32_epi64(v_imm8_h));
    const __m512i payload64 = _mm512_or_si512(
        _mm512_cvtepu32_epi64(dval),
        _mm512_sllv_epi64(imm_q, _mm512_cvtepu32_epi64(_mm256_slli_epi32(dlen, 3))));

    const __m256i sib_len = _mm256_maskz_mov_epi32(km_sib_h, v1);
    const __m256i mrm_sib_len = _mm256_add_epi32(v1, sib_len);
    const __m256i mrm_sib = _mm256_or_si256(
        v_modrm_h,
        _mm256_maskz_mov_epi32(km_sib_h, _mm256_slli_epi32(v_sib_h, 8)));
    const __m512i raw_tail64 = _mm512_or_si512(
        _mm512_cvtepu32_epi64(mrm_sib),
        _mm512_sllv_epi64(payload64, _mm512_cvtepu32_epi64(_mm256_slli_epi32(mrm_sib_len, 3))));
    const __m512i tail64 = _mm512_maskz_mov_epi64(_knot_mask8(km_no_mrm_h), raw_tail64);

    const __m256i imm_len = _mm256_maskz_mov_epi32(km_imm, v1);
    const __m256i tlen = _mm256_maskz_mov_epi32(_knot_mask8(km_no_mrm_h), _mm256_add_epi32(_mm256_add_epi32(mrm_sib_len, dlen), imm_len));

    // 5. Stitch head64 + tail64 into 16B lanes and interleave into two contiguous 4x16B ZMM blocks.
    const __m512i hbits = _mm512_cvtepu32_epi64(_mm256_slli_epi32(hlen, 3));
    const __m512i lo64 = _mm512_or_si512(head64, _mm512_sllv_epi64(tail64, hbits));
    const __m512i hi64 = _mm512_srlv_epi64(tail64, _mm512_sub_epi64(v64_q, hbits));

    *out_blk0 = _mm512_permutex2var_epi64(lo64, v_ilo64, hi64);
    *out_blk1 = _mm512_permutex2var_epi64(lo64, v_ihi64, hi64);
    *out_head_len = hlen;
    *out_total_len = _mm256_add_epi32(hlen, tlen);
}

static inline void wf_wenc_store_compressed(uint8_t* dst, uint32_t n, __m512i vec, bool bounded)
{
    if (n != 0u)
    {
        if (BUSTER_LIKELY(!bounded))
        {
            _mm512_storeu_si512((void*)dst, vec);
        }
        else
        {
            const __mmask64 km = n >= 64u ? ~UINT64_C(0) : ((UINT64_C(1) << n) - UINT64_C(1));
            _mm512_mask_storeu_epi8((void*)dst, km, vec);
        }
    }
}

static WfWideEncResult wf_wide_enc_encode_batch(
    const WfWideEncInsn* insns, uint32_t count, uint64_t isa_mask, uint8_t* out_buf, uint32_t out_cap,
    WfWideEncReloc* relocs, uint32_t reloc_cap)
{
    WfWideEncResult res;
    memset(&res, 0, sizeof(res));
    res.status = WF_WENC_OK;

    if (count != 0u && insns == NULL)
    {
        res.status = WF_WENC_ERR_NULL_ARG;
        res.message = "null instruction input with nonzero count";
    }
    else if (out_cap != 0u && out_buf == NULL)
    {
        res.status = WF_WENC_ERR_NULL_ARG;
        res.message = "null output buffer with nonzero capacity";
    }
    else if (reloc_cap != 0u && relocs == NULL)
    {
        res.status = WF_WENC_ERR_NULL_ARG;
        res.message = "null relocation buffer with nonzero capacity";
    }

    for (uint32_t i = 0u; i < count && res.status == WF_WENC_OK; i += 1u)
    {
        const char* msg = NULL;
        const WfWideEncStatus st = wf_wide_enc_validate_insn(&insns[i], isa_mask, &msg);
        if (st != WF_WENC_OK)
        {
            res.status = st;
            res.fail_index = i;
            res.message = msg;
        }
    }

    if (res.status == WF_WENC_OK && count != 0u)
    {
        const __m512i lut_op = _mm512_load_si512((const void*)wf_wenc_tbl_op);
        const __m512i lut_enc = _mm512_load_si512((const void*)wf_wenc_tbl_enc);
        const __m512i lut_disp = _mm512_load_si512((const void*)wf_wenc_tbl_disp);
        const __m256i lut_lmask = _mm256_load_si256((const __m256i*)wf_wenc_len_mask16);
        const __m512i idx_01 = _mm512_setr_epi32(0, 4, 8, 12, 16, 20, 24, 28, 1, 5, 9, 13, 17, 21, 25, 29);
        const __m512i idx_23 = _mm512_setr_epi32(2, 6, 10, 14, 18, 22, 26, 30, 3, 7, 11, 15, 19, 23, 27, 31);
        const __m512i v_zero = _mm512_setzero_si512();
        const __m512i v_1 = _mm512_set1_epi32(1);
        const __m512i v_2 = _mm512_set1_epi32(2);
        const __m512i v_3 = _mm512_set1_epi32(3);
        const __m512i v_4 = _mm512_set1_epi32(4);
        const __m512i v_5 = _mm512_set1_epi32(5);
        const __m512i v_7 = _mm512_set1_epi32(7);
        const __m512i v_8 = _mm512_set1_epi32(8);
        const __m512i v_15 = _mm512_set1_epi32(15);
        const __m512i v_31 = _mm512_set1_epi32(31);

        uint32_t out_pos = 0u;
        uint32_t rel_pos = 0u;
        WfWideEncStats stats;
        memset(&stats, 0, sizeof(stats));

        for (uint32_t base = 0u; base < count && res.status == WF_WENC_OK; base += 16u)
        {
            const uint32_t rem = count - base;
            const uint32_t batch_n = rem >= 16u ? 16u : rem;
            const __mmask16 km_active = (__mmask16)(batch_n == 16u ? 0xFFFFu : ((1u << batch_n) - 1u));

            // Guard-page-safe loads: inactive tail lanes are zero-filled (WF_WENC_NOP, 0 bytes) without reading past count.
            __m512i r0;
            __m512i r1;
            __m512i r2;
            __m512i r3;
            if (BUSTER_LIKELY(batch_n == 16u))
            {
                r0 = _mm512_loadu_si512((const void*)(insns + base));
                r1 = _mm512_loadu_si512((const void*)(insns + base + 4u));
                r2 = _mm512_loadu_si512((const void*)(insns + base + 8u));
                r3 = _mm512_loadu_si512((const void*)(insns + base + 12u));
            }
            else
            {
                const __mmask16 m0 = (__mmask16)(batch_n >= 4u ? 0xFFFFu : ((1u << (batch_n * 4u)) - 1u));
                const __mmask16 m1 = batch_n <= 4u ? 0u : (__mmask16)(batch_n >= 8u ? 0xFFFFu : ((1u << ((batch_n - 4u) * 4u)) - 1u));
                const __mmask16 m2 = batch_n <= 8u ? 0u : (__mmask16)(batch_n >= 12u ? 0xFFFFu : ((1u << ((batch_n - 8u) * 4u)) - 1u));
                const __mmask16 m3 = batch_n <= 12u ? 0u : (__mmask16)((1u << ((batch_n - 12u) * 4u)) - 1u);
                r0 = _mm512_maskz_loadu_epi32(m0, (const void*)(insns + base));
                r1 = batch_n > 4u ? _mm512_maskz_loadu_epi32(m1, (const void*)(insns + base + 4u)) : v_zero;
                r2 = batch_n > 8u ? _mm512_maskz_loadu_epi32(m2, (const void*)(insns + base + 8u)) : v_zero;
                r3 = batch_n > 12u ? _mm512_maskz_loadu_epi32(m3, (const void*)(insns + base + 12u)) : v_zero;
            }

            // 4x4 32-bit AoS->SoA transpose into c0, c1, c2 (disp), c3 (sym_idx).
            const __m512i t01 = _mm512_permutex2var_epi32(r0, idx_01, r1);
            const __m512i t23 = _mm512_permutex2var_epi32(r2, idx_01, r3);
            const __m512i u01 = _mm512_permutex2var_epi32(r0, idx_23, r1);
            const __m512i u23 = _mm512_permutex2var_epi32(r2, idx_23, r3);
            const __m512i c0 = _mm512_shuffle_i32x4(t01, t23, 0x44);
            const __m512i c1 = _mm512_shuffle_i32x4(t01, t23, 0xEE);
            const __m512i c2 = _mm512_shuffle_i32x4(u01, u23, 0x44);
            const __m512i c3 = _mm512_shuffle_i32x4(u01, u23, 0xEE);

            // 3x single-uop VPERMB opcode table lookups.
            const __m128i op_b16 = _mm512_cvtepi32_epi8(c0);
            const __m512i op_z = _mm512_zextsi128_si512(op_b16);
            const __m512i v_opbyte = _mm512_cvtepu8_epi32(_mm512_castsi512_si128(_mm512_permutexvar_epi8(op_z, lut_op)));
            const __m512i v_enc = _mm512_cvtepu8_epi32(_mm512_castsi512_si128(_mm512_permutexvar_epi8(op_z, lut_enc)));
            const __m512i v_disp_meta = _mm512_cvtepu8_epi32(_mm512_castsi512_si128(_mm512_permutexvar_epi8(op_z, lut_disp)));

            const __m512i v_vl = _mm512_and_si512(_mm512_srli_epi32(c0, 8), v_3);
            const __mmask16 km_bcast = _mm512_test_epi32_mask(c0, _mm512_set1_epi32(1 << 14));
            const __mmask16 km_force32 = _mm512_test_epi32_mask(c0, _mm512_set1_epi32(1 << 15));
            const __m512i v_mode = _mm512_and_si512(_mm512_srli_epi32(c0, 16), v_7);
            const __m512i v_scale = _mm512_and_si512(_mm512_srli_epi32(c0, 19), v_3);
            const __mmask16 km_reloc = _mm512_mask_test_epi32_mask(km_active, c0, _mm512_set1_epi32(1 << 21));
            const __m512i v_dst_raw = _mm512_and_si512(_mm512_srli_epi32(c0, 24), v_31);
            const __m512i v_rm_raw = _mm512_and_si512(_mm512_srli_epi32(c1, 8), v_31);
            const __m512i v_idx_raw = _mm512_and_si512(_mm512_srli_epi32(c1, 16), v_15);
            const __m512i v_disp = _mm512_maskz_mov_epi32(_knot_mask16(km_reloc), c2);

            // Handle BLSR (/1) and BLSI (/3) opcode digits for ModRM.reg.
            const __m512i v_rext = _mm512_and_si512(_mm512_srli_epi32(v_disp_meta, 3), v_3);
            const __mmask16 km_ext1 = _mm512_cmpeq_epi32_mask(v_rext, v_1);
            const __mmask16 km_ext3 = _mm512_cmpeq_epi32_mask(v_rext, v_2);
            const __m512i v_reg = _mm512_mask_mov_epi32(_mm512_mask_mov_epi32(v_dst_raw, km_ext1, v_1), km_ext3, v_3);

            // Exact EVEX disp8*N compression scale shift (0..6 -> N in {1, 4, 8, 16, 32, 64}).
            const __m512i v_tmode = _mm512_and_si512(v_disp_meta, v_7);
            __m512i v_shift = v_zero;
            v_shift = _mm512_mask_mov_epi32(v_shift, _mm512_cmpeq_epi32_mask(v_tmode, v_1), v_2);
            v_shift = _mm512_mask_mov_epi32(v_shift, _mm512_cmpeq_epi32_mask(v_tmode, v_2), v_3);
            const __mmask16 km_fv = _mm512_cmpge_epu32_mask(v_tmode, v_3);
            v_shift = _mm512_mask_mov_epi32(v_shift, km_fv, _mm512_add_epi32(v_4, v_vl));
            v_shift = _mm512_mask_mov_epi32(v_shift, _kand_mask16(km_bcast, _mm512_cmpeq_epi32_mask(v_tmode, v_4)), v_2);
            v_shift = _mm512_mask_mov_epi32(v_shift, _kand_mask16(km_bcast, _mm512_cmpeq_epi32_mask(v_tmode, v_5)), v_3);

            // Addressing mode masks & exact 4-op branch-free EVEX disp8*N predicate.
            const __mmask16 km_no_mrm = _mm512_test_epi32_mask(v_disp_meta, _mm512_set1_epi32(0x80));
            const __mmask16 km_mreg = _kandn_mask16(km_no_mrm, _mm512_cmpeq_epi32_mask(v_mode, v_zero));
            const __mmask16 km_mbase = _mm512_cmpeq_epi32_mask(v_mode, v_1);
            const __mmask16 km_mbidx = _mm512_cmpeq_epi32_mask(v_mode, v_2);
            const __mmask16 km_midx = _mm512_cmpeq_epi32_mask(v_mode, v_3);
            const __mmask16 km_mabs = _mm512_cmpeq_epi32_mask(v_mode, v_4);
            const __mmask16 km_mrip = _mm512_cmpeq_epi32_mask(v_mode, v_5);
            const __mmask16 km_disp_var = _kor_mask16(km_mbase, km_mbidx);
            const __mmask16 km_disp32_only = _kor_mask16(km_midx, _kor_mask16(km_mabs, km_mrip));

            const __m512i v_q = _mm512_srav_epi32(v_disp, v_shift);
            const __m512i v_q8 = _mm512_srai_epi32(_mm512_slli_epi32(v_q, 24), 24);
            const __m512i v_rec = _mm512_sllv_epi32(v_q8, v_shift);
            const __mmask16 km_d8_exact = _mm512_mask_cmpeq_epi32_mask(km_disp_var, v_rec, v_disp);
            const __mmask16 km_disp_zero = _mm512_mask_testn_epi32_mask(km_disp_var, v_disp, v_disp);
            const __mmask16 km_base_rm5 = _mm512_mask_cmpeq_epi32_mask(km_disp_var, _mm512_and_si512(v_rm_raw, v_7), v_5);
            const __mmask16 km_d0 = _kandn_mask16(_kor_mask16(km_base_rm5, km_force32), km_disp_zero);
            const __mmask16 km_d8 = _kandn_mask16(_kor_mask16(km_d0, km_force32), km_d8_exact);
            const __mmask16 km_d32 = _kor_mask16(km_disp32_only, _kandn_mask16(_kor_mask16(km_d0, km_d8), km_disp_var));

            // SIB presence and byte (rsp/r12 mandatory 0x24, [base+idx*scale], [idx*scale+disp32], [abs32] 0x25).
            const __mmask16 km_base_rm4 = _mm512_mask_cmpeq_epi32_mask(km_mbase, _mm512_and_si512(v_rm_raw, v_7), v_4);
            const __mmask16 km_has_sib = _kor_mask16(_kor_mask16(km_base_rm4, km_mbidx), _kor_mask16(km_midx, km_mabs));
            const __m512i sib_scaled_idx = _mm512_or_si512(
                _mm512_slli_epi32(v_scale, 6),
                _mm512_slli_epi32(_mm512_and_si512(v_idx_raw, v_7), 3));
            __m512i v_sib = _mm512_set1_epi32(0x24);
            v_sib = _mm512_mask_or_epi32(v_sib, km_mbidx, sib_scaled_idx, _mm512_and_si512(v_rm_raw, v_7));
            v_sib = _mm512_mask_or_epi32(v_sib, km_midx, sib_scaled_idx, v_5);
            v_sib = _mm512_mask_mov_epi32(v_sib, km_mabs, _mm512_set1_epi32(0x25));

            // ModRM byte.
            __m512i v_mod = v_zero;
            v_mod = _mm512_mask_mov_epi32(v_mod, km_d8, _mm512_set1_epi32(0x40));
            v_mod = _mm512_mask_mov_epi32(v_mod, _kand_mask16(km_d32, km_disp_var), _mm512_set1_epi32(0x80));
            v_mod = _mm512_mask_mov_epi32(v_mod, km_mreg, _mm512_set1_epi32(0xC0));
            __m512i v_rm_field = _mm512_and_si512(v_rm_raw, v_7);
            v_rm_field = _mm512_mask_mov_epi32(v_rm_field, km_has_sib, v_4);
            v_rm_field = _mm512_mask_mov_epi32(v_rm_field, km_mrip, v_5);
            const __m512i v_modrm = _mm512_ternarylogic_epi32(v_mod, _mm512_slli_epi32(_mm512_and_si512(v_reg, v_7), 3), v_rm_field, 0xFE);

            // Synthesize 16B lanes in two 8-lane halves (lanes 0..7 -> blk0, blk1; lanes 8..15 -> blk2, blk3).
            __m512i blk0;
            __m512i blk1;
            __m512i blk2;
            __m512i blk3;
            __m256i hlen_lo;
            __m256i hlen_hi;
            __m256i tlen_lo;
            __m256i tlen_hi;

            wf_wenc_build_8lanes_16b(
                _mm512_castsi512_si256(c0), _mm512_castsi512_si256(c1), _mm512_castsi512_si256(v_enc),
                _mm512_castsi512_si256(v_opbyte), _mm512_castsi512_si256(v_disp_meta), _mm512_castsi512_si256(v_modrm),
                _mm512_castsi512_si256(v_sib), _mm512_castsi512_si256(v_q), _mm512_castsi512_si256(v_disp),
                (__mmask8)km_has_sib, (__mmask8)km_no_mrm, (__mmask8)km_d8, (__mmask8)km_d32,
                &blk0, &blk1, &hlen_lo, &tlen_lo);

            wf_wenc_build_8lanes_16b(
                _mm512_extracti64x4_epi64(c0, 1), _mm512_extracti64x4_epi64(c1, 1), _mm512_extracti64x4_epi64(v_enc, 1),
                _mm512_extracti64x4_epi64(v_opbyte, 1), _mm512_extracti64x4_epi64(v_disp_meta, 1),
                _mm512_extracti64x4_epi64(v_modrm, 1), _mm512_extracti64x4_epi64(v_sib, 1),
                _mm512_extracti64x4_epi64(v_q, 1), _mm512_extracti64x4_epi64(v_disp, 1),
                (__mmask8)(km_has_sib >> 8), (__mmask8)(km_no_mrm >> 8), (__mmask8)(km_d8 >> 8), (__mmask8)(km_d32 >> 8),
                &blk2, &blk3, &hlen_hi, &tlen_hi);

            const __m512i v_tlen = _mm512_inserti64x4(_mm512_castsi256_si512(tlen_lo), tlen_hi, 1);
            const __m512i v_hlen = _mm512_inserti64x4(_mm512_castsi256_si512(hlen_lo), hlen_hi, 1);
            const __m256i len_w16 = _mm512_cvtepi32_epi16(v_tlen);
            const __m256i mask_w16 = _mm256_permutexvar_epi16(len_w16, lut_lmask);
            const uint64_t km0 = (uint64_t)_mm256_extract_epi64(mask_w16, 0);
            const uint64_t km1 = (uint64_t)_mm256_extract_epi64(mask_w16, 1);
            const uint64_t km2 = (uint64_t)_mm256_extract_epi64(mask_w16, 2);
            const uint64_t km3 = (uint64_t)_mm256_extract_epi64(mask_w16, 3);

            const uint32_t n0 = (uint32_t)__builtin_popcountll(km0);
            const uint32_t n1 = (uint32_t)__builtin_popcountll(km1);
            const uint32_t n2 = (uint32_t)__builtin_popcountll(km2);
            const uint32_t n3 = (uint32_t)__builtin_popcountll(km3);
            const uint32_t batch_bytes = n0 + n1 + n2 + n3;

            if (BUSTER_UNLIKELY((uint64_t)out_pos + (uint64_t)batch_bytes > (uint64_t)out_cap))
            {
                res.status = WF_WENC_ERR_OUT_CAP;
                res.fail_index = base;
                res.message = "output buffer capacity exceeded";
            }
            else
            {
                const __m512i p0 = _mm512_maskz_compress_epi8((__mmask64)km0, blk0);
                const __m512i p1 = _mm512_maskz_compress_epi8((__mmask64)km1, blk1);
                const __m512i p2 = _mm512_maskz_compress_epi8((__mmask64)km2, blk2);
                const __m512i p3 = _mm512_maskz_compress_epi8((__mmask64)km3, blk3);

                const bool bounded = ((uint64_t)out_pos + (uint64_t)batch_bytes + 64u > (uint64_t)out_cap);
                uint8_t* const dst = out_buf + out_pos;
                wf_wenc_store_compressed(dst, n0, p0, bounded);
                wf_wenc_store_compressed(dst + n0, n1, p1, bounded);
                wf_wenc_store_compressed(dst + n0 + n1, n2, p2, bounded);
                wf_wenc_store_compressed(dst + n0 + n1 + n2, n3, p3, bounded);

                // Branch-free 16-lane byte prefix sum (max 16 * 15 = 240 <= 255) for RIP relocations.
                if (BUSTER_UNLIKELY(km_reloc != 0u))
                {
                    const __m128i len_b16 = _mm512_cvtepi32_epi8(v_tlen);
                    const __m128i ps1 = _mm_add_epi8(len_b16, _mm_slli_si128(len_b16, 1));
                    const __m128i ps2 = _mm_add_epi8(ps1, _mm_slli_si128(ps1, 2));
                    const __m128i ps3 = _mm_add_epi8(ps2, _mm_slli_si128(ps2, 4));
                    const __m128i inc_b16 = _mm_add_epi8(ps3, _mm_slli_si128(ps3, 8));
                    const __m128i exc_b16 = _mm_slli_si128(inc_b16, 1);

                    uint8_t exc_arr[16] __attribute__((aligned(16)));
                    uint32_t hlen_arr[16] __attribute__((aligned(64)));
                    int32_t disp_arr[16] __attribute__((aligned(64)));
                    uint32_t sym_arr[16] __attribute__((aligned(64)));
                    uint32_t enc_arr[16] __attribute__((aligned(64)));
                    _mm_store_si128((__m128i*)exc_arr, exc_b16);
                    _mm512_store_si512((void*)hlen_arr, v_hlen);
                    _mm512_store_si512((void*)disp_arr, c2);
                    _mm512_store_si512((void*)sym_arr, c3);
                    _mm512_store_si512((void*)enc_arr, v_enc);

                    uint32_t rmask = (uint32_t)km_reloc;
                    while (rmask != 0u && res.status == WF_WENC_OK)
                    {
                        const uint32_t lane = (uint32_t)__builtin_ctz(rmask);
                        rmask &= rmask - 1u;
                        if (rel_pos >= reloc_cap)
                        {
                            res.status = WF_WENC_ERR_RELOC_CAP;
                            res.fail_index = base + lane;
                            res.message = "relocation buffer capacity exceeded";
                        }
                        else
                        {
                            const uint32_t has_imm = (enc_arr[lane] >> 7) & 1u;
                            const uint32_t sib_add = ((uint32_t)km_has_sib >> lane) & 1u;
                            const uint32_t disp_off = out_pos + (uint32_t)exc_arr[lane] + hlen_arr[lane] + 1u + sib_add;
                            relocs[rel_pos++] = (WfWideEncReloc){
                                .offset = disp_off,
                                .sym_idx = sym_arr[lane],
                                .addend = disp_arr[lane] - 4 - (int32_t)has_imm,
                                .type = BUSTER_WF_WENC_RELOC_PC32,
                            };
                        }
                    }
                }

                if (res.status == WF_WENC_OK)
                {
                    const __mmask16 km_evex_all = _mm512_mask_cmpeq_epi32_mask(km_active, _mm512_and_si512(v_enc, v_3), v_1);
                    const __mmask16 km_gt8 = _mm512_mask_cmpgt_epu32_mask(km_active, v_tlen, v_8);
                    stats.total_insns += batch_n;
                    stats.encoded_bytes += batch_bytes;
                    stats.wide_gt8_insns += (uint32_t)__builtin_popcount((uint32_t)km_gt8);
                    stats.evex_disp0_hits += (uint32_t)__builtin_popcount((uint32_t)_kand_mask16(km_evex_all, km_d0));
                    stats.evex_disp8_hits += (uint32_t)__builtin_popcount((uint32_t)_kand_mask16(km_evex_all, km_d8));
                    stats.evex_disp32_insns += (uint32_t)__builtin_popcount((uint32_t)_kand_mask16(km_evex_all, km_d32));
                    stats.sib_insns += (uint32_t)__builtin_popcount((uint32_t)_kand_mask16(km_active, km_has_sib));
                    stats.rip_relocs += (uint32_t)__builtin_popcount((uint32_t)km_reloc);
                    out_pos += batch_bytes;
                }
            }
        }

        if (res.status == WF_WENC_OK)
        {
            res.bytes_written = out_pos;
            res.relocs_written = rel_pos;
            res.stats = stats;
        }
    }

    return res;
}

// ---------------------------------------------------------------------------
// 4. Standalone ELF64 ET_REL Object Writer (for llvm-objdump / llvm-readobj)
// ---------------------------------------------------------------------------

static bool wf_wide_enc_write_elf(
    const char* path, const uint8_t* text, uint32_t text_len, const WfWideEncReloc* relocs, uint32_t reloc_count,
    const WfWideEncSym* syms, uint32_t sym_count)
{
    bool ok = false;
    if (path != NULL && (text_len == 0u || text != NULL) && (reloc_count == 0u || relocs != NULL) &&
        (sym_count == 0u || syms != NULL))
    {
        static const char shstrtab[] = "\0.text\0.rela.text\0.symtab\0.strtab\0.shstrtab\0.note.GNU-stack\0";
        const uint32_t shstr_len = (uint32_t)(sizeof(shstrtab) - 1u);

        uint32_t strtab_len = 1u;
        bool names_ok = true;
        for (uint32_t i = 0u; i < sym_count && names_ok; i += 1u)
        {
            if (syms[i].name == NULL)
            {
                names_ok = false;
            }
            else
            {
                strtab_len += (uint32_t)strlen(syms[i].name) + 1u;
            }
        }

        if (names_ok)
        {
            const uint32_t total_syms = 2u + sym_count;
            const uint32_t text_off = 64u;
            const uint32_t rela_off = (text_off + text_len + 7u) & ~7u;
            const uint32_t rela_size = reloc_count * (uint32_t)sizeof(Elf64_Rela);
            const uint32_t symtab_off = (rela_off + rela_size + 7u) & ~7u;
            const uint32_t symtab_size = total_syms * (uint32_t)sizeof(Elf64_Sym);
            const uint32_t strtab_off = symtab_off + symtab_size;
            const uint32_t shstr_off = strtab_off + strtab_len;
            const uint32_t shdr_off = (shstr_off + shstr_len + 7u) & ~7u;
            const uint32_t sh_count = 7u;
            const uint32_t total_size = shdr_off + sh_count * (uint32_t)sizeof(Elf64_Shdr);

            uint8_t* const buf = (uint8_t*)calloc(1u, (size_t)total_size);
            if (buf != NULL)
            {
                Elf64_Ehdr* const eh = (Elf64_Ehdr*)buf;
                eh->e_ident[EI_MAG0] = ELFMAG0;
                eh->e_ident[EI_MAG1] = ELFMAG1;
                eh->e_ident[EI_MAG2] = ELFMAG2;
                eh->e_ident[EI_MAG3] = ELFMAG3;
                eh->e_ident[EI_CLASS] = ELFCLASS64;
                eh->e_ident[EI_DATA] = ELFDATA2LSB;
                eh->e_ident[EI_VERSION] = EV_CURRENT;
                eh->e_ident[EI_OSABI] = ELFOSABI_NONE;
                eh->e_type = ET_REL;
                eh->e_machine = EM_X86_64;
                eh->e_version = EV_CURRENT;
                eh->e_shoff = shdr_off;
                eh->e_ehsize = sizeof(Elf64_Ehdr);
                eh->e_shentsize = sizeof(Elf64_Shdr);
                eh->e_shnum = (uint16_t)sh_count;
                eh->e_shstrndx = 5u;

                if (text_len != 0u)
                {
                    memcpy(buf + text_off, text, text_len);
                }

                Elf64_Rela* const erela = (Elf64_Rela*)(buf + rela_off);
                bool relocs_ok = true;
                for (uint32_t i = 0u; i < reloc_count && relocs_ok; i += 1u)
                {
                    if (relocs[i].sym_idx >= sym_count)
                    {
                        relocs_ok = false;
                    }
                    else
                    {
                        erela[i].r_offset = (Elf64_Addr)relocs[i].offset;
                        erela[i].r_info = ELF64_R_INFO((Elf64_Xword)(relocs[i].sym_idx + 2u), (Elf64_Xword)relocs[i].type);
                        erela[i].r_addend = (Elf64_Sxword)relocs[i].addend;
                    }
                }

                Elf64_Sym* const esym = (Elf64_Sym*)(buf + symtab_off);
                esym[1].st_info = ELF64_ST_INFO(STB_LOCAL, STT_SECTION);
                esym[1].st_shndx = 1u;

                uint32_t spos = 1u;
                for (uint32_t i = 0u; i < sym_count; i += 1u)
                {
                    const size_t nlen = strlen(syms[i].name);
                    memcpy(buf + strtab_off + spos, syms[i].name, nlen + 1u);
                    esym[2u + i].st_name = spos;
                    esym[2u + i].st_info = ELF64_ST_INFO(STB_GLOBAL, syms[i].is_defined ? STT_FUNC : STT_NOTYPE);
                    esym[2u + i].st_other = STV_DEFAULT;
                    esym[2u + i].st_shndx = syms[i].is_defined ? 1u : SHN_UNDEF;
                    esym[2u + i].st_value = syms[i].is_defined ? (Elf64_Addr)syms[i].text_off : 0u;
                    esym[2u + i].st_size = syms[i].is_defined ? (Elf64_Xword)syms[i].size : 0u;
                    spos += (uint32_t)(nlen + 1u);
                }

                memcpy(buf + shstr_off, shstrtab, shstr_len);

                Elf64_Shdr* const sh = (Elf64_Shdr*)(buf + shdr_off);
                // 1: .text
                sh[1].sh_name = 1u;
                sh[1].sh_type = SHT_PROGBITS;
                sh[1].sh_flags = SHF_ALLOC | SHF_EXECINSTR;
                sh[1].sh_offset = text_off;
                sh[1].sh_size = text_len;
                sh[1].sh_addralign = 16u;
                // 2: .rela.text
                sh[2].sh_name = 7u;
                sh[2].sh_type = SHT_RELA;
                sh[2].sh_flags = SHF_INFO_LINK;
                sh[2].sh_offset = rela_off;
                sh[2].sh_size = rela_size;
                sh[2].sh_link = 3u;
                sh[2].sh_info = 1u;
                sh[2].sh_addralign = 8u;
                sh[2].sh_entsize = sizeof(Elf64_Rela);
                // 3: .symtab
                sh[3].sh_name = 18u;
                sh[3].sh_type = SHT_SYMTAB;
                sh[3].sh_offset = symtab_off;
                sh[3].sh_size = symtab_size;
                sh[3].sh_link = 4u;
                sh[3].sh_info = 2u;
                sh[3].sh_addralign = 8u;
                sh[3].sh_entsize = sizeof(Elf64_Sym);
                // 4: .strtab
                sh[4].sh_name = 26u;
                sh[4].sh_type = SHT_STRTAB;
                sh[4].sh_offset = strtab_off;
                sh[4].sh_size = strtab_len;
                sh[4].sh_addralign = 1u;
                // 5: .shstrtab
                sh[5].sh_name = 34u;
                sh[5].sh_type = SHT_STRTAB;
                sh[5].sh_offset = shstr_off;
                sh[5].sh_size = shstr_len;
                sh[5].sh_addralign = 1u;
                // 6: .note.GNU-stack
                sh[6].sh_name = 44u;
                sh[6].sh_type = SHT_PROGBITS;
                sh[6].sh_offset = total_size;
                sh[6].sh_size = 0u;
                sh[6].sh_addralign = 1u;

                if (relocs_ok)
                {
                    FILE* const fp = fopen(path, "wb");
                    if (fp != NULL)
                    {
                        const size_t nw = fwrite(buf, 1u, (size_t)total_size, fp);
                        const bool ferr = (ferror(fp) != 0);
                        const int crc = fclose(fp);
                        if (nw == (size_t)total_size && !ferr && crc == 0)
                        {
                            ok = true;
                        }
                    }
                }
                free(buf);
            }
        }
    }
    return ok;
}

// ---------------------------------------------------------------------------
// 5. Canonical AT&T Assembly Printer (for LLVM MC Oracle Parity)
// ---------------------------------------------------------------------------

static void wf_wenc_fmt_reg(char* dst, size_t cap, uint8_t reg_kind, uint8_t vl, uint8_t reg)
{
    static const char* const gpr32[16] = {
        "%eax",
        "%ecx",
        "%edx",
        "%ebx",
        "%esp",
        "%ebp",
        "%esi",
        "%edi",
        "%r8d",
        "%r9d",
        "%r10d",
        "%r11d",
        "%r12d",
        "%r13d",
        "%r14d",
        "%r15d",
    };
    static const char* const gpr64[16] = {
        "%rax",
        "%rcx",
        "%rdx",
        "%rbx",
        "%rsp",
        "%rbp",
        "%rsi",
        "%rdi",
        "%r8",
        "%r9",
        "%r10",
        "%r11",
        "%r12",
        "%r13",
        "%r14",
        "%r15",
    };
    if (reg_kind == WF_WENC_RK_VEC32 || reg_kind == WF_WENC_RK_VEC16)
    {
        const char* const pfx = vl == WF_WENC_VL_512 ? "zmm" : (vl == WF_WENC_VL_256 ? "ymm" : "xmm");
        snprintf(dst, cap, "%%%s%u", pfx, (unsigned)reg);
    }
    else if (reg_kind == WF_WENC_RK_GPR32)
    {
        snprintf(dst, cap, "%s", gpr32[reg & 15u]);
    }
    else if (reg_kind == WF_WENC_RK_GPR64)
    {
        snprintf(dst, cap, "%s", gpr64[reg & 15u]);
    }
    else if (reg_kind == WF_WENC_RK_KMASK)
    {
        snprintf(dst, cap, "%%k%u", (unsigned)(reg & 7u));
    }
    else
    {
        dst[0] = '\0';
    }
}

static bool wf_wenc_fmt_mem(
    char* dst, size_t cap, const WfWideEncInsn* insn, const WfWideEncSym* syms, uint32_t sym_count, uint8_t bcast_elem)
{
    static const char* const gpr64[16] = {
        "%rax",
        "%rcx",
        "%rdx",
        "%rbx",
        "%rsp",
        "%rbp",
        "%rsi",
        "%rdi",
        "%r8",
        "%r9",
        "%r10",
        "%r11",
        "%r12",
        "%r13",
        "%r14",
        "%r15",
    };
    bool ok = true;
    const uint8_t mode = (uint8_t)(insn->mode_scale & BUSTER_WF_WENC_ADDR_MASK);
    const uint8_t scale = (uint8_t)(1u << ((insn->mode_scale & BUSTER_WF_WENC_SCALE_MASK) >> BUSTER_WF_WENC_SCALE_SHIFT));
    const bool has_reloc = (insn->mode_scale & BUSTER_WF_WENC_F_RELOC) != 0u;
    const bool bcast = (insn->vl_mask & BUSTER_WF_WENC_F_BROADCAST) != 0u;
    const uint8_t vl = (uint8_t)(insn->vl_mask & BUSTER_WF_WENC_VL_MASK);

    char base_buf[128];
    base_buf[0] = '\0';
    if (mode == WF_WENC_ADDR_BASE)
    {
        if (insn->disp == 0)
        {
            snprintf(base_buf, sizeof(base_buf), "(%s)", gpr64[insn->base_or_rm & 15u]);
        }
        else
        {
            snprintf(base_buf, sizeof(base_buf), "%lld(%s)", (long long)insn->disp, gpr64[insn->base_or_rm & 15u]);
        }
    }
    else if (mode == WF_WENC_ADDR_BASE_INDEX)
    {
        if (insn->disp == 0)
        {
            snprintf(base_buf, sizeof(base_buf), "(%s,%s,%u)", gpr64[insn->base_or_rm & 15u], gpr64[insn->index & 15u],
                     (unsigned)scale);
        }
        else
        {
            snprintf(base_buf, sizeof(base_buf), "%lld(%s,%s,%u)", (long long)insn->disp, gpr64[insn->base_or_rm & 15u],
                     gpr64[insn->index & 15u], (unsigned)scale);
        }
    }
    else if (mode == WF_WENC_ADDR_INDEX_DISP32)
    {
        if (insn->disp == 0)
        {
            snprintf(base_buf, sizeof(base_buf), "(,%s,%u)", gpr64[insn->index & 15u], (unsigned)scale);
        }
        else
        {
            snprintf(base_buf, sizeof(base_buf), "%lld(,%s,%u)", (long long)insn->disp, gpr64[insn->index & 15u],
                     (unsigned)scale);
        }
    }
    else if (mode == WF_WENC_ADDR_ABS32)
    {
        snprintf(base_buf, sizeof(base_buf), "%lld", (long long)insn->disp);
    }
    else if (mode == WF_WENC_ADDR_RIP)
    {
        if (has_reloc)
        {
            if (insn->sym_idx >= sym_count || syms[insn->sym_idx].name == NULL)
            {
                ok = false;
            }
            else if (insn->disp == 0)
            {
                snprintf(base_buf, sizeof(base_buf), "%s(%%rip)", syms[insn->sym_idx].name);
            }
            else if (insn->disp > 0)
            {
                snprintf(base_buf, sizeof(base_buf), "%s+%lld(%%rip)", syms[insn->sym_idx].name, (long long)insn->disp);
            }
            else
            {
                snprintf(base_buf, sizeof(base_buf), "%s%lld(%%rip)", syms[insn->sym_idx].name, (long long)insn->disp);
            }
        }
        else
        {
            snprintf(base_buf, sizeof(base_buf), "%lld(%%rip)", (long long)insn->disp);
        }
    }
    else
    {
        ok = false;
    }

    if (ok)
    {
        if (bcast && bcast_elem != 0u)
        {
            const uint32_t vbytes = vl == WF_WENC_VL_512 ? 64u : (vl == WF_WENC_VL_256 ? 32u : 16u);
            const uint32_t lanes = vbytes / (uint32_t)bcast_elem;
            snprintf(dst, cap, "%s{1to%u}", base_buf, (unsigned)lanes);
        }
        else
        {
            snprintf(dst, cap, "%s", base_buf);
        }
    }
    return ok;
}

static bool wf_wide_enc_emit_asm(
    const char* path, const WfWideEncInsn* insns, uint32_t count, const WfWideEncSym* syms, uint32_t sym_count,
    const uint32_t* func_starts, uint32_t func_count)
{
    bool ok = false;
    if (path != NULL && (count == 0u || insns != NULL) && (sym_count == 0u || syms != NULL) &&
        (func_count == 0u || func_starts != NULL))
    {
        FILE* const fp = fopen(path, "wb");
        if (fp != NULL)
        {
            bool emit_ok = true;
            fprintf(fp, ".text\n");
            uint32_t next_fn = 0u;
            for (uint32_t i = 0u; i < count && emit_ok; i += 1u)
            {
                while (next_fn < func_count && func_starts[next_fn] == i)
                {
                    if (next_fn < sym_count && syms[next_fn].is_defined && syms[next_fn].name != NULL)
                    {
                        fprintf(fp, ".globl %s\n.type %s,@function\n%s:\n", syms[next_fn].name, syms[next_fn].name,
                                syms[next_fn].name);
                    }
                    next_fn += 1u;
                }

                const WfWideEncInsn* const in = &insns[i];
                if (in->op == WF_WENC_NOP)
                {
                    continue;
                }
                if (in->op == WF_WENC_RET)
                {
                    fprintf(fp, "    ret\n");
                    continue;
                }
                if (in->op >= WF_WENC_OP_COUNT)
                {
                    emit_ok = false;
                    continue;
                }

                const WfWideEncOpMeta* const meta = &wf_wenc_meta[in->op];
                const uint16_t flags = meta->flags;
                const uint8_t vl = (uint8_t)(in->vl_mask & BUSTER_WF_WENC_VL_MASK);
                const uint8_t kmask = (uint8_t)((in->vl_mask & BUSTER_WF_WENC_KMASK_MASK) >> BUSTER_WF_WENC_KMASK_SHIFT);
                const bool zeroing = (in->vl_mask & BUSTER_WF_WENC_F_ZEROING) != 0u;
                const bool bcast = (in->vl_mask & BUSTER_WF_WENC_F_BROADCAST) != 0u;
                const bool force_d32 = (in->vl_mask & BUSTER_WF_WENC_F_FORCE_DISP32) != 0u;
                const uint8_t mode = (uint8_t)(in->mode_scale & BUSTER_WF_WENC_ADDR_MASK);

                char pfx[32];
                pfx[0] = '\0';
                const bool need_evex_pfx =
                    ((flags & BUSTER_WF_WMF_EVEX_DUAL_VEX) != 0u && vl < WF_WENC_VL_512 && in->dst_or_reg < 16u &&
                     in->vvvv < 16u && (mode != WF_WENC_ADDR_REG || in->base_or_rm < 16u) && kmask == 0u && !bcast);
                if (need_evex_pfx && force_d32)
                {
                    snprintf(pfx, sizeof(pfx), "{evex} {disp32} ");
                }
                else if (need_evex_pfx)
                {
                    snprintf(pfx, sizeof(pfx), "{evex} ");
                }
                else if (force_d32)
                {
                    snprintf(pfx, sizeof(pfx), "{disp32} ");
                }

                char reg_s[32];
                char vvvv_s[32];
                char rm_s[160];
                char mask_s[32];
                wf_wenc_fmt_reg(reg_s, sizeof(reg_s), meta->reg_kind, vl, in->dst_or_reg);
                wf_wenc_fmt_reg(vvvv_s, sizeof(vvvv_s), meta->vvvv_kind, vl, in->vvvv);
                if (mode == WF_WENC_ADDR_REG)
                {
                    wf_wenc_fmt_reg(rm_s, sizeof(rm_s), meta->rm_reg_kind, vl, in->base_or_rm);
                }
                else if (!wf_wenc_fmt_mem(rm_s, sizeof(rm_s), in, syms, sym_count, meta->bcast_elem))
                {
                    emit_ok = false;
                }

                if (kmask != 0u && zeroing)
                {
                    snprintf(mask_s, sizeof(mask_s), "{%%k%u}{z}", (unsigned)kmask);
                }
                else if (kmask != 0u)
                {
                    snprintf(mask_s, sizeof(mask_s), "{%%k%u}", (unsigned)kmask);
                }
                else
                {
                    mask_s[0] = '\0';
                }

                if (emit_ok)
                {
                    if ((flags & BUSTER_WF_WMF_HAS_IMM8) != 0u)
                    {
                        if ((flags & BUSTER_WF_WMF_USES_VVVV) != 0u)
                        {
                            fprintf(fp, "    %s%s $0x%02x, %s, %s, %s%s\n", pfx, meta->mnemonic, (unsigned)in->imm8,
                                    rm_s, vvvv_s, reg_s, mask_s);
                        }
                        else
                        {
                            fprintf(fp, "    %s%s $0x%02x, %s, %s\n", pfx, meta->mnemonic, (unsigned)in->imm8, rm_s,
                                    reg_s);
                        }
                    }
                    else if ((flags & BUSTER_WF_WMF_RMV_ORDER) != 0u)
                    {
                        fprintf(fp, "    %s%s %s, %s, %s\n", pfx, meta->mnemonic, vvvv_s, rm_s, reg_s);
                    }
                    else if ((flags & BUSTER_WF_WMF_USES_VVVV) != 0u)
                    {
                        fprintf(fp, "    %s%s %s, %s, %s%s\n", pfx, meta->mnemonic, rm_s, vvvv_s, reg_s, mask_s);
                    }
                    else if ((flags & BUSTER_WF_WMF_MR_DIR) != 0u)
                    {
                        fprintf(fp, "    %s%s %s, %s%s\n", pfx, meta->mnemonic, reg_s, rm_s, mask_s);
                    }
                    else
                    {
                        fprintf(fp, "    %s%s %s, %s%s\n", pfx, meta->mnemonic, rm_s, reg_s, mask_s);
                    }
                }
            }
            const bool ferr = (ferror(fp) != 0);
            const int crc = fclose(fp);
            if (emit_ok && !ferr && crc == 0)
            {
                ok = true;
            }
        }
    }
    return ok;
}

// ---------------------------------------------------------------------------
// 6. Deterministic WFEVEX1 + CRC32C Binary Fixture Codec
// ---------------------------------------------------------------------------

static uint32_t wf_wide_enc_crc32c(const uint8_t* data, size_t len)
{
    uint64_t crc = UINT64_C(0xFFFFFFFF);
    size_t i = 0u;
    while (i + 8u <= len)
    {
        uint64_t w;
        memcpy(&w, data + i, 8u);
        crc = _mm_crc32_u64(crc, w);
        i += 8u;
    }
    while (i < len)
    {
        crc = (uint64_t)_mm_crc32_u8((uint32_t)crc, data[i]);
        i += 1u;
    }
    return (uint32_t)(crc ^ UINT64_C(0xFFFFFFFF));
}

static bool wf_wide_enc_fixture_write(
    const char* path, uint64_t isa_mask, const WfWideEncInsn* insns, uint32_t count, const char* const* sym_names,
    uint32_t sym_count)
{
    bool ok = false;
    if (path != NULL && (count == 0u || insns != NULL) && (sym_count == 0u || sym_names != NULL))
    {
        size_t str_bytes = 0u;
        bool names_ok = true;
        for (uint32_t i = 0u; i < sym_count && names_ok; i += 1u)
        {
            if (sym_names[i] == NULL)
            {
                names_ok = false;
            }
            else
            {
                str_bytes += strlen(sym_names[i]) + 1u;
            }
        }
        if (names_ok && str_bytes <= UINT32_MAX)
        {
            const size_t insn_bytes = (size_t)count * sizeof(WfWideEncInsn);
            const size_t payload_bytes = insn_bytes + str_bytes;
            const size_t total_bytes = sizeof(WfWideEncFixtureHdr) + payload_bytes;
            uint8_t* const buf = (uint8_t*)malloc(total_bytes);
            if (buf != NULL)
            {
                uint8_t* const payload = buf + sizeof(WfWideEncFixtureHdr);
                if (insn_bytes != 0u)
                {
                    memcpy(payload, insns, insn_bytes);
                }
                size_t spos = insn_bytes;
                for (uint32_t i = 0u; i < sym_count; i += 1u)
                {
                    const size_t nlen = strlen(sym_names[i]) + 1u;
                    memcpy(payload + spos, sym_names[i], nlen);
                    spos += nlen;
                }
                WfWideEncFixtureHdr hdr;
                hdr.magic0 = BUSTER_WF_WENC_FIXTURE_MAGIC0;
                hdr.magic1 = BUSTER_WF_WENC_FIXTURE_MAGIC1;
                hdr.version = BUSTER_WF_WENC_FIXTURE_VERSION;
                hdr.crc32c = wf_wide_enc_crc32c(payload, payload_bytes);
                hdr.isa_mask = isa_mask;
                hdr.insn_count = count;
                hdr.sym_count = sym_count;
                hdr.str_bytes = (uint32_t)str_bytes;
                hdr.reserved = 0u;
                memcpy(buf, &hdr, sizeof(hdr));

                FILE* const fp = fopen(path, "wb");
                if (fp != NULL)
                {
                    const size_t nw = fwrite(buf, 1u, total_bytes, fp);
                    const bool ferr = (ferror(fp) != 0);
                    const int crc = fclose(fp);
                    if (nw == total_bytes && !ferr && crc == 0)
                    {
                        ok = true;
                    }
                }
                free(buf);
            }
        }
    }
    return ok;
}

static bool wf_wide_enc_fixture_read(
    const char* path, uint64_t* out_isa_mask, WfWideEncInsn** out_insns, uint32_t* out_count, char*** out_sym_names,
    uint32_t* out_sym_count)
{
    bool ok = false;
    if (out_isa_mask != NULL)
    {
        *out_isa_mask = 0u;
    }
    if (out_insns != NULL)
    {
        *out_insns = NULL;
    }
    if (out_count != NULL)
    {
        *out_count = 0u;
    }
    if (out_sym_names != NULL)
    {
        *out_sym_names = NULL;
    }
    if (out_sym_count != NULL)
    {
        *out_sym_count = 0u;
    }
    if (path != NULL && out_isa_mask != NULL && out_insns != NULL && out_count != NULL && out_sym_names != NULL &&
        out_sym_count != NULL)
    {
        FILE* const fp = fopen(path, "rb");
        if (fp != NULL)
        {
            if (fseek(fp, 0, SEEK_END) == 0)
            {
                const long fsz = ftell(fp);
                if (fsz >= (long)sizeof(WfWideEncFixtureHdr) && fseek(fp, 0, SEEK_SET) == 0)
                {
                    const size_t total = (size_t)fsz;
                    uint8_t* const buf = (uint8_t*)malloc(total);
                    if (buf != NULL)
                    {
                        if (fread(buf, 1u, total, fp) == total)
                        {
                            WfWideEncFixtureHdr hdr;
                            memcpy(&hdr, buf, sizeof(hdr));
                            const size_t insn_bytes = (size_t)hdr.insn_count * sizeof(WfWideEncInsn);
                            const size_t expect = sizeof(WfWideEncFixtureHdr) + insn_bytes + (size_t)hdr.str_bytes;
                            if (hdr.magic0 == BUSTER_WF_WENC_FIXTURE_MAGIC0 &&
                                hdr.magic1 == BUSTER_WF_WENC_FIXTURE_MAGIC1 &&
                                hdr.version == BUSTER_WF_WENC_FIXTURE_VERSION && hdr.reserved == 0u &&
                                expect == total &&
                                wf_wide_enc_crc32c(buf + sizeof(hdr), total - sizeof(hdr)) == hdr.crc32c)
                            {
                                WfWideEncInsn* insns_out = NULL;
                                char** names_out = NULL;
                                bool alloc_ok = true;
                                if (hdr.insn_count != 0u)
                                {
                                    insns_out = (WfWideEncInsn*)malloc(insn_bytes);
                                    if (insns_out == NULL)
                                    {
                                        alloc_ok = false;
                                    }
                                    else
                                    {
                                        memcpy(insns_out, buf + sizeof(hdr), insn_bytes);
                                    }
                                }
                                if (alloc_ok && hdr.sym_count != 0u)
                                {
                                    names_out = (char**)calloc((size_t)hdr.sym_count, sizeof(char*));
                                    if (names_out == NULL)
                                    {
                                        alloc_ok = false;
                                    }
                                    else
                                    {
                                        const uint8_t* const sbase = buf + sizeof(hdr) + insn_bytes;
                                        size_t soff = 0u;
                                        for (uint32_t si = 0u; si < hdr.sym_count && alloc_ok; si += 1u)
                                        {
                                            const void* const nul = memchr(sbase + soff, '\0', (size_t)hdr.str_bytes - soff);
                                            if (nul == NULL)
                                            {
                                                alloc_ok = false;
                                            }
                                            else
                                            {
                                                const size_t nlen = (size_t)((const uint8_t*)nul - (sbase + soff));
                                                names_out[si] = (char*)malloc(nlen + 1u);
                                                if (names_out[si] == NULL)
                                                {
                                                    alloc_ok = false;
                                                }
                                                else
                                                {
                                                    memcpy(names_out[si], sbase + soff, nlen + 1u);
                                                    soff += nlen + 1u;
                                                }
                                            }
                                        }
                                        if (alloc_ok && soff != (size_t)hdr.str_bytes)
                                        {
                                            alloc_ok = false;
                                        }
                                    }
                                }
                                else if (alloc_ok && hdr.str_bytes != 0u)
                                {
                                    alloc_ok = false;
                                }

                                if (alloc_ok)
                                {
                                    *out_isa_mask = hdr.isa_mask;
                                    *out_insns = insns_out;
                                    *out_count = hdr.insn_count;
                                    *out_sym_names = names_out;
                                    *out_sym_count = hdr.sym_count;
                                    ok = true;
                                }
                                else
                                {
                                    free(insns_out);
                                    if (names_out != NULL)
                                    {
                                        for (uint32_t si = 0u; si < hdr.sym_count; si += 1u)
                                        {
                                            free(names_out[si]);
                                        }
                                        free(names_out);
                                    }
                                }
                            }
                        }
                        free(buf);
                    }
                }
            }
            fclose(fp);
        }
    }
    return ok;
}
