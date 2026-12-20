// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Wavefront optimizing path wide-EVEX 16B-lane machine encoder & parity fixture format (#5525, #5287):
//   - Standalone module with zero dependency on -O0 WfEngine or c_wavefront_encode.c (+0 B in buster-wf-cc).
//   - 16-wide AVX-512 16B-lane branch-free encoder eliminating #5287's 8B EVEX disp32 lane overflow
//     (zero raw-mop overflows for 6..12 B EVEX, VEX2/VEX3, and legacy x86-64 encodings).
//   - Exact EVEX compressed disp8*N scaling across FVM (N=16/32/64), FV + {1toN} broadcast (N=4/8),
//     T1S (vpcompressb N=1, vpcompressd N=4, vpcompressq N=8), SIB (rsp/r12, scaled index), rbp/r13 disp0,
//     forced {disp32}, and RIP-relative R_X86_64_PC32 relocations (including imm8 -5 addend adjustment).
//   - Explicit target ISA feature gating via BUSTER_WF_ISA_* (#5522/#5525: AVX512F/BW/DQ/VL, VBMI, VBMI2,
//     VPCLMULQDQ, PCLMUL, AVX2, FMA, BMI1/BMI2, LZCNT, POPCNT, SSE2).
//   - Deterministic WFEVEX1 + CRC32C binary fixture container and standalone ELF64 ET_REL + AT&T asm emitters
//     for independent external LLVM MC / llvm-objdump / llvm-readobj parity verification.
//
// SIMD Producer-Consumer & Memory Contract (docs/coding-style.md):
//   - Input: contiguous array insns[0..count) of 16-byte WfWideEncInsn records (no alignment required;
//     partial tail chunks use masked AVX-512 loads and never read past insns + count).
//   - Output: caller-owned out_buf[0..out_cap) and optional relocs[0..reloc_cap). Every 16-lane batch
//     validates exact byte and relocation bounds before storing; within 64 B of out_cap, stores switch
//     to exact-length masked byte stores so no byte past out_buf + out_cap is ever touched.
//   - Validation: ISA gating, register ranges, masking/{z}/broadcast legality, and SIB index!=rsp are
//     checked 16-wide in AVX-512 before writing each batch; invalid input or insufficient capacity returns
//     an explicit WfWideEncStatus with failing lane index, bytes_written == 0, and diagnostic message.
#pragma once

#include <buster/base.h>
#include <buster/compiler/c_wavefront_opt.h>

#define BUSTER_WF_WENC_FIXTURE_MAGIC0 UINT32_C(0x56454657) // "WFEV"
#define BUSTER_WF_WENC_FIXTURE_MAGIC1 UINT32_C(0x31584545) // "EEX1"
#define BUSTER_WF_WENC_FIXTURE_VERSION 1u

#define BUSTER_WF_WENC_MAX_LANE_BYTES 16u
#define BUSTER_WF_WENC_MAX_INSN_BYTES 15u
#define BUSTER_WF_WENC_BATCH_WIDTH 16u

#define BUSTER_WF_WENC_RELOC_PC32 2u // R_X86_64_PC32

// Bit packing for WfWideEncInsn.vl_mask
#define BUSTER_WF_WENC_VL_MASK UINT8_C(0x03)
#define BUSTER_WF_WENC_KMASK_SHIFT 2u
#define BUSTER_WF_WENC_KMASK_MASK UINT8_C(0x1C)
#define BUSTER_WF_WENC_F_ZEROING UINT8_C(0x20)
#define BUSTER_WF_WENC_F_BROADCAST UINT8_C(0x40)
#define BUSTER_WF_WENC_F_FORCE_DISP32 UINT8_C(0x80)

// Bit packing for WfWideEncInsn.mode_scale
#define BUSTER_WF_WENC_ADDR_MASK UINT8_C(0x07)
#define BUSTER_WF_WENC_SCALE_SHIFT 3u
#define BUSTER_WF_WENC_SCALE_MASK UINT8_C(0x18)
#define BUSTER_WF_WENC_F_RELOC UINT8_C(0x20)

typedef enum WfWideEncVl
{
    WF_WENC_VL_128 = 0,
    WF_WENC_VL_256 = 1,
    WF_WENC_VL_512 = 2,
} WfWideEncVl;

typedef enum WfWideEncAddrMode
{
    WF_WENC_ADDR_REG = 0,
    WF_WENC_ADDR_BASE = 1,
    WF_WENC_ADDR_BASE_INDEX = 2,
    WF_WENC_ADDR_INDEX_DISP32 = 3,
    WF_WENC_ADDR_ABS32 = 4,
    WF_WENC_ADDR_RIP = 5,
} WfWideEncAddrMode;

// Compact <=64 opcode space so every hot-loop lookup table fits in one 64-byte ZMM register (1-uop VPERMB).
typedef enum WfWideEncOp
{
    WF_WENC_NOP = 0,
    WF_WENC_RET = 1,

    // #5287 EVEX unaligned vector loads & stores (FVM: N = 16/32/64)
    WF_WENC_VMOVDQU8_LOAD = 2,
    WF_WENC_VMOVDQU8_STORE = 3,
    WF_WENC_VMOVDQU16_LOAD = 4,
    WF_WENC_VMOVDQU16_STORE = 5,
    WF_WENC_VMOVDQU32_LOAD = 6,
    WF_WENC_VMOVDQU32_STORE = 7,
    WF_WENC_VMOVDQU64_LOAD = 8,
    WF_WENC_VMOVDQU64_STORE = 9,

    // #5287 EVEX bitwise XOR (FV: N = 16/32/64, broadcast N = 4/8)
    WF_WENC_VPXORD = 10,
    WF_WENC_VPXORQ = 11,

    // #5525 T1 (#4967) EVEX FMA (FV: N = 16/32/64, broadcast N = 4/8)
    WF_WENC_VFMADD231PS = 12,
    WF_WENC_VFMADD231PD = 13,

    // #5525 T2 (#4968) EVEX register & memory compress (T1S: N = 1 / 4 / 8)
    WF_WENC_VPCOMPRESSB = 14,
    WF_WENC_VPCOMPRESSD = 15,
    WF_WENC_VPCOMPRESSQ = 16,

    // #5525 T3 (#4969) EVEX vector compares into opmask k0..k7 (merge-mask only, no {z})
    WF_WENC_VPCMPEQB = 17,
    WF_WENC_VPCMPEQD = 18,
    WF_WENC_VPCMPEQQ = 19,

    // #5525 T4 (#4970) EVEX byte shuffle & permute (FVM: N = 16/32/64)
    WF_WENC_VPSHUFB = 20,
    WF_WENC_VPERMB = 21,

    // #5525 T5 (#4971) EVEX carry-less multiply (FVM: N = 16/32/64, imm8, unmasked)
    WF_WENC_VPCLMULQDQ = 22,

    // #5525 T3 VEX vpmovmskb & kmovb/w/d/q (VEX2/VEX3 canonical shortest, N = 1)
    WF_WENC_VPMOVMSKB = 23,
    WF_WENC_KMOVB_LOAD = 24,
    WF_WENC_KMOVB_STORE = 25,
    WF_WENC_KMOVB_FROM_GPR = 26,
    WF_WENC_KMOVB_TO_GPR = 27,
    WF_WENC_KMOVW_LOAD = 28,
    WF_WENC_KMOVW_STORE = 29,
    WF_WENC_KMOVW_FROM_GPR = 30,
    WF_WENC_KMOVW_TO_GPR = 31,
    WF_WENC_KMOVD_LOAD = 32,
    WF_WENC_KMOVD_STORE = 33,
    WF_WENC_KMOVD_FROM_GPR = 34,
    WF_WENC_KMOVD_TO_GPR = 35,
    WF_WENC_KMOVQ_LOAD = 36,
    WF_WENC_KMOVQ_STORE = 37,
    WF_WENC_KMOVQ_FROM_GPR = 38,
    WF_WENC_KMOVQ_TO_GPR = 39,

    // #5525 BMI1 / BMI2 scalar idioms (VEX3, N = 1)
    WF_WENC_SHLX32 = 40,
    WF_WENC_SHLX64 = 41,
    WF_WENC_SHRX32 = 42,
    WF_WENC_SHRX64 = 43,
    WF_WENC_SARX32 = 44,
    WF_WENC_SARX64 = 45,
    WF_WENC_ANDN32 = 46,
    WF_WENC_ANDN64 = 47,
    WF_WENC_BLSR32 = 48,
    WF_WENC_BLSR64 = 49,
    WF_WENC_BLSI32 = 50,
    WF_WENC_BLSI64 = 51,

    // #5525 feature-gated legacy pclmulqdq, bit-count idioms & #5287 SSE2 baseline (N = 1)
    WF_WENC_PCLMULQDQ = 52,
    WF_WENC_TZCNT32 = 53,
    WF_WENC_TZCNT64 = 54,
    WF_WENC_LZCNT32 = 55,
    WF_WENC_LZCNT64 = 56,
    WF_WENC_POPCNT32 = 57,
    WF_WENC_POPCNT64 = 58,
    WF_WENC_MOVUPS_LOAD = 59,
    WF_WENC_MOVUPS_STORE = 60,
    WF_WENC_XORPS = 61,

    WF_WENC_OP_COUNT = 62,
} WfWideEncOp;

_Static_assert(WF_WENC_OP_COUNT <= 64u, "WfWideEncOp must fit in one 64-byte VPERMB table");

typedef struct WfWideEncInsn WfWideEncInsn;
struct WfWideEncInsn
{
    uint8_t op;
    uint8_t vl_mask;
    uint8_t mode_scale;
    uint8_t dst_or_reg;
    uint8_t vvvv;
    uint8_t base_or_rm;
    uint8_t index;
    uint8_t imm8;
    int32_t disp;
    uint32_t sym_idx;
};
_Static_assert(sizeof(WfWideEncInsn) == 16u, "WfWideEncInsn must be 16 bytes");

typedef struct WfWideEncReloc WfWideEncReloc;
struct WfWideEncReloc
{
    uint32_t offset;
    uint32_t sym_idx;
    uint32_t type;
    uint32_t reserved;
    int64_t addend;
};
_Static_assert(sizeof(WfWideEncReloc) == 24u, "WfWideEncReloc must be 24 bytes");

typedef enum WfWideEncStatus
{
    WF_WENC_OK = 0,
    WF_WENC_ERR_NULL_ARG = 1,
    WF_WENC_ERR_BAD_OP = 2,
    WF_WENC_ERR_BAD_VL = 3,
    WF_WENC_ERR_BAD_ADDR_MODE = 4,
    WF_WENC_ERR_ISA_GATED = 5,
    WF_WENC_ERR_REG_RANGE = 6,
    WF_WENC_ERR_SIB_INDEX_RSP = 7,
    WF_WENC_ERR_MASK_UNSUPPORTED = 8,
    WF_WENC_ERR_ZERO_MASK_K0 = 9,
    WF_WENC_ERR_ZERO_MASK_MEM = 10,
    WF_WENC_ERR_ZERO_MASK_DEST = 11,
    WF_WENC_ERR_BAD_BROADCAST = 12,
    WF_WENC_ERR_BAD_RELOC = 13,
    WF_WENC_ERR_OUT_CAP = 14,
    WF_WENC_ERR_RELOC_CAP = 15,
} WfWideEncStatus;

typedef struct WfWideEncStats WfWideEncStats;
struct WfWideEncStats
{
    uint32_t total_insns;
    uint32_t encoded_bytes;
    uint32_t wide_gt8_insns;
    uint32_t evex_disp0_hits;
    uint32_t evex_disp8_hits;
    uint32_t evex_disp32_insns;
    uint32_t sib_insns;
    uint32_t rip_relocs;
    uint32_t lane_overflows;
};

typedef struct WfWideEncResult WfWideEncResult;
struct WfWideEncResult
{
    WfWideEncStatus status;
    uint32_t fail_index;
    uint32_t bytes_written;
    uint32_t relocs_written;
    WfWideEncStats stats;
    const char* message;
};

typedef struct WfWideEncSym WfWideEncSym;
struct WfWideEncSym
{
    const char* name;
    uint32_t text_off;
    uint32_t size;
    bool is_defined;
};

typedef struct WfWideEncFixtureHdr WfWideEncFixtureHdr;
struct WfWideEncFixtureHdr
{
    uint32_t magic0;
    uint32_t magic1;
    uint32_t version;
    uint32_t crc32c;
    uint64_t isa_mask;
    uint32_t insn_count;
    uint32_t sym_count;
    uint32_t str_bytes;
    uint32_t reserved;
};
_Static_assert(sizeof(WfWideEncFixtureHdr) == 40u, "WfWideEncFixtureHdr must be 40 bytes");

static inline uint8_t wf_wenc_pack_vl_mask(uint8_t vl, uint8_t kmask, bool zeroing, bool broadcast, bool force_disp32)
{
    const uint8_t b_vl = (uint8_t)(vl & BUSTER_WF_WENC_VL_MASK);
    const uint8_t b_km = (uint8_t)((kmask & 7u) << BUSTER_WF_WENC_KMASK_SHIFT);
    const uint8_t b_z = zeroing ? BUSTER_WF_WENC_F_ZEROING : 0u;
    const uint8_t b_b = broadcast ? BUSTER_WF_WENC_F_BROADCAST : 0u;
    const uint8_t b_d32 = force_disp32 ? BUSTER_WF_WENC_F_FORCE_DISP32 : 0u;
    return (uint8_t)(b_vl | b_km | b_z | b_b | b_d32);
}

static inline uint8_t wf_wenc_pack_mode_scale(uint8_t addr_mode, uint8_t scale_shift, bool has_reloc)
{
    const uint8_t b_m = (uint8_t)(addr_mode & BUSTER_WF_WENC_ADDR_MASK);
    const uint8_t b_s = (uint8_t)((scale_shift & 3u) << BUSTER_WF_WENC_SCALE_SHIFT);
    const uint8_t b_r = has_reloc ? BUSTER_WF_WENC_F_RELOC : 0u;
    return (uint8_t)(b_m | b_s | b_r);
}

static uint64_t wf_wide_enc_required_isa(const WfWideEncInsn* insn);
static WfWideEncResult wf_wide_enc_encode_batch(
    const WfWideEncInsn* insns, uint32_t count, uint64_t isa_mask, uint8_t* out_buf, uint32_t out_cap,
    WfWideEncReloc* relocs, uint32_t reloc_cap);
static bool wf_wide_enc_write_elf(
    const char* path, const uint8_t* text, uint32_t text_len, const WfWideEncReloc* relocs, uint32_t reloc_count,
    const WfWideEncSym* syms, uint32_t sym_count);
static bool wf_wide_enc_emit_asm(
    const char* path, const WfWideEncInsn* insns, uint32_t count, const WfWideEncSym* syms, uint32_t sym_count,
    const uint32_t* func_starts, uint32_t func_count);
static uint32_t wf_wide_enc_crc32c(const uint8_t* data, size_t len);
static bool wf_wide_enc_fixture_write(
    const char* path, uint64_t isa_mask, const WfWideEncInsn* insns, uint32_t count, const char* const* sym_names,
    uint32_t sym_count);
static bool wf_wide_enc_fixture_read(
    const char* path, uint64_t* out_isa_mask, WfWideEncInsn** out_insns, uint32_t* out_count, char*** out_sym_names,
    uint32_t* out_sym_count);
