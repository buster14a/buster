// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Wavefront optimizing path wide-EVEX 16B-lane displacement encoder parity fixture suite (#5525, #5287):
//   - Exercises the 16-wide AVX-512 16B-lane encoder (c_wavefront_opt_enc_wide.c) across:
//       1. #5287 EVEX vmovdqu{8,16,32,64} & vpxor{d,q} displacement boundaries on zmm16..31 / ymm16..31 / xmm16..31
//          and {1toN} broadcasts (disp0, exact disp8*N hits, unaligned/out-of-range 10B-12B disp32, forced {disp32}).
//       2. All 16 GPR bases (rax..r15), rbp/r13 disp0->disp8, rsp/r12 mandatory SIB 0x24, scaled SIB, index-only,
//          abs32, and RIP-relative R_X86_64_PC32 relocations (including imm8 -5 addend).
//       3. #5525 Part 3 T1-T5 & vectorizer instructions: vfmadd231{ps,pd}, vpcompress{b,d,q} (T1S N=1/4/8!),
//          vpcmpeq{b,d,q}, vpmovmskb, kmov{b,w,d,q}, vpshufb, vpermb, vpclmulqdq, pclmulqdq, BMI1/BMI2, SSE2.
//       4. Independent external oracle parity via Clang/LLVM MC (.text byte-exact + Elf64_Rela exact),
//          llvm-objdump -d -r decoded equivalence, llvm-readobj -r check, and 5 failing-control mutation tests.
//       5. Real AVX-512 silicon execution of wide-displacement EVEX kernels (W^X mmap).
//       6. Tail lengths 0..33, partition invariance, mprotect(PROT_NONE) guard-page input/output bounds,
//          exact capacity checks, and deterministic WFEVEX1 + CRC32C fixture roundtrip / corruption checks.
//       7. Negative ISA feature-gating (BUSTER_WF_ISA_MASK_*) and encoding-legality rejection checks.
#define _GNU_SOURCE

#include <elf.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <buster/compiler/c_wavefront_opt_enc_wide.c>

#define BUSTER_WF_WENC_TEST_MAX_INSNS 4096u
#define BUSTER_WF_WENC_TEST_MAX_BYTES (BUSTER_WF_WENC_TEST_MAX_INSNS * 16u)
#define BUSTER_WF_WENC_TEST_MAX_RELOCS 512u
#define BUSTER_WF_WENC_TEST_MAX_SYMS 32u

typedef struct WfWencFixtureBuf WfWencFixtureBuf;
struct WfWencFixtureBuf
{
    WfWideEncInsn insns[BUSTER_WF_WENC_TEST_MAX_INSNS];
    uint32_t count;
    WfWideEncSym syms[BUSTER_WF_WENC_TEST_MAX_SYMS];
    uint32_t sym_count;
    uint32_t func_starts[BUSTER_WF_WENC_TEST_MAX_SYMS];
    uint32_t func_count;
    bool overflowed;
};

typedef struct WfWencElfView WfWencElfView;
struct WfWencElfView
{
    uint8_t* raw;
    size_t raw_len;
    const uint8_t* text;
    uint32_t text_len;
    const Elf64_Rela* relas;
    uint32_t rela_count;
    const Elf64_Sym* syms;
    uint32_t sym_count;
    const char* strtab;
    uint32_t strtab_len;
};

static void wf_wt_push(WfWencFixtureBuf* fb, WfWideEncInsn insn)
{
    if (fb->count < BUSTER_WF_WENC_TEST_MAX_INSNS)
    {
        fb->insns[fb->count++] = insn;
    }
    else
    {
        fb->overflowed = true;
    }
}

static uint32_t wf_wt_add_sym(WfWencFixtureBuf* fb, const char* name, bool is_defined)
{
    uint32_t idx = 0u;
    if (fb->sym_count < BUSTER_WF_WENC_TEST_MAX_SYMS)
    {
        idx = fb->sym_count++;
        fb->syms[idx] = (WfWideEncSym){
            .name = name,
            .text_off = 0u,
            .size = 0u,
            .is_defined = is_defined,
        };
        if (is_defined)
        {
            fb->func_starts[fb->func_count++] = fb->count;
        }
    }
    else
    {
        fb->overflowed = true;
    }
    return idx;
}

static WfWideEncInsn wf_wt_make_reg(
    uint8_t op, uint8_t vl, uint8_t kmask, bool zeroing, uint8_t dst, uint8_t vvvv, uint8_t rm, uint8_t imm8)
{
    return (WfWideEncInsn){
        .op = op,
        .vl_mask = wf_wenc_pack_vl_mask(vl, kmask, zeroing, false, false),
        .mode_scale = wf_wenc_pack_mode_scale(WF_WENC_ADDR_REG, 0u, false),
        .dst_or_reg = dst,
        .vvvv = vvvv,
        .base_or_rm = rm,
        .index = 0u,
        .imm8 = imm8,
        .disp = 0,
        .sym_idx = 0u,
    };
}

static WfWideEncInsn wf_wt_make_base(
    uint8_t op, uint8_t vl, uint8_t kmask, bool zeroing, bool bcast, bool force_d32, uint8_t dst, uint8_t vvvv,
    uint8_t base, int32_t disp, uint8_t imm8)
{
    return (WfWideEncInsn){
        .op = op,
        .vl_mask = wf_wenc_pack_vl_mask(vl, kmask, zeroing, bcast, force_d32),
        .mode_scale = wf_wenc_pack_mode_scale(WF_WENC_ADDR_BASE, 0u, false),
        .dst_or_reg = dst,
        .vvvv = vvvv,
        .base_or_rm = base,
        .index = 0u,
        .imm8 = imm8,
        .disp = disp,
        .sym_idx = 0u,
    };
}

static WfWideEncInsn wf_wt_make_sib(
    uint8_t op, uint8_t vl, uint8_t kmask, bool zeroing, bool bcast, bool force_d32, uint8_t dst, uint8_t vvvv,
    uint8_t base, uint8_t index, uint8_t scale_shift, int32_t disp, uint8_t imm8)
{
    return (WfWideEncInsn){
        .op = op,
        .vl_mask = wf_wenc_pack_vl_mask(vl, kmask, zeroing, bcast, force_d32),
        .mode_scale = wf_wenc_pack_mode_scale(WF_WENC_ADDR_BASE_INDEX, scale_shift, false),
        .dst_or_reg = dst,
        .vvvv = vvvv,
        .base_or_rm = base,
        .index = index,
        .imm8 = imm8,
        .disp = disp,
        .sym_idx = 0u,
    };
}

static WfWideEncInsn wf_wt_make_rip(
    uint8_t op, uint8_t vl, uint8_t kmask, bool zeroing, bool bcast, uint8_t dst, uint8_t vvvv, bool has_reloc,
    uint32_t sym_idx, int32_t disp, uint8_t imm8)
{
    return (WfWideEncInsn){
        .op = op,
        .vl_mask = wf_wenc_pack_vl_mask(vl, kmask, zeroing, bcast, false),
        .mode_scale = wf_wenc_pack_mode_scale(WF_WENC_ADDR_RIP, 0u, has_reloc),
        .dst_or_reg = dst,
        .vvvv = vvvv,
        .base_or_rm = 0u,
        .index = 0u,
        .imm8 = imm8,
        .disp = disp,
        .sym_idx = sym_idx,
    };
}

// ---------------------------------------------------------------------------
// Corpus Builder: Part 3 Frozen Wide-EVEX / Displacement / T1-T5 / BMI Fixture
// ---------------------------------------------------------------------------

static void wf_wt_build_full_corpus(WfWencFixtureBuf* fb)
{
    memset(fb, 0, sizeof(*fb));

    // Defined function symbol at index 0; external relocation target symbols follow.
    (void)wf_wt_add_sym(fb, "wf_wide_evex_parity_corpus", true);
    const uint32_t sym_ext_data = wf_wt_add_sym(fb, "wf_ext_vec_const", false);
    const uint32_t sym_ext_crc = wf_wt_add_sym(fb, "wf_ext_crc_poly", false);

    // Group 1: #5287 EVEX vmovdqu64 & vpxorq displacement boundaries across zmm16 (N=64), ymm16 (N=32), xmm16 (N=16).
    for (uint8_t vl = 0u; vl < 3u; vl += 1u)
    {
        const int32_t n = (int32_t)(16u << vl);
        const int32_t disps[18] = {
            -129 * n,
            -128 * n,
            -n - 1,
            -n,
            -n + 1,
            -(n / 2),
            -1,
            0,
            1,
            n / 2,
            n - 1,
            n,
            n + 1,
            127 * n,
            128 * n,
            129 * n,
            0x00010000 + n,
            -(0x00010000 + n),
        };
        for (uint32_t di = 0u; di < 18u; di += 1u)
        {
            const uint8_t reg = (uint8_t)(16u + (di & 15u));
            const uint8_t vreg = (uint8_t)(16u + ((di + 3u) & 15u));
            wf_wt_push(fb, wf_wt_make_base(WF_WENC_VMOVDQU64_LOAD, vl, 0u, false, false, false, reg, 0u, 0u, disps[di], 0u));
            wf_wt_push(fb, wf_wt_make_base(WF_WENC_VMOVDQU64_STORE, vl, (uint8_t)((di & 7u)), false, false, false, reg, 0u,
                                           5u, disps[di], 0u));
            wf_wt_push(fb, wf_wt_make_base(WF_WENC_VPXORQ, vl, (uint8_t)(1u + (di % 7u)), (di & 1u) != 0u, false, false,
                                           reg, vreg, 7u, disps[di], 0u));
        }
        // Extreme INT32_MIN / INT32_MAX + forced {disp32} on disp0 / disp8*N / rbp.
        wf_wt_push(fb, wf_wt_make_base(WF_WENC_VMOVDQU64_LOAD, vl, 0u, false, false, false, 16u, 0u, 0u, INT32_MIN, 0u));
        wf_wt_push(fb, wf_wt_make_base(WF_WENC_VMOVDQU64_LOAD, vl, 0u, false, false, false, 31u, 0u, 15u, INT32_MAX, 0u));
        wf_wt_push(fb, wf_wt_make_base(WF_WENC_VMOVDQU64_LOAD, vl, 0u, false, false, true, 16u, 0u, 0u, 0, 0u));
        wf_wt_push(fb, wf_wt_make_base(WF_WENC_VMOVDQU64_LOAD, vl, 0u, false, false, true, 17u, 0u, 0u, n, 0u));
        wf_wt_push(fb, wf_wt_make_base(WF_WENC_VMOVDQU64_LOAD, vl, 0u, false, false, true, 18u, 0u, 5u, 0, 0u));

        // Reg-reg vpxorq & vmovdqu64 covering both low (0..15) and high (16..31) EVEX register banks.
        wf_wt_push(fb, wf_wt_make_reg(WF_WENC_VPXORQ, vl, 0u, false, 16u, 16u, 16u, 0u));
        wf_wt_push(fb, wf_wt_make_reg(WF_WENC_VPXORQ, vl, 3u, true, 31u, 0u, 15u, 0u));
        wf_wt_push(fb, wf_wt_make_reg(WF_WENC_VPXORD, vl, 5u, false, 0u, 31u, 16u, 0u));
        wf_wt_push(fb, wf_wt_make_reg(WF_WENC_VMOVDQU64_LOAD, vl, 2u, true, 16u, 0u, 17u, 0u));
        wf_wt_push(fb, wf_wt_make_reg(WF_WENC_VMOVDQU64_LOAD, vl, 0u, false, 31u, 0u, 0u, 0u));
        wf_wt_push(fb, wf_wt_make_reg(WF_WENC_VMOVDQU64_LOAD, vl, 0u, false, 0u, 0u, 31u, 0u));

        // vmovdqu8 / vmovdqu16 / vmovdqu32 loads & stores at disp8*N and disp32.
        wf_wt_push(fb, wf_wt_make_base(WF_WENC_VMOVDQU8_LOAD, vl, 1u, true, false, false, 16u, 0u, 0u, n, 0u));
        wf_wt_push(fb, wf_wt_make_base(WF_WENC_VMOVDQU8_STORE, vl, 1u, false, false, false, 16u, 0u, 0u, 128 * n, 0u));
        wf_wt_push(fb, wf_wt_make_base(WF_WENC_VMOVDQU16_LOAD, vl, 4u, true, false, false, 20u, 0u, 6u, 127 * n, 0u));
        wf_wt_push(fb, wf_wt_make_base(WF_WENC_VMOVDQU16_STORE, vl, 4u, false, false, false, 20u, 0u, 6u, -129 * n, 0u));
        wf_wt_push(fb, wf_wt_make_base(WF_WENC_VMOVDQU32_LOAD, vl, 7u, true, false, false, 24u, 0u, 12u, n, 0u));
        wf_wt_push(fb, wf_wt_make_base(WF_WENC_VMOVDQU32_STORE, vl, 7u, false, false, false, 24u, 0u, 12u, 128 * n, 0u));
    }

    // Group 1b: EVEX broadcast {1toN} compressed disp8*4 (vpxord) and disp8*8 (vpxorq) boundaries.
    {
        const int32_t d4[8] = { -516, -512, -2, 0, 2, 4, 508, 512 };
        const int32_t d8[8] = { -1032, -1024, -4, 0, 4, 8, 1016, 1024 };
        for (uint8_t vl = 0u; vl < 3u; vl += 1u)
        {
            for (uint32_t i = 0u; i < 8u; i += 1u)
            {
                wf_wt_push(fb, wf_wt_make_base(WF_WENC_VPXORD, vl, 2u, (i & 1u) != 0u, true, false, 17u, 16u, 5u, d4[i], 0u));
                wf_wt_push(fb, wf_wt_make_base(WF_WENC_VPXORQ, vl, 3u, (i & 1u) == 0u, true, false, 18u, 17u, 13u, d8[i], 0u));
            }
        }
    }

    // Group 2: All 16 GPR bases, rbp/r13 disp0, rsp/r12 SIB 0x24, scaled SIB, index-only, abs32, RIP relocs.
    for (uint8_t g = 0u; g < 16u; g += 1u)
    {
        wf_wt_push(fb, wf_wt_make_base(WF_WENC_VMOVDQU64_LOAD, WF_WENC_VL_512, 0u, false, false, false, (uint8_t)(16u + g),
                                       0u, g, 0, 0u));
        wf_wt_push(fb, wf_wt_make_base(WF_WENC_VMOVDQU64_LOAD, WF_WENC_VL_512, 0u, false, false, false, (uint8_t)(16u + g),
                                       0u, g, 64, 0u));
        wf_wt_push(fb, wf_wt_make_base(WF_WENC_VMOVDQU64_LOAD, WF_WENC_VL_512, 0u, false, false, false, (uint8_t)(16u + g),
                                       0u, g, 8192, 0u));
    }
    {
        static const uint8_t sib_bases[7] = { 0u, 4u, 5u, 8u, 12u, 13u, 15u };
        static const uint8_t sib_idxs[7] = { 0u, 1u, 5u, 8u, 12u, 13u, 15u };
        for (uint32_t bi = 0u; bi < 7u; bi += 1u)
        {
            const uint8_t b = sib_bases[bi];
            const uint8_t idx = sib_idxs[bi];
            const uint8_t sc = (uint8_t)(bi & 3u);
            wf_wt_push(fb, wf_wt_make_sib(WF_WENC_VMOVDQU64_LOAD, WF_WENC_VL_512, 0u, false, false, false, 16u, 0u, b, idx,
                                          sc, 0, 0u));
            wf_wt_push(fb, wf_wt_make_sib(WF_WENC_VMOVDQU64_LOAD, WF_WENC_VL_512, 1u, true, false, false, 17u, 0u, b, idx,
                                          sc, 64, 0u));
            wf_wt_push(fb, wf_wt_make_sib(WF_WENC_VMOVDQU64_LOAD, WF_WENC_VL_512, 0u, false, false, false, 18u, 0u, b, idx,
                                          sc, 8192, 0u));
            wf_wt_push(fb, wf_wt_make_sib(WF_WENC_VMOVDQU64_STORE, WF_WENC_VL_512, 2u, false, false, true, 19u, 0u, b, idx,
                                          sc, 0, 0u));
        }
    }
    // Index-only [index*scale + disp32] and ABS32 [disp32].
    wf_wt_push(fb, (WfWideEncInsn){
        .op = WF_WENC_VMOVDQU64_LOAD,
        .vl_mask = wf_wenc_pack_vl_mask(WF_WENC_VL_512, 0u, false, false, false),
        .mode_scale = wf_wenc_pack_mode_scale(WF_WENC_ADDR_INDEX_DISP32, 3u, false),
        .dst_or_reg = 16u,
        .vvvv = 0u,
        .base_or_rm = 0u,
        .index = 15u,
        .imm8 = 0u,
        .disp = 0x1234,
        .sym_idx = 0u,
    });
    wf_wt_push(fb, (WfWideEncInsn){
        .op = WF_WENC_VMOVDQU64_LOAD,
        .vl_mask = wf_wenc_pack_vl_mask(WF_WENC_VL_512, 0u, false, false, false),
        .mode_scale = wf_wenc_pack_mode_scale(WF_WENC_ADDR_INDEX_DISP32, 2u, false),
        .dst_or_reg = 17u,
        .vvvv = 0u,
        .base_or_rm = 0u,
        .index = 0u,
        .imm8 = 0u,
        .disp = 0,
        .sym_idx = 0u,
    });
    wf_wt_push(fb, (WfWideEncInsn){
        .op = WF_WENC_VMOVDQU64_LOAD,
        .vl_mask = wf_wenc_pack_vl_mask(WF_WENC_VL_512, 0u, false, false, false),
        .mode_scale = wf_wenc_pack_mode_scale(WF_WENC_ADDR_ABS32, 0u, false),
        .dst_or_reg = 18u,
        .vvvv = 0u,
        .base_or_rm = 0u,
        .index = 0u,
        .imm8 = 0u,
        .disp = 0x12345678,
        .sym_idx = 0u,
    });
    wf_wt_push(fb, (WfWideEncInsn){
        .op = WF_WENC_VMOVDQU64_LOAD,
        .vl_mask = wf_wenc_pack_vl_mask(WF_WENC_VL_512, 0u, false, false, false),
        .mode_scale = wf_wenc_pack_mode_scale(WF_WENC_ADDR_ABS32, 0u, false),
        .dst_or_reg = 19u,
        .vvvv = 0u,
        .base_or_rm = 0u,
        .index = 0u,
        .imm8 = 0u,
        .disp = -16,
        .sym_idx = 0u,
    });
    // RIP-relative (raw disp32 + symbolic R_X86_64_PC32 with -4, imm8 -5, and INT32_MIN/INT32_MAX signed 64-bit addends).
    wf_wt_push(fb, wf_wt_make_rip(WF_WENC_VMOVDQU64_LOAD, WF_WENC_VL_512, 0u, false, false, 16u, 0u, false, 0u, -16, 0u));
    wf_wt_push(fb, wf_wt_make_rip(WF_WENC_VMOVDQU64_LOAD, WF_WENC_VL_512, 0u, false, false, 16u, 0u, true, sym_ext_data, 0, 0u));
    wf_wt_push(fb, wf_wt_make_rip(WF_WENC_VMOVDQU64_LOAD, WF_WENC_VL_256, 3u, true, false, 17u, 0u, true, sym_ext_data, 64, 0u));
    wf_wt_push(fb, wf_wt_make_rip(WF_WENC_VPCLMULQDQ, WF_WENC_VL_512, 0u, false, false, 23u, 22u, true, sym_ext_crc, 0, 0x11u));
    wf_wt_push(fb, wf_wt_make_rip(WF_WENC_VPCLMULQDQ, WF_WENC_VL_512, 0u, false, false, 24u, 22u, true, sym_ext_crc, 128, 0x10u));
    wf_wt_push(fb, wf_wt_make_rip(WF_WENC_VPCLMULQDQ, WF_WENC_VL_128, 0u, false, false, 2u, 1u, true, sym_ext_crc, -32, 0x01u));
    wf_wt_push(fb, wf_wt_make_rip(WF_WENC_PCLMULQDQ, WF_WENC_VL_128, 0u, false, false, 9u, 0u, true, sym_ext_crc, 16, 0x11u));
    // Signed 32-bit displacement boundary cases whose biased ELF64 RELA addend falls outside int32_t (-0x80000004/-0x80000005/-0x80000001).
    wf_wt_push(fb, wf_wt_make_rip(WF_WENC_MOVUPS_LOAD, WF_WENC_VL_128, 0u, false, false, 0u, 0u, true, sym_ext_data, INT32_MIN, 0u));
    wf_wt_push(fb, wf_wt_make_rip(WF_WENC_VMOVDQU64_LOAD, WF_WENC_VL_512, 0u, false, false, 16u, 0u, true, sym_ext_data, INT32_MIN, 0u));
    wf_wt_push(fb, wf_wt_make_rip(WF_WENC_VMOVDQU64_LOAD, WF_WENC_VL_512, 0u, false, false, 17u, 0u, true, sym_ext_data, INT32_MIN + 3, 0u));
    wf_wt_push(fb, wf_wt_make_rip(WF_WENC_VMOVDQU64_LOAD, WF_WENC_VL_512, 0u, false, false, 18u, 0u, true, sym_ext_data, INT32_MIN + 4, 0u));
    wf_wt_push(fb, wf_wt_make_rip(WF_WENC_VPCLMULQDQ, WF_WENC_VL_512, 0u, false, false, 23u, 22u, true, sym_ext_crc, INT32_MIN, 0x11u));
    wf_wt_push(fb, wf_wt_make_rip(WF_WENC_VPCLMULQDQ, WF_WENC_VL_512, 0u, false, false, 24u, 22u, true, sym_ext_crc, INT32_MIN + 4, 0x10u));
    wf_wt_push(fb, wf_wt_make_rip(WF_WENC_PCLMULQDQ, WF_WENC_VL_128, 0u, false, false, 9u, 0u, true, sym_ext_crc, INT32_MIN, 0x01u));
    wf_wt_push(fb, wf_wt_make_rip(WF_WENC_VMOVDQU64_LOAD, WF_WENC_VL_512, 0u, false, false, 19u, 0u, true, sym_ext_data, INT32_MAX, 0u));

    // Group 3a: T1 (#4967) vfmadd231ps / vfmadd231pd (low & high regs, VL=128/256/512, disp8*N, disp32, {1toN}, k1..k7, {z}).
    for (uint8_t vl = 0u; vl < 3u; vl += 1u)
    {
        const int32_t n = (int32_t)(16u << vl);
        wf_wt_push(fb, wf_wt_make_reg(WF_WENC_VFMADD231PD, vl, 0u, false, 2u, 1u, 3u, 0u));
        wf_wt_push(fb, wf_wt_make_reg(WF_WENC_VFMADD231PD, vl, 4u, true, 21u, 20u, 31u, 0u));
        wf_wt_push(fb, wf_wt_make_base(WF_WENC_VFMADD231PD, vl, 0u, false, false, false, 2u, 1u, 6u, n, 0u));
        wf_wt_push(fb, wf_wt_make_base(WF_WENC_VFMADD231PD, vl, 4u, true, false, false, 21u, 20u, 6u, 127 * n, 0u));
        wf_wt_push(fb, wf_wt_make_base(WF_WENC_VFMADD231PD, vl, 0u, false, false, false, 21u, 20u, 6u, 128 * n, 0u));
        wf_wt_push(fb, wf_wt_make_base(WF_WENC_VFMADD231PD, vl, 5u, false, true, false, 21u, 20u, 6u, 1016, 0u));
        wf_wt_push(fb, wf_wt_make_base(WF_WENC_VFMADD231PD, vl, 5u, false, true, false, 21u, 20u, 6u, 1024, 0u));
        wf_wt_push(fb, wf_wt_make_base(WF_WENC_VFMADD231PD, vl, 0u, false, false, true, 2u, 1u, 6u, 0, 0u));

        wf_wt_push(fb, wf_wt_make_reg(WF_WENC_VFMADD231PS, vl, 0u, false, 3u, 2u, 1u, 0u));
        wf_wt_push(fb, wf_wt_make_reg(WF_WENC_VFMADD231PS, vl, 6u, true, 22u, 21u, 30u, 0u));
        wf_wt_push(fb, wf_wt_make_base(WF_WENC_VFMADD231PS, vl, 6u, true, true, false, 22u, 21u, 6u, -512, 0u));
        wf_wt_push(fb, wf_wt_make_base(WF_WENC_VFMADD231PS, vl, 6u, false, true, false, 22u, 21u, 6u, -516, 0u));
        wf_wt_push(fb, wf_wt_make_base(WF_WENC_VFMADD231PS, vl, 0u, false, true, false, 22u, 21u, 6u, 508, 0u));
        wf_wt_push(fb, wf_wt_make_base(WF_WENC_VFMADD231PS, vl, 0u, false, true, false, 22u, 21u, 6u, 512, 0u));
    }

    // Group 3b: T2 (#4968) vpcompressb (T1S N=1!), vpcompressd (T1S N=4!), vpcompressq (T1S N=8!) reg & mem.
    {
        const int32_t cb[6] = { -129, -128, 0, 1, 127, 128 };
        const int32_t cd[7] = { -516, -512, -2, 0, 4, 508, 512 };
        const int32_t cq[7] = { -1032, -1024, -4, 0, 8, 1016, 1024 };
        for (uint8_t vl = 0u; vl < 3u; vl += 1u)
        {
            wf_wt_push(fb, wf_wt_make_reg(WF_WENC_VPCOMPRESSB, vl, 0u, false, 16u, 0u, 17u, 0u));
            wf_wt_push(fb, wf_wt_make_reg(WF_WENC_VPCOMPRESSB, vl, 1u, true, 16u, 0u, 31u, 0u));
            wf_wt_push(fb, wf_wt_make_reg(WF_WENC_VPCOMPRESSD, vl, 0u, false, 17u, 0u, 18u, 0u));
            wf_wt_push(fb, wf_wt_make_reg(WF_WENC_VPCOMPRESSD, vl, 2u, true, 17u, 0u, 30u, 0u));
            wf_wt_push(fb, wf_wt_make_reg(WF_WENC_VPCOMPRESSQ, vl, 0u, false, 18u, 0u, 19u, 0u));
            wf_wt_push(fb, wf_wt_make_reg(WF_WENC_VPCOMPRESSQ, vl, 3u, true, 18u, 0u, 29u, 0u));
            for (uint32_t i = 0u; i < 6u; i += 1u)
            {
                wf_wt_push(fb, wf_wt_make_base(WF_WENC_VPCOMPRESSB, vl, (uint8_t)(1u + (i % 7u)), false, false, false, 16u,
                                               0u, 12u, cb[i], 0u));
            }
            for (uint32_t i = 0u; i < 7u; i += 1u)
            {
                wf_wt_push(fb, wf_wt_make_base(WF_WENC_VPCOMPRESSD, vl, (uint8_t)(1u + (i % 7u)), false, false, false, 17u,
                                               0u, 13u, cd[i], 0u));
                wf_wt_push(fb, wf_wt_make_base(WF_WENC_VPCOMPRESSQ, vl, (uint8_t)(1u + (i % 7u)), false, false, false, 18u,
                                               0u, 5u, cq[i], 0u));
            }
        }
    }

    // Group 3c: T3 (#4969) vpcmpeqb/d/q, vpmovmskb, kmovb/w/d/q (all directions & VEX2/VEX3 transitions).
    for (uint8_t vl = 0u; vl < 3u; vl += 1u)
    {
        const int32_t n = (int32_t)(16u << vl);
        wf_wt_push(fb, wf_wt_make_reg(WF_WENC_VPCMPEQB, vl, 0u, false, 5u, 16u, 31u, 0u));
        wf_wt_push(fb, wf_wt_make_base(WF_WENC_VPCMPEQB, vl, 1u, false, false, false, 5u, 16u, 7u, n, 0u));
        wf_wt_push(fb, wf_wt_make_base(WF_WENC_VPCMPEQB, vl, 2u, false, false, false, 0u, 16u, 7u, 128 * n, 0u));
        wf_wt_push(fb, wf_wt_make_reg(WF_WENC_VPCMPEQD, vl, 3u, false, 6u, 16u, 31u, 0u));
        wf_wt_push(fb, wf_wt_make_base(WF_WENC_VPCMPEQD, vl, 0u, false, true, false, 6u, 16u, 7u, 508, 0u));
        wf_wt_push(fb, wf_wt_make_base(WF_WENC_VPCMPEQD, vl, 0u, false, true, false, 6u, 16u, 7u, 512, 0u));
        wf_wt_push(fb, wf_wt_make_reg(WF_WENC_VPCMPEQQ, vl, 4u, false, 7u, 16u, 31u, 0u));
        wf_wt_push(fb, wf_wt_make_base(WF_WENC_VPCMPEQQ, vl, 0u, false, true, false, 7u, 16u, 7u, 1016, 0u));
        wf_wt_push(fb, wf_wt_make_base(WF_WENC_VPCMPEQQ, vl, 0u, false, true, false, 7u, 16u, 7u, 1024, 0u));
    }
    wf_wt_push(fb, wf_wt_make_reg(WF_WENC_VPMOVMSKB, WF_WENC_VL_128, 0u, false, 0u, 0u, 0u, 0u));
    wf_wt_push(fb, wf_wt_make_reg(WF_WENC_VPMOVMSKB, WF_WENC_VL_128, 0u, false, 15u, 0u, 0u, 0u));
    wf_wt_push(fb, wf_wt_make_reg(WF_WENC_VPMOVMSKB, WF_WENC_VL_128, 0u, false, 15u, 0u, 15u, 0u));
    wf_wt_push(fb, wf_wt_make_reg(WF_WENC_VPMOVMSKB, WF_WENC_VL_256, 0u, false, 0u, 0u, 1u, 0u));
    wf_wt_push(fb, wf_wt_make_reg(WF_WENC_VPMOVMSKB, WF_WENC_VL_256, 0u, false, 10u, 0u, 15u, 0u));
    {
        static const uint8_t kmov_ops[4][4] = {
            { WF_WENC_KMOVB_LOAD, WF_WENC_KMOVB_STORE, WF_WENC_KMOVB_FROM_GPR, WF_WENC_KMOVB_TO_GPR },
            { WF_WENC_KMOVW_LOAD, WF_WENC_KMOVW_STORE, WF_WENC_KMOVW_FROM_GPR, WF_WENC_KMOVW_TO_GPR },
            { WF_WENC_KMOVD_LOAD, WF_WENC_KMOVD_STORE, WF_WENC_KMOVD_FROM_GPR, WF_WENC_KMOVD_TO_GPR },
            { WF_WENC_KMOVQ_LOAD, WF_WENC_KMOVQ_STORE, WF_WENC_KMOVQ_FROM_GPR, WF_WENC_KMOVQ_TO_GPR },
        };
        for (uint32_t ki = 0u; ki < 4u; ki += 1u)
        {
            wf_wt_push(fb, wf_wt_make_reg(kmov_ops[ki][0], 0u, 0u, false, 2u, 0u, 1u, 0u));
            wf_wt_push(fb, wf_wt_make_base(kmov_ops[ki][0], 0u, 0u, false, false, false, 1u, 0u, 0u, 0, 0u));
            wf_wt_push(fb, wf_wt_make_base(kmov_ops[ki][0], 0u, 0u, false, false, false, 1u, 0u, 0u, 127, 0u));
            wf_wt_push(fb, wf_wt_make_base(kmov_ops[ki][0], 0u, 0u, false, false, false, 1u, 0u, 12u, 128, 0u));
            wf_wt_push(fb, wf_wt_make_base(kmov_ops[ki][1], 0u, 0u, false, false, false, 3u, 0u, 5u, -129, 0u));
            wf_wt_push(fb, wf_wt_make_reg(kmov_ops[ki][2], 0u, 0u, false, 0u, 0u, 0u, 0u));
            wf_wt_push(fb, wf_wt_make_reg(kmov_ops[ki][2], 0u, 0u, false, 7u, 0u, 15u, 0u));
            wf_wt_push(fb, wf_wt_make_reg(kmov_ops[ki][3], 0u, 0u, false, 0u, 0u, 0u, 0u));
            wf_wt_push(fb, wf_wt_make_reg(kmov_ops[ki][3], 0u, 0u, false, 15u, 0u, 7u, 0u));
        }
    }

    // Group 3d: T4 (#4970) vpshufb & vpermb.
    for (uint8_t vl = 0u; vl < 3u; vl += 1u)
    {
        const int32_t n = (int32_t)(16u << vl);
        wf_wt_push(fb, wf_wt_make_reg(WF_WENC_VPSHUFB, vl, 0u, false, 2u, 1u, 3u, 0u));
        wf_wt_push(fb, wf_wt_make_reg(WF_WENC_VPSHUFB, vl, 1u, true, 19u, 18u, 31u, 0u));
        wf_wt_push(fb, wf_wt_make_base(WF_WENC_VPSHUFB, vl, 1u, true, false, false, 19u, 18u, 2u, n, 0u));
        wf_wt_push(fb, wf_wt_make_base(WF_WENC_VPSHUFB, vl, 0u, false, false, false, 19u, 18u, 2u, 128 * n, 0u));
        wf_wt_push(fb, wf_wt_make_reg(WF_WENC_VPERMB, vl, 2u, true, 20u, 18u, 31u, 0u));
        wf_wt_push(fb, wf_wt_make_base(WF_WENC_VPERMB, vl, 2u, true, false, false, 20u, 18u, 2u, 127 * n, 0u));
        wf_wt_push(fb, wf_wt_make_base(WF_WENC_VPERMB, vl, 0u, false, false, false, 20u, 18u, 2u, 128 * n, 0u));
        wf_wt_push(fb, wf_wt_make_sib(WF_WENC_VPERMB, vl, 7u, true, false, false, 21u, 19u, 12u, 15u, 3u, 128 * n, 0u));
    }

    // Group 3e: T5 (#4971) vpclmulqdq (imm8 0x00/0x01/0x10/0x11, 12B SIB+disp32+imm8!) & legacy pclmulqdq.
    {
        static const uint8_t cl_imms[4] = { 0x00u, 0x01u, 0x10u, 0x11u };
        for (uint8_t vl = 0u; vl < 3u; vl += 1u)
        {
            const int32_t n = (int32_t)(16u << vl);
            wf_wt_push(fb, wf_wt_make_reg(WF_WENC_VPCLMULQDQ, vl, 0u, false, 2u, 1u, 3u, cl_imms[vl]));
            wf_wt_push(fb, wf_wt_make_reg(WF_WENC_VPCLMULQDQ, vl, 0u, false, 23u, 22u, 31u, cl_imms[vl + 1u]));
            wf_wt_push(fb, wf_wt_make_base(WF_WENC_VPCLMULQDQ, vl, 0u, false, false, false, 23u, 22u, 1u, n, 0x11u));
            wf_wt_push(fb, wf_wt_make_base(WF_WENC_VPCLMULQDQ, vl, 0u, false, false, false, 23u, 22u, 1u, 128 * n, 0x10u));
            wf_wt_push(fb, wf_wt_make_sib(WF_WENC_VPCLMULQDQ, vl, 0u, false, false, false, 23u, 22u, 12u, 15u, 3u, 128 * n,
                                          0x11u));
        }
        wf_wt_push(fb, wf_wt_make_reg(WF_WENC_PCLMULQDQ, 0u, 0u, false, 0u, 0u, 1u, 0x00u));
        wf_wt_push(fb, wf_wt_make_reg(WF_WENC_PCLMULQDQ, 0u, 0u, false, 8u, 0u, 15u, 0x11u));
        wf_wt_push(fb, wf_wt_make_base(WF_WENC_PCLMULQDQ, 0u, 0u, false, false, false, 0u, 0u, 0u, 0, 0x01u));
        wf_wt_push(fb, wf_wt_make_base(WF_WENC_PCLMULQDQ, 0u, 0u, false, false, false, 1u, 0u, 1u, 16, 0x10u));
        wf_wt_push(fb, wf_wt_make_sib(WF_WENC_PCLMULQDQ, 0u, 0u, false, false, false, 9u, 0u, 12u, 15u, 3u, 128, 0x11u));
    }

    // Group 3f: BMI1/BMI2 scalar idioms + tzcnt/lzcnt/popcnt + #5287 baseline SSE2 movups/xorps.
    {
        static const uint8_t shift_ops[6] = {
            WF_WENC_SHLX32, WF_WENC_SHLX64, WF_WENC_SHRX32, WF_WENC_SHRX64, WF_WENC_SARX32, WF_WENC_SARX64,
        };
        for (uint32_t si = 0u; si < 6u; si += 1u)
        {
            wf_wt_push(fb, wf_wt_make_reg(shift_ops[si], 0u, 0u, false, 2u, 1u, 0u, 0u));
            wf_wt_push(fb, wf_wt_make_reg(shift_ops[si], 0u, 0u, false, 10u, 9u, 11u, 0u));
            wf_wt_push(fb, wf_wt_make_base(shift_ops[si], 0u, 0u, false, false, false, 10u, 9u, 5u, 0, 0u));
            wf_wt_push(fb, wf_wt_make_base(shift_ops[si], 0u, 0u, false, false, false, 10u, 9u, 12u, 128, 0u));
        }
        wf_wt_push(fb, wf_wt_make_reg(WF_WENC_ANDN32, 0u, 0u, false, 2u, 1u, 0u, 0u));
        wf_wt_push(fb, wf_wt_make_base(WF_WENC_ANDN64, 0u, 0u, false, false, false, 10u, 9u, 8u, 128, 0u));
        wf_wt_push(fb, wf_wt_make_reg(WF_WENC_BLSR32, 0u, 0u, false, 2u, 0u, 0u, 0u));
        wf_wt_push(fb, wf_wt_make_base(WF_WENC_BLSR64, 0u, 0u, false, false, false, 15u, 0u, 13u, 0, 0u));
        wf_wt_push(fb, wf_wt_make_reg(WF_WENC_BLSI32, 0u, 0u, false, 8u, 0u, 12u, 0u));
        wf_wt_push(fb, wf_wt_make_base(WF_WENC_BLSI64, 0u, 0u, false, false, false, 10u, 0u, 4u, 127, 0u));
        wf_wt_push(fb, wf_wt_make_base(WF_WENC_TZCNT32, 0u, 0u, false, false, false, 0u, 0u, 0u, 0, 0u));
        wf_wt_push(fb, wf_wt_make_base(WF_WENC_TZCNT64, 0u, 0u, false, false, false, 10u, 0u, 8u, 128, 0u));
        wf_wt_push(fb, wf_wt_make_base(WF_WENC_LZCNT32, 0u, 0u, false, false, false, 9u, 0u, 8u, 0, 0u));
        wf_wt_push(fb, wf_wt_make_base(WF_WENC_LZCNT64, 0u, 0u, false, false, false, 10u, 0u, 8u, 128, 0u));
        wf_wt_push(fb, wf_wt_make_base(WF_WENC_POPCNT32, 0u, 0u, false, false, false, 15u, 0u, 12u, 0, 0u));
        wf_wt_push(fb, wf_wt_make_base(WF_WENC_POPCNT64, 0u, 0u, false, false, false, 10u, 0u, 8u, 128, 0u));
        wf_wt_push(fb, wf_wt_make_base(WF_WENC_MOVUPS_LOAD, 0u, 0u, false, false, false, 0u, 0u, 0u, 0, 0u));
        wf_wt_push(fb, wf_wt_make_base(WF_WENC_MOVUPS_LOAD, 0u, 0u, false, false, false, 15u, 0u, 12u, 128, 0u));
        wf_wt_push(fb, wf_wt_make_base(WF_WENC_MOVUPS_STORE, 0u, 0u, false, false, false, 15u, 0u, 5u, 128, 0u));
        wf_wt_push(fb, wf_wt_make_reg(WF_WENC_XORPS, 0u, 0u, false, 15u, 0u, 15u, 0u));
    }

    // End with 1-byte RET so the corpus forms a complete function symbol.
    wf_wt_push(fb, (WfWideEncInsn){ .op = WF_WENC_RET });
}

// ---------------------------------------------------------------------------
// Subprocess & ELF64 Oracle Comparison Helpers
// ---------------------------------------------------------------------------

static int wf_wt_run_cmd(char* const argv[], const char* out_path)
{
    int rc = -1;
    const pid_t pid = fork();
    if (pid == 0)
    {
        if (out_path != NULL)
        {
            const int fd = open(out_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
            if (fd >= 0)
            {
                (void)dup2(fd, STDOUT_FILENO);
                (void)dup2(fd, STDERR_FILENO);
                (void)close(fd);
            }
        }
        execvp(argv[0], argv);
        _exit(127);
    }
    if (pid > 0)
    {
        int status = 0;
        while (waitpid(pid, &status, 0) < 0 && errno == EINTR)
        {
            // Retry interrupted wait.
        }
        if (WIFEXITED(status))
        {
            rc = WEXITSTATUS(status);
        }
    }
    return rc;
}

static bool wf_wt_find_tool(const char* explicit_path, const char* clang_bin, const char* name, char* out, size_t cap)
{
    bool found = false;
    out[0] = '\0';
    if (explicit_path != NULL && explicit_path[0] != '\0')
    {
        snprintf(out, cap, "%s", explicit_path);
        found = (access(out, X_OK) == 0);
    }
    if (!found && clang_bin != NULL)
    {
        const char* const slash = strrchr(clang_bin, '/');
        if (slash != NULL)
        {
            const size_t dir_len = (size_t)(slash - clang_bin);
            if (dir_len + 1u + strlen(name) + 1u <= cap)
            {
                snprintf(out, cap, "%.*s/%s", (int)dir_len, clang_bin, name);
                found = (access(out, X_OK) == 0);
            }
        }
    }
    if (!found)
    {
        const char* const path_env = getenv("PATH");
        if (path_env != NULL)
        {
            const char* p = path_env;
            while (*p != '\0' && !found)
            {
                const char* const colon = strchr(p, ':');
                const size_t dlen = colon != NULL ? (size_t)(colon - p) : strlen(p);
                if (dlen > 0u && dlen + 1u + strlen(name) + 1u <= cap)
                {
                    snprintf(out, cap, "%.*s/%s", (int)dlen, p, name);
                    if (access(out, X_OK) == 0)
                    {
                        found = true;
                    }
                }
                p = colon != NULL ? (colon + 1) : (p + dlen);
            }
        }
    }
    if (!found)
    {
        out[0] = '\0';
    }
    return found;
}

static uint8_t* wf_wt_read_file(const char* path, size_t* out_len)
{
    uint8_t* buf = NULL;
    *out_len = 0u;
    FILE* const fp = fopen(path, "rb");
    if (fp != NULL)
    {
        if (fseek(fp, 0, SEEK_END) == 0)
        {
            const long sz = ftell(fp);
            if (sz >= 0 && fseek(fp, 0, SEEK_SET) == 0)
            {
                const size_t len = (size_t)sz;
                uint8_t* const p = (uint8_t*)malloc(len + 1u);
                if (p != NULL)
                {
                    if (len == 0u || fread(p, 1u, len, fp) == len)
                    {
                        p[len] = '\0';
                        buf = p;
                        *out_len = len;
                    }
                    else
                    {
                        free(p);
                    }
                }
            }
        }
        fclose(fp);
    }
    return buf;
}

static bool wf_wt_parse_elf(const char* path, WfWencElfView* v)
{
    bool ok = false;
    memset(v, 0, sizeof(*v));
    v->raw = wf_wt_read_file(path, &v->raw_len);
    if (v->raw != NULL && v->raw_len >= sizeof(Elf64_Ehdr))
    {
        Elf64_Ehdr eh;
        memcpy(&eh, v->raw, sizeof(eh));
        const uint64_t sh_bytes = (uint64_t)eh.e_shnum * (uint64_t)eh.e_shentsize;
        if (memcmp(eh.e_ident, ELFMAG, SELFMAG) == 0 && eh.e_ident[EI_CLASS] == ELFCLASS64 &&
            eh.e_machine == EM_X86_64 && eh.e_shentsize == sizeof(Elf64_Shdr) && eh.e_shstrndx < eh.e_shnum &&
            eh.e_shoff <= v->raw_len && sh_bytes <= v->raw_len - eh.e_shoff)
        {
            const Elf64_Shdr* const shs = (const Elf64_Shdr*)(const void*)(v->raw + eh.e_shoff);
            const Elf64_Shdr* const shstr_sh = &shs[eh.e_shstrndx];
            if (shstr_sh->sh_offset <= v->raw_len && shstr_sh->sh_size <= v->raw_len - shstr_sh->sh_offset)
            {
                const char* const shstr = (const char*)(v->raw + shstr_sh->sh_offset);
                const size_t shstr_len = (size_t)shstr_sh->sh_size;
                bool sections_ok = true;
                for (uint32_t i = 0u; i < eh.e_shnum && sections_ok; i += 1u)
                {
                    const Elf64_Shdr* const sh = &shs[i];
                    if (sh->sh_name >= shstr_len)
                    {
                        continue;
                    }
                    const char* const nm = shstr + sh->sh_name;
                    if (sh->sh_type != SHT_NOBITS && (sh->sh_offset > v->raw_len || sh->sh_size > v->raw_len - sh->sh_offset))
                    {
                        sections_ok = false;
                    }
                    else if (strcmp(nm, ".text") == 0)
                    {
                        v->text = v->raw + sh->sh_offset;
                        v->text_len = (uint32_t)sh->sh_size;
                    }
                    else if (strcmp(nm, ".rela.text") == 0)
                    {
                        v->relas = (const Elf64_Rela*)(const void*)(v->raw + sh->sh_offset);
                        v->rela_count = (uint32_t)(sh->sh_size / sizeof(Elf64_Rela));
                    }
                    else if (strcmp(nm, ".symtab") == 0)
                    {
                        v->syms = (const Elf64_Sym*)(const void*)(v->raw + sh->sh_offset);
                        v->sym_count = (uint32_t)(sh->sh_size / sizeof(Elf64_Sym));
                    }
                    else if (strcmp(nm, ".strtab") == 0)
                    {
                        v->strtab = (const char*)(v->raw + sh->sh_offset);
                        v->strtab_len = (uint32_t)sh->sh_size;
                    }
                }
                if (sections_ok && v->text != NULL && v->syms != NULL && v->strtab != NULL)
                {
                    ok = true;
                }
            }
        }
    }
    if (!ok)
    {
        free(v->raw);
        memset(v, 0, sizeof(*v));
    }
    return ok;
}

static bool wf_wt_compare_elf_objects(const char* ours_path, const char* oracle_path, bool verbose_err)
{
    bool ok = false;
    WfWencElfView a;
    WfWencElfView b;
    const bool pa = wf_wt_parse_elf(ours_path, &a);
    const bool pb = wf_wt_parse_elf(oracle_path, &b);
    if (pa && pb)
    {
        ok = true;
        if (a.text_len != b.text_len)
        {
            if (verbose_err)
            {
                fprintf(stderr, "[parity] FAIL: .text size mismatch ours=%u oracle=%u\n", a.text_len, b.text_len);
            }
            ok = false;
        }
        else if (a.text_len != 0u && memcmp(a.text, b.text, a.text_len) != 0)
        {
            if (verbose_err)
            {
                for (uint32_t i = 0u; i < a.text_len; i += 1u)
                {
                    if (a.text[i] != b.text[i])
                    {
                        fprintf(stderr, "[parity] FAIL: .text first mismatch at +0x%x ours=0x%02x oracle=0x%02x\n", i,
                                (unsigned)a.text[i], (unsigned)b.text[i]);
                        break;
                    }
                }
            }
            ok = false;
        }
        if (ok && a.rela_count != b.rela_count)
        {
            if (verbose_err)
            {
                fprintf(stderr, "[parity] FAIL: .rela.text count mismatch ours=%u oracle=%u\n", a.rela_count,
                        b.rela_count);
            }
            ok = false;
        }
        for (uint32_t i = 0u; i < a.rela_count && ok; i += 1u)
        {
            const uint32_t sa = (uint32_t)ELF64_R_SYM(a.relas[i].r_info);
            const uint32_t sb = (uint32_t)ELF64_R_SYM(b.relas[i].r_info);
            const uint32_t ta = (uint32_t)ELF64_R_TYPE(a.relas[i].r_info);
            const uint32_t tb = (uint32_t)ELF64_R_TYPE(b.relas[i].r_info);
            const char* const na = (sa < a.sym_count && a.syms[sa].st_name < a.strtab_len) ? (a.strtab + a.syms[sa].st_name) : "";
            const char* const nb = (sb < b.sym_count && b.syms[sb].st_name < b.strtab_len) ? (b.strtab + b.syms[sb].st_name) : "";
            if (a.relas[i].r_offset != b.relas[i].r_offset || ta != tb || a.relas[i].r_addend != b.relas[i].r_addend ||
                strcmp(na, nb) != 0)
            {
                if (verbose_err)
                {
                    fprintf(stderr,
                            "[parity] FAIL: reloc[%u] mismatch ours=(off=0x%llx type=%u sym=%s add=%lld) "
                            "oracle=(off=0x%llx type=%u sym=%s add=%lld)\n",
                            i, (unsigned long long)a.relas[i].r_offset, ta, na, (long long)a.relas[i].r_addend,
                            (unsigned long long)b.relas[i].r_offset, tb, nb, (long long)b.relas[i].r_addend);
                }
                ok = false;
            }
        }
    }
    else if (verbose_err)
    {
        fprintf(stderr, "[parity] FAIL: could not parse ELF64 objects (%s, %s)\n", ours_path, oracle_path);
    }
    free(a.raw);
    free(b.raw);
    return ok;
}

static const char* wf_wt_skip_objdump_hdr(const char* text)
{
    const char* p = strstr(text, "Disassembly of section .text:");
    if (p == NULL)
    {
        p = text;
    }
    return p;
}

static bool wf_wt_compare_objdump(
    const char* objdump_bin, const char* ours_obj, const char* oracle_obj, const char* tmp_dir, bool verbose_err)
{
    bool ok = false;
    char dis_a[PATH_MAX];
    char dis_b[PATH_MAX];
    snprintf(dis_a, sizeof(dis_a), "%s/dis_ours.txt", tmp_dir);
    snprintf(dis_b, sizeof(dis_b), "%s/dis_oracle.txt", tmp_dir);
    char* av_a[] = { (char*)objdump_bin, "-d", "-r", "--no-show-raw-insn", (char*)ours_obj, NULL };
    char* av_b[] = { (char*)objdump_bin, "-d", "-r", "--no-show-raw-insn", (char*)oracle_obj, NULL };
    if (wf_wt_run_cmd(av_a, dis_a) == 0 && wf_wt_run_cmd(av_b, dis_b) == 0)
    {
        size_t la = 0u;
        size_t lb = 0u;
        uint8_t* const ba = wf_wt_read_file(dis_a, &la);
        uint8_t* const bb = wf_wt_read_file(dis_b, &lb);
        if (ba != NULL && bb != NULL)
        {
            const char* const sa = wf_wt_skip_objdump_hdr((const char*)ba);
            const char* const sb = wf_wt_skip_objdump_hdr((const char*)bb);
            if (strstr(sa, "(bad)") != NULL || strstr(sa, "<unknown>") != NULL)
            {
                if (verbose_err)
                {
                    fprintf(stderr, "[parity] FAIL: objdump reported (bad)/<unknown> in ours\n");
                }
            }
            else if (strcmp(sa, sb) == 0)
            {
                ok = true;
            }
            else if (verbose_err)
            {
                fprintf(stderr, "[parity] FAIL: objdump disassembly mismatch between ours and LLVM MC oracle\n");
            }
        }
        free(ba);
        free(bb);
    }
    else if (verbose_err)
    {
        fprintf(stderr, "[parity] FAIL: %s execution failed\n", objdump_bin);
    }
    (void)unlink(dis_a);
    (void)unlink(dis_b);
    return ok;
}

static bool wf_wt_compare_readobj(
    const char* readobj_bin, const char* ours_obj, const char* oracle_obj, const char* tmp_dir, bool verbose_err)
{
    bool ok = false;
    char ro_a[PATH_MAX];
    char ro_b[PATH_MAX];
    snprintf(ro_a, sizeof(ro_a), "%s/readobj_ours.txt", tmp_dir);
    snprintf(ro_b, sizeof(ro_b), "%s/readobj_oracle.txt", tmp_dir);
    char* av_a[] = { (char*)readobj_bin, "-r", (char*)ours_obj, NULL };
    char* av_b[] = { (char*)readobj_bin, "-r", (char*)oracle_obj, NULL };
    if (wf_wt_run_cmd(av_a, ro_a) == 0 && wf_wt_run_cmd(av_b, ro_b) == 0)
    {
        size_t la = 0u;
        size_t lb = 0u;
        uint8_t* const ba = wf_wt_read_file(ro_a, &la);
        uint8_t* const bb = wf_wt_read_file(ro_b, &lb);
        if (ba != NULL && bb != NULL)
        {
            // Compare the relocation lines inside .rela.text (section index may differ between writers).
            const char* const pa = strstr((const char*)ba, ".rela.text {");
            const char* const pb = strstr((const char*)bb, ".rela.text {");
            if (pa != NULL && pb != NULL && strcmp(pa, pb) == 0)
            {
                ok = true;
            }
            else if (verbose_err)
            {
                fprintf(stderr, "[parity] FAIL: llvm-readobj -r .rela.text mismatch\n");
            }
        }
        free(ba);
        free(bb);
    }
    else if (verbose_err)
    {
        fprintf(stderr, "[parity] FAIL: %s -r execution failed\n", readobj_bin);
    }
    (void)unlink(ro_a);
    (void)unlink(ro_b);
    return ok;
}

// ---------------------------------------------------------------------------
// Test Group 4b: 5 Failing-Control Mutation Checks
// ---------------------------------------------------------------------------

static bool wf_wt_test_failing_controls(
    const uint8_t* text, uint32_t text_len, const WfWideEncReloc* relocs, uint32_t reloc_count,
    const WfWideEncSym* syms, uint32_t sym_count, const char* oracle_obj, const char* objdump_bin,
    const char* readobj_bin, const char* tmp_dir)
{
    bool ok = true;
    uint8_t* const mut = (uint8_t*)malloc(text_len);
    WfWideEncReloc* const mut_rel = (WfWideEncReloc*)malloc((size_t)(reloc_count == 0u ? 1u : reloc_count) * sizeof(WfWideEncReloc));
    if (mut == NULL || mut_rel == NULL)
    {
        ok = false;
    }
    else
    {
        char mut_obj[PATH_MAX];
        snprintf(mut_obj, sizeof(mut_obj), "%s/mut_control.o", tmp_dir);

        // Locate a 7B compressed EVEX disp8*64 insn (62 .. .. 48 6f 40 01) and a zero-masked EVEX insn (62 .. .. c.).
        uint32_t off_disp8 = UINT32_MAX;
        uint32_t off_evex_p0 = UINT32_MAX;
        uint32_t off_evex_z = UINT32_MAX;
        for (uint32_t i = 0u; i + 7u <= text_len; i += 1u)
        {
            if (off_disp8 == UINT32_MAX && text[i] == 0x62u && text[i + 4u] == 0x6Fu && (text[i + 5u] & 0xC0u) == 0x40u)
            {
                off_disp8 = i + 6u;
                off_evex_p0 = i + 1u;
            }
            if (off_evex_z == UINT32_MAX && text[i] == 0x62u && (text[i + 3u] & 0x80u) != 0u && (text[i + 3u] & 0x07u) != 0u)
            {
                off_evex_z = i + 3u;
            }
        }
        if (off_disp8 == UINT32_MAX || off_evex_p0 == UINT32_MAX || off_evex_z == UINT32_MAX || reloc_count < 7u)
        {
            fprintf(stderr, "[control] FAIL: could not locate target bytes for failing-control mutations\n");
            ok = false;
        }

        // Control 1: mutate compressed disp8*N byte.
        if (ok)
        {
            memcpy(mut, text, text_len);
            mut[off_disp8] ^= 0x02u;
            if (!wf_wide_enc_write_elf(mut_obj, mut, text_len, relocs, reloc_count, syms, sym_count) ||
                wf_wt_compare_elf_objects(mut_obj, oracle_obj, false) ||
                (objdump_bin[0] != '\0' && wf_wt_compare_objdump(objdump_bin, mut_obj, oracle_obj, tmp_dir, false)))
            {
                fprintf(stderr, "[control] FAIL: mutated EVEX disp8*N byte was not caught\n");
                ok = false;
            }
        }

        // Control 2: flip EVEX R' bit (zmm16 -> zmm0).
        if (ok)
        {
            memcpy(mut, text, text_len);
            mut[off_evex_p0] ^= 0x10u;
            if (!wf_wide_enc_write_elf(mut_obj, mut, text_len, relocs, reloc_count, syms, sym_count) ||
                wf_wt_compare_elf_objects(mut_obj, oracle_obj, false) ||
                (objdump_bin[0] != '\0' && wf_wt_compare_objdump(objdump_bin, mut_obj, oracle_obj, tmp_dir, false)))
            {
                fprintf(stderr, "[control] FAIL: flipped EVEX R' register bit was not caught\n");
                ok = false;
            }
        }

        // Control 3: corrupt vpclmulqdq RIP relocation addend (-5 -> -4).
        if (ok)
        {
            memcpy(mut_rel, relocs, (size_t)reloc_count * sizeof(WfWideEncReloc));
            mut_rel[2].addend += 1;
            if (!wf_wide_enc_write_elf(mut_obj, text, text_len, mut_rel, reloc_count, syms, sym_count) ||
                wf_wt_compare_elf_objects(mut_obj, oracle_obj, false) ||
                (objdump_bin[0] != '\0' && wf_wt_compare_objdump(objdump_bin, mut_obj, oracle_obj, tmp_dir, false)) ||
                (readobj_bin[0] != '\0' && wf_wt_compare_readobj(readobj_bin, mut_obj, oracle_obj, tmp_dir, false)))
            {
                fprintf(stderr, "[control] FAIL: corrupted RIP relocation addend was not caught\n");
                ok = false;
            }
        }

        // Control 4: flip EVEX zero-masking {z} bit.
        if (ok)
        {
            memcpy(mut, text, text_len);
            mut[off_evex_z] ^= 0x80u;
            if (!wf_wide_enc_write_elf(mut_obj, mut, text_len, relocs, reloc_count, syms, sym_count) ||
                wf_wt_compare_elf_objects(mut_obj, oracle_obj, false) ||
                (objdump_bin[0] != '\0' && wf_wt_compare_objdump(objdump_bin, mut_obj, oracle_obj, tmp_dir, false)))
            {
                fprintf(stderr, "[control] FAIL: flipped EVEX {z} zero-masking bit was not caught\n");
                ok = false;
            }
        }

        // Control 5: truncate INT32_MIN RIP relocation addend (-0x80000004) to int32_t (+0x7ffffffc).
        if (ok)
        {
            memcpy(mut_rel, relocs, (size_t)reloc_count * sizeof(WfWideEncReloc));
            mut_rel[6].addend = (int64_t)(int32_t)(uint32_t)mut_rel[6].addend;
            if (!wf_wide_enc_write_elf(mut_obj, text, text_len, mut_rel, reloc_count, syms, sym_count) ||
                wf_wt_compare_elf_objects(mut_obj, oracle_obj, false) ||
                (objdump_bin[0] != '\0' && wf_wt_compare_objdump(objdump_bin, mut_obj, oracle_obj, tmp_dir, false)) ||
                (readobj_bin[0] != '\0' && wf_wt_compare_readobj(readobj_bin, mut_obj, oracle_obj, tmp_dir, false)))
            {
                fprintf(stderr, "[control] FAIL: 32-bit truncated INT32_MIN RIP addend was not caught\n");
                ok = false;
            }
        }

        (void)unlink(mut_obj);
    }
    free(mut);
    free(mut_rel);
    return ok;
}

// ---------------------------------------------------------------------------
// Test Group 5: Real AVX-512 Silicon Execution Parity (W^X mmap)
// ---------------------------------------------------------------------------

typedef void (*WfWencExecCopyFn)(uint8_t* dst_mid, const uint8_t* src_mid, int64_t idx);
typedef uint64_t (*WfWencExecAluFn)(const uint8_t* in_buf, uint8_t* out_buf, uint64_t mask_val, uint64_t shift_cnt);
typedef void (*WfWencExecTrampFn)(uint8_t* dst_mid, const uint8_t* src_mid);

// Indirect calls to W^X mmap'd machine code have no Clang UBSan type hash at fn - 8.
__attribute__((no_sanitize("function")))
static void wf_wt_call_copy_fn(const void* code, uint8_t* dst_mid, const uint8_t* src_mid, int64_t idx)
{
    WfWencExecCopyFn fn;
    memcpy(&fn, &code, sizeof(fn));
    fn(dst_mid, src_mid, idx);
}

__attribute__((no_sanitize("function")))
static uint64_t wf_wt_call_alu_fn(
    const void* code, const uint8_t* in_buf, uint8_t* out_buf, uint64_t mask_val, uint64_t shift_cnt)
{
    WfWencExecAluFn fn;
    memcpy(&fn, &code, sizeof(fn));
    return fn(in_buf, out_buf, mask_val, shift_cnt);
}

__attribute__((no_sanitize("function")))
static void wf_wt_call_tramp_fn(const void* code, uint8_t* dst_mid, const uint8_t* src_mid)
{
    WfWencExecTrampFn fn;
    memcpy(&fn, &code, sizeof(fn));
    fn(dst_mid, src_mid);
}

static bool wf_wt_test_silicon_exec(void)
{
    bool ok = true;
    const bool has_avx512_set = __builtin_cpu_supports("x86-64-v4") != 0 && __builtin_cpu_supports("avx512vbmi") != 0 &&
                                __builtin_cpu_supports("avx512vbmi2") != 0 && __builtin_cpu_supports("bmi") != 0 &&
                                __builtin_cpu_supports("bmi2") != 0;
    uint8_t* exec_page = (uint8_t*)MAP_FAILED;
    const size_t page_sz = (size_t)sysconf(_SC_PAGESIZE);
    if (!has_avx512_set)
    {
        printf("[silicon] SKIP: wf_wt_test_silicon_exec (host CPU lacks AVX-512 F/BW/VL/DQ/CD/VBMI/VBMI2)\n");
    }
    else
    {
        exec_page = (uint8_t*)mmap(NULL, page_sz, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (exec_page == MAP_FAILED)
        {
            fprintf(stderr, "[silicon] FAIL: mmap failed\n");
            ok = false;
        }
    }

    // Kernel 1: vmovdqu64 loads/stores spanning disp0, disp8*64 (+8128, -8192), 10B disp32 (+8192, -8256, +32),
    // and 11B SIB+disp32 ([rsi + rdx*8 + 8192] -> [rdi + rdx*8 + 8192]) plus wrapped [rbp + 8192] & [r12 + 8192].
    if (ok && has_avx512_set)
    {
        WfWideEncInsn k1[17];
        uint32_t n = 0u;
        // rdi=dst_mid (reg 7), rsi=src_mid (reg 6), rdx=idx (reg 2)
        // Copy 64B at offsets: 0 (6B), +8128 (7B disp8), -8192 (7B disp8), +8192 (10B disp32), -8256 (10B disp32),
        // +32 (10B unaligned disp32), [reg + rdx*8 + 8192] (11B SIB+disp32).
        const int32_t offs[6] = { 0, 8128, -8192, 8192, -8256, 32 };
        for (uint32_t i = 0u; i < 6u; i += 1u)
        {
            const uint8_t z = (uint8_t)(16u + i);
            k1[n++] = wf_wt_make_base(WF_WENC_VMOVDQU64_LOAD, WF_WENC_VL_512, 0u, false, false, false, z, 0u, 6u, offs[i], 0u);
            k1[n++] = wf_wt_make_base(WF_WENC_VMOVDQU64_STORE, WF_WENC_VL_512, 0u, false, false, false, z, 0u, 7u, offs[i], 0u);
        }
        k1[n++] = wf_wt_make_sib(WF_WENC_VMOVDQU64_LOAD, WF_WENC_VL_512, 0u, false, false, false, 22u, 0u, 6u, 2u, 3u, 8192, 0u);
        k1[n++] = wf_wt_make_sib(WF_WENC_VMOVDQU64_STORE, WF_WENC_VL_512, 0u, false, false, false, 22u, 0u, 7u, 2u, 3u, 8192, 0u);
        k1[n++] = wf_wt_make_reg(WF_WENC_VPXORQ, WF_WENC_VL_512, 0u, false, 23u, 23u, 23u, 0u);
        k1[n++] = wf_wt_make_base(WF_WENC_VMOVDQU64_STORE, WF_WENC_VL_512, 0u, false, false, false, 23u, 0u, 7u, 192, 0u);
        k1[n++] = (WfWideEncInsn){ .op = WF_WENC_RET };

        const WfWideEncResult er = wf_wide_enc_encode_batch(k1, n, BUSTER_WF_ISA_MASK_ZNVER5, exec_page, (uint32_t)page_sz, NULL, 0u);
        if (er.status != WF_WENC_OK || er.stats.lane_overflows != 0u || er.stats.wide_gt8_insns != 8u)
        {
            fprintf(stderr, "[silicon] FAIL: kernel1 encode status=%u gt8=%u ovf=%u\n", (unsigned)er.status,
                    er.stats.wide_gt8_insns, er.stats.lane_overflows);
            ok = false;
        }
        else if (mprotect(exec_page, page_sz, PROT_READ | PROT_EXEC) != 0)
        {
            fprintf(stderr, "[silicon] FAIL: mprotect PROT_EXEC failed\n");
            ok = false;
        }
        else
        {
            const size_t buf_sz = 32768u;
            const size_t mid = 16384u;
            uint8_t* const src = (uint8_t*)malloc(buf_sz);
            uint8_t* const dst = (uint8_t*)calloc(1u, buf_sz);
            if (src == NULL || dst == NULL)
            {
                ok = false;
            }
            else
            {
                for (size_t i = 0u; i < buf_sz; i += 1u)
                {
                    src[i] = (uint8_t)((i * 131u + 17u) & 0xFFu);
                }
                memset(dst + mid + 192u, 0xAA, 64u);

                wf_wt_call_copy_fn(exec_page, dst + mid, src + mid, 16);

                // Verify all 6 direct offsets + SIB offset (8192 + 16*8 = 8320) + zeroed +192 block!
                const int32_t check_offs[7] = { 0, 8128, -8192, 8192, -8256, 32, 8320 };
                // Note: offset 0 (0..63) and offset +32 (32..95) overlap in 32..63; both match src[mid+32..mid+95]!
                for (uint32_t ci = 0u; ci < 7u && ok; ci += 1u)
                {
                    const size_t off = (size_t)((int64_t)mid + check_offs[ci]);
                    if (memcmp(dst + off, src + off, 64u) != 0)
                    {
                        fprintf(stderr, "[silicon] FAIL: vmovdqu64 copy mismatch at disp %d\n", check_offs[ci]);
                        ok = false;
                    }
                }
                for (uint32_t zi = 0u; zi < 64u && ok; zi += 1u)
                {
                    if (dst[mid + 192u + zi] != 0u)
                    {
                        fprintf(stderr, "[silicon] FAIL: vpxorq zero store mismatch at +%u\n", zi);
                        ok = false;
                    }
                }
            }
            free(src);
            free(dst);
            (void)mprotect(exec_page, page_sz, PROT_READ | PROT_WRITE);
        }
    }

    // Kernel 2: T1-T4 + BMI2 execution kernel (vpcompressq T1S N=8 disp32=1024, vpermb, vpcmpeqb, kmovq, shlxq).
    if (ok && has_avx512_set)
    {
        WfWideEncInsn k2[12];
        uint32_t n = 0u;
        // rdi=in_buf (7), rsi=out_buf (6), rdx=mask_val (2), rcx=shift_cnt (1) -> returns rax (0)
        // k1 = mask_val; zmm16 = in_buf[0..63]; zmm17 = in_buf[64..127] (perm indices)
        k2[n++] = wf_wt_make_reg(WF_WENC_KMOVQ_FROM_GPR, 0u, 0u, false, 1u, 0u, 2u, 0u);
        k2[n++] = wf_wt_make_base(WF_WENC_VMOVDQU64_LOAD, WF_WENC_VL_512, 0u, false, false, false, 16u, 0u, 7u, 0, 0u);
        k2[n++] = wf_wt_make_base(WF_WENC_VMOVDQU64_LOAD, WF_WENC_VL_512, 0u, false, false, false, 17u, 0u, 7u, 64, 0u);
        // vpcompressq zmm16 -> [rsi + 1024]{k1} (10B EVEX disp32 boundary for T1S N=8!)
        k2[n++] = wf_wt_make_base(WF_WENC_VPCOMPRESSQ, WF_WENC_VL_512, 1u, false, false, false, 16u, 0u, 6u, 1024, 0u);
        // vpermb zmm18 = permute(zmm16, idx=zmm17) -> store [rsi + 0]
        k2[n++] = wf_wt_make_reg(WF_WENC_VPERMB, WF_WENC_VL_512, 0u, false, 18u, 17u, 16u, 0u);
        k2[n++] = wf_wt_make_base(WF_WENC_VMOVDQU64_STORE, WF_WENC_VL_512, 0u, false, false, false, 18u, 0u, 6u, 0, 0u);
        // vpcmpeqb k2 = (zmm16 == [rdi + 128]) -> kmovq r8, k2 -> shlxq rax, r8, rcx
        k2[n++] = wf_wt_make_base(WF_WENC_VPCMPEQB, WF_WENC_VL_512, 0u, false, false, false, 2u, 16u, 7u, 128, 0u);
        k2[n++] = wf_wt_make_reg(WF_WENC_KMOVQ_TO_GPR, 0u, 0u, false, 8u, 0u, 2u, 0u);
        k2[n++] = wf_wt_make_reg(WF_WENC_SHLX64, 0u, 0u, false, 0u, 1u, 8u, 0u);
        k2[n++] = (WfWideEncInsn){ .op = WF_WENC_RET };

        const WfWideEncResult er = wf_wide_enc_encode_batch(k2, n, BUSTER_WF_ISA_MASK_ZNVER5, exec_page, (uint32_t)page_sz, NULL, 0u);
        if (er.status != WF_WENC_OK || mprotect(exec_page, page_sz, PROT_READ | PROT_EXEC) != 0)
        {
            fprintf(stderr, "[silicon] FAIL: kernel2 encode/mprotect failed\n");
            ok = false;
        }
        else
        {
            uint8_t in_buf[256] __attribute__((aligned(64)));
            uint8_t out_buf[2048] __attribute__((aligned(64)));
            memset(in_buf, 0, sizeof(in_buf));
            memset(out_buf, 0, sizeof(out_buf));
            for (uint32_t i = 0u; i < 64u; i += 1u)
            {
                in_buf[i] = (uint8_t)(i + 10u);
                in_buf[64u + i] = (uint8_t)(63u - i);
                in_buf[128u + i] = ((i & 3u) == 0u) ? (uint8_t)(i + 10u) : 0xFFu;
            }
            // Mask 0x55 selects qwords 0, 2, 4, 6; shift_cnt = 1.
            const uint64_t got = wf_wt_call_alu_fn(exec_page, in_buf, out_buf, UINT64_C(0x55), 1u);
            uint64_t want_mask = 0u;
            for (uint32_t i = 0u; i < 64u; i += 1u)
            {
                if (in_buf[i] == in_buf[128u + i])
                {
                    want_mask |= (UINT64_C(1) << i);
                }
            }
            if (got != (want_mask << 1))
            {
                fprintf(stderr, "[silicon] FAIL: vpcmpeqb+kmovq+shlxq got=0x%llx want=0x%llx\n",
                        (unsigned long long)got, (unsigned long long)(want_mask << 1));
                ok = false;
            }
            // Check vpermb reversal at out_buf[0..63].
            for (uint32_t i = 0u; i < 64u && ok; i += 1u)
            {
                if (out_buf[i] != in_buf[63u - i])
                {
                    fprintf(stderr, "[silicon] FAIL: vpermb mismatch at byte %u\n", i);
                    ok = false;
                }
            }
            // Check vpcompressq at out_buf[1024..1055] (qwords 0, 2, 4, 6 packed contiguously).
            const uint64_t* const in_q = (const uint64_t*)(const void*)in_buf;
            const uint64_t* const out_q = (const uint64_t*)(const void*)(out_buf + 1024u);
            for (uint32_t qi = 0u; qi < 4u && ok; qi += 1u)
            {
                if (out_q[qi] != in_q[qi * 2u])
                {
                    fprintf(stderr, "[silicon] FAIL: vpcompressq mismatch at qword %u\n", qi);
                    ok = false;
                }
            }
            (void)mprotect(exec_page, page_sz, PROT_READ | PROT_WRITE);
        }
    }

    // Kernel 3: live silicon execution of rbp / r12 / r13 base-register special cases (Mod=01 disp8=0, SIB 0x24,
    // 10B/11B EVEX disp32) plus T1 vfmadd231pd {1to8} broadcast (disp8*8=1016, disp32=1024), T2 vpcompressb (N=1)
    // and vpcompressd (N=4), and optional T5 vpclmulqdq when CPU supports it.
    if (ok && has_avx512_set)
    {
        // Prologue: push rbp (55); push r12 (41 54); push r13 (41 55); mov rbp, rsi (48 89 f5);
        //           mov r12, rdi (49 89 fc); mov r13, rsi (49 89 f5)
        static const uint8_t pro[14] = {
            0x55u, 0x41u, 0x54u, 0x41u, 0x55u, 0x48u, 0x89u, 0xF5u, 0x49u, 0x89u, 0xFCu, 0x49u, 0x89u, 0xF5u,
        };
        // Epilogue: pop r13 (41 5d); pop r12 (41 5c); pop rbp (5d); ret (c3)
        static const uint8_t epi[6] = {
            0x41u, 0x5Du, 0x41u, 0x5Cu, 0x5Du, 0xC3u,
        };
        WfWideEncInsn k3[18];
        uint32_t n = 0u;
        // rbp == r13 == src_mid; r12 == dst_mid
        k3[n++] = wf_wt_make_base(WF_WENC_VMOVDQU64_LOAD, WF_WENC_VL_512, 0u, false, false, false, 16u, 0u, 5u, 0, 0u);
        k3[n++] = wf_wt_make_base(WF_WENC_VMOVDQU64_STORE, WF_WENC_VL_512, 0u, false, false, false, 16u, 0u, 12u, 0, 0u);
        k3[n++] = wf_wt_make_base(WF_WENC_VMOVDQU64_LOAD, WF_WENC_VL_512, 0u, false, false, false, 17u, 0u, 5u, 8192, 0u);
        k3[n++] = wf_wt_make_base(WF_WENC_VMOVDQU64_STORE, WF_WENC_VL_512, 0u, false, false, false, 17u, 0u, 12u, 8192, 0u);
        k3[n++] = wf_wt_make_base(WF_WENC_VMOVDQU64_LOAD, WF_WENC_VL_512, 0u, false, false, false, 18u, 0u, 13u, -8256, 0u);
        k3[n++] = wf_wt_make_base(WF_WENC_VMOVDQU64_STORE, WF_WENC_VL_512, 0u, false, false, false, 18u, 0u, 12u, -8256, 0u);
        // T1: zmm19 = [rbp + 128] (8 doubles); zmm20 = [rbp + 192]; vfmadd231pd zmm19 += zmm20 * {1to8}[rbp + 1024] -> [r12 + 128]
        k3[n++] = wf_wt_make_base(WF_WENC_VMOVDQU64_LOAD, WF_WENC_VL_512, 0u, false, false, false, 19u, 0u, 5u, 128, 0u);
        k3[n++] = wf_wt_make_base(WF_WENC_VMOVDQU64_LOAD, WF_WENC_VL_512, 0u, false, false, false, 20u, 0u, 5u, 192, 0u);
        k3[n++] = wf_wt_make_base(WF_WENC_VFMADD231PD, WF_WENC_VL_512, 0u, false, true, false, 19u, 20u, 5u, 1024, 0u);
        k3[n++] = wf_wt_make_base(WF_WENC_VMOVDQU64_STORE, WF_WENC_VL_512, 0u, false, false, false, 19u, 0u, 12u, 128, 0u);
        // T2: k1 = [rbp + 256]; vpcompressb at -128 (T1S N=1 disp8) & +256 (disp32); vpcompressd at -512 (T1S N=4 disp8) & +512 (disp32).
        k3[n++] = wf_wt_make_base(WF_WENC_KMOVQ_LOAD, 0u, 0u, false, false, false, 1u, 0u, 5u, 256, 0u);
        k3[n++] = wf_wt_make_base(WF_WENC_VPCOMPRESSB, WF_WENC_VL_512, 1u, false, false, false, 16u, 0u, 12u, -128, 0u);
        k3[n++] = wf_wt_make_base(WF_WENC_VPCOMPRESSB, WF_WENC_VL_512, 1u, false, false, false, 16u, 0u, 12u, 256, 0u);
        k3[n++] = wf_wt_make_base(WF_WENC_VPCOMPRESSD, WF_WENC_VL_512, 1u, false, false, false, 16u, 0u, 12u, -512, 0u);
        k3[n++] = wf_wt_make_base(WF_WENC_VPCOMPRESSD, WF_WENC_VL_512, 1u, false, false, false, 16u, 0u, 12u, 512, 0u);
        const bool has_vpclmul = __builtin_cpu_supports("vpclmulqdq") != 0;
        if (has_vpclmul)
        {
            // T5: vpclmulqdq $0x00, [rbp + 320], zmm16 -> zmm21 -> [r12 + 320]
            k3[n++] = wf_wt_make_base(WF_WENC_VPCLMULQDQ, WF_WENC_VL_512, 0u, false, false, false, 21u, 16u, 5u, 320, 0x00u);
            k3[n++] = wf_wt_make_base(WF_WENC_VMOVDQU64_STORE, WF_WENC_VL_512, 0u, false, false, false, 21u, 0u, 12u, 320, 0u);
        }

        memcpy(exec_page, pro, sizeof(pro));
        const WfWideEncResult er = wf_wide_enc_encode_batch(
            k3, n, BUSTER_WF_ISA_MASK_ZNVER5, exec_page + sizeof(pro), (uint32_t)(page_sz - sizeof(pro) - sizeof(epi)),
            NULL, 0u);
        if (er.status != WF_WENC_OK || er.stats.lane_overflows != 0u)
        {
            fprintf(stderr, "[silicon] FAIL: kernel3 encode status=%u\n", (unsigned)er.status);
            ok = false;
        }
        else
        {
            memcpy(exec_page + sizeof(pro) + er.bytes_written, epi, sizeof(epi));
            if (mprotect(exec_page, page_sz, PROT_READ | PROT_EXEC) != 0)
            {
                ok = false;
            }
            else
            {
                const size_t buf_sz = 32768u;
                const size_t mid = 16384u;
                uint8_t* const src = (uint8_t*)calloc(1u, buf_sz);
                uint8_t* const dst = (uint8_t*)calloc(1u, buf_sz);
                if (src == NULL || dst == NULL)
                {
                    ok = false;
                }
                else
                {
                    for (size_t i = 0u; i < buf_sz; i += 1u)
                    {
                        src[i] = (uint8_t)((i * 73u + 5u) & 0xFFu);
                    }
                    double f_acc[8];
                    double f_mul[8];
                    const double f_bcast = 3.5;
                    for (uint32_t i = 0u; i < 8u; i += 1u)
                    {
                        f_acc[i] = (double)(i + 1u);
                        f_mul[i] = (double)(i * 2u + 1u);
                    }
                    memcpy(src + mid + 128u, f_acc, 64u);
                    memcpy(src + mid + 192u, f_mul, 64u);
                    memcpy(src + mid + 1024u, &f_bcast, 8u);
                    const uint64_t km_val = UINT64_C(0x000000000000000B); // bits 0, 1, 3
                    memcpy(src + mid + 256u, &km_val, 8u);
                    // Setup polynomial multiply inputs for T5: low64 of lane 0 = 0x3, rhs low64 = 0x5 -> clmul = 0xF.
                    uint64_t poly_a[8];
                    uint64_t poly_b[8];
                    memset(poly_a, 0, sizeof(poly_a));
                    memset(poly_b, 0, sizeof(poly_b));
                    for (uint32_t i = 0u; i < 4u; i += 1u)
                    {
                        poly_a[i * 2u] = UINT64_C(0x3);
                        poly_b[i * 2u] = UINT64_C(0x5);
                    }
                    if (has_vpclmul)
                    {
                        memcpy(src + mid + 320u, poly_b, 64u);
                        // Also put 0x3 in low qwords of [mid+0] for vpclmulqdq test while preserving distinct bytes.
                        memcpy(src + mid, poly_a, 64u);
                    }

                    wf_wt_call_tramp_fn(exec_page, dst + mid, src + mid);

                    if (memcmp(dst + mid, src + mid, 64u) != 0 ||
                        memcmp(dst + mid + 8192u, src + mid + 8192u, 64u) != 0 ||
                        memcmp(dst + mid - 8256u, src + mid - 8256u, 64u) != 0)
                    {
                        fprintf(stderr, "[silicon] FAIL: rbp/r12/r13 wide EVEX copy mismatch\n");
                        ok = false;
                    }
                    double f_got[8];
                    memcpy(f_got, dst + mid + 128u, 64u);
                    for (uint32_t i = 0u; i < 8u && ok; i += 1u)
                    {
                        const double want = f_mul[i] * f_bcast + f_acc[i];
                        if (f_got[i] != want)
                        {
                            fprintf(stderr, "[silicon] FAIL: vfmadd231pd {1to8} lane %u got=%g want=%g\n", i, f_got[i], want);
                            ok = false;
                        }
                    }
                    // vpcompressb selected bytes 0, 1, 3 of src+mid into dst+mid-128 (disp8) and dst+mid+256 (disp32).
                    if (ok && (dst[mid - 128u] != src[mid + 0u] || dst[mid - 127u] != src[mid + 1u] ||
                               dst[mid - 126u] != src[mid + 3u] || dst[mid + 256u] != src[mid + 0u] ||
                               dst[mid + 257u] != src[mid + 1u] || dst[mid + 258u] != src[mid + 3u]))
                    {
                        fprintf(stderr, "[silicon] FAIL: vpcompressb T1S N=1 mismatch\n");
                        ok = false;
                    }
                    // vpcompressd selected dwords 0, 1, 3 of src+mid into dst+mid-512 (disp8*4) and dst+mid+512 (disp32).
                    uint32_t d_in[16];
                    uint32_t d_lo[16];
                    uint32_t d_got[16];
                    memcpy(d_in, src + mid, 64u);
                    memcpy(d_lo, dst + mid - 512u, 64u);
                    memcpy(d_got, dst + mid + 512u, 64u);
                    if (ok && (d_lo[0] != d_in[0] || d_lo[1] != d_in[1] || d_lo[2] != d_in[3] ||
                               d_got[0] != d_in[0] || d_got[1] != d_in[1] || d_got[2] != d_in[3]))
                    {
                        fprintf(stderr, "[silicon] FAIL: vpcompressd T1S N=4 mismatch\n");
                        ok = false;
                    }
                    if (ok && has_vpclmul)
                    {
                        uint64_t p_got[8];
                        memcpy(p_got, dst + mid + 320u, 64u);
                        for (uint32_t i = 0u; i < 4u && ok; i += 1u)
                        {
                            if (p_got[i * 2u] != UINT64_C(0xF) || p_got[i * 2u + 1u] != 0u)
                            {
                                fprintf(stderr, "[silicon] FAIL: vpclmulqdq lane %u got=0x%llx\n", i,
                                        (unsigned long long)p_got[i * 2u]);
                                ok = false;
                            }
                        }
                    }
                }
                free(src);
                free(dst);
                (void)mprotect(exec_page, page_sz, PROT_READ | PROT_WRITE);
            }
        }
    }

    if (exec_page != MAP_FAILED)
    {
        (void)munmap(exec_page, page_sz);
    }
    return ok;
}

// ---------------------------------------------------------------------------
// Test Group 6: Tails, Partition Invariance, Guard Pages, Capacity & WFEVEX1
// ---------------------------------------------------------------------------

static bool wf_wt_test_batching_and_guards(
    const WfWideEncInsn* insns, uint32_t count, const uint8_t* expect_bytes, uint32_t expect_len,
    const WfWideEncReloc* expect_relocs, uint32_t expect_rc, const char* tmp_dir)
{
    bool ok = true;

    // 6a. Empty batch.
    {
        const WfWideEncResult er = wf_wide_enc_encode_batch(NULL, 0u, BUSTER_WF_ISA_MASK_ZNVER5, NULL, 0u, NULL, 0u);
        if (er.status != WF_WENC_OK || er.bytes_written != 0u || er.relocs_written != 0u)
        {
            fprintf(stderr, "[batch] FAIL: empty batch failed\n");
            ok = false;
        }
    }

    // 6b. Every tail length 1..33 compared against prefix of full stream.
    for (uint32_t n = 1u; n <= 33u && n <= count && ok; n += 1u)
    {
        uint8_t buf[1024];
        WfWideEncReloc rbuf[64];
        const WfWideEncResult er = wf_wide_enc_encode_batch(insns, n, BUSTER_WF_ISA_MASK_ZNVER5, buf, sizeof(buf), rbuf, 64u);
        if (er.status != WF_WENC_OK || er.bytes_written > expect_len || memcmp(buf, expect_bytes, er.bytes_written) != 0)
        {
            fprintf(stderr, "[batch] FAIL: tail length %u mismatch\n", n);
            ok = false;
        }
    }

    // 6c. Partition invariance: irregular chunks {1, 3, 7, 13, 16, 17, 31} must match single-call output byte-for-byte.
    if (ok)
    {
        static const uint32_t strides[7] = { 1u, 3u, 7u, 13u, 16u, 17u, 31u };
        uint8_t* const pbuf = (uint8_t*)malloc(expect_len + 64u);
        WfWideEncReloc* const prel = (WfWideEncReloc*)malloc((size_t)(expect_rc + 8u) * sizeof(WfWideEncReloc));
        if (pbuf == NULL || prel == NULL)
        {
            ok = false;
        }
        else
        {
            uint32_t pos = 0u;
            uint32_t bpos = 0u;
            uint32_t rpos = 0u;
            uint32_t si = 0u;
            while (pos < count && ok)
            {
                const uint32_t rem = count - pos;
                const uint32_t take = strides[si % 7u] < rem ? strides[si % 7u] : rem;
                const WfWideEncResult er = wf_wide_enc_encode_batch(
                    insns + pos, take, BUSTER_WF_ISA_MASK_ZNVER5, pbuf + bpos, expect_len + 64u - bpos, prel + rpos,
                    expect_rc + 8u - rpos);
                if (er.status != WF_WENC_OK)
                {
                    fprintf(stderr, "[batch] FAIL: partitioned chunk at %u failed\n", pos);
                    ok = false;
                }
                else
                {
                    for (uint32_t ri = 0u; ri < er.relocs_written; ri += 1u)
                    {
                        prel[rpos + ri].offset += bpos;
                    }
                    bpos += er.bytes_written;
                    rpos += er.relocs_written;
                    pos += take;
                    si += 1u;
                }
            }
            if (ok && (bpos != expect_len || rpos != expect_rc || memcmp(pbuf, expect_bytes, expect_len) != 0 ||
                       (expect_rc != 0u && memcmp(prel, expect_relocs, (size_t)expect_rc * sizeof(WfWideEncReloc)) != 0)))
            {
                fprintf(stderr, "[batch] FAIL: partitioned encode differs from single-call encode\n");
                ok = false;
            }
        }
        free(pbuf);
        free(prel);
    }

    // 6d. Guard-page bounds tests: input tail right against PROT_NONE page AND exact-size output right against PROT_NONE.
    if (ok)
    {
        const size_t psz = (size_t)sysconf(_SC_PAGESIZE);
        uint8_t* const in_map = (uint8_t*)mmap(NULL, 2u * psz, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        uint8_t* const out_map = (uint8_t*)mmap(NULL, 2u * psz, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (in_map == MAP_FAILED || out_map == MAP_FAILED || mprotect(in_map + psz, psz, PROT_NONE) != 0 ||
            mprotect(out_map + psz, psz, PROT_NONE) != 0)
        {
            fprintf(stderr, "[guard] FAIL: guard-page setup failed\n");
            ok = false;
        }
        else
        {
            static const uint32_t lens[6] = { 1u, 2u, 7u, 15u, 16u, 17u };
            for (uint32_t li = 0u; li < 6u && ok; li += 1u)
            {
                const uint32_t n = lens[li];
                uint8_t ref[512];
                const WfWideEncResult rref = wf_wide_enc_encode_batch(insns, n, BUSTER_WF_ISA_MASK_ZNVER5, ref, sizeof(ref), NULL, 0u);
                if (rref.status != WF_WENC_OK)
                {
                    ok = false;
                    break;
                }
                const size_t in_bytes = (size_t)n * sizeof(WfWideEncInsn);
                WfWideEncInsn* const in_edge = (WfWideEncInsn*)(void*)(in_map + psz - in_bytes);
                uint8_t* const out_edge = out_map + psz - rref.bytes_written;
                memcpy(in_edge, insns, in_bytes);
                const WfWideEncResult rg = wf_wide_enc_encode_batch(
                    in_edge, n, BUSTER_WF_ISA_MASK_ZNVER5, out_edge, rref.bytes_written, NULL, 0u);
                if (rg.status != WF_WENC_OK || rg.bytes_written != rref.bytes_written ||
                    memcmp(out_edge, ref, rref.bytes_written) != 0)
                {
                    fprintf(stderr, "[guard] FAIL: guard-page encode failed for len=%u\n", n);
                    ok = false;
                }
            }
        }
        if (in_map != MAP_FAILED)
        {
            (void)munmap(in_map, 2u * psz);
        }
        if (out_map != MAP_FAILED)
        {
            (void)munmap(out_map, 2u * psz);
        }
    }

    // 6e. Exact capacity-1-short rejection (output buffer & reloc buffer).
    if (ok && expect_len > 0u && expect_rc > 0u)
    {
        uint8_t* const small_out = (uint8_t*)malloc(expect_len);
        WfWideEncReloc* const small_rel = (WfWideEncReloc*)malloc((size_t)expect_rc * sizeof(WfWideEncReloc));
        if (small_out == NULL || small_rel == NULL)
        {
            ok = false;
        }
        else
        {
            const WfWideEncResult r_out = wf_wide_enc_encode_batch(
                insns, count, BUSTER_WF_ISA_MASK_ZNVER5, small_out, expect_len - 1u, small_rel, expect_rc);
            const WfWideEncResult r_rel = wf_wide_enc_encode_batch(
                insns, count, BUSTER_WF_ISA_MASK_ZNVER5, small_out, expect_len, small_rel, expect_rc - 1u);
            if (r_out.status != WF_WENC_ERR_OUT_CAP || r_rel.status != WF_WENC_ERR_RELOC_CAP)
            {
                fprintf(stderr, "[cap] FAIL: expected OUT_CAP/RELOC_CAP, got %u / %u\n", (unsigned)r_out.status,
                        (unsigned)r_rel.status);
                ok = false;
            }
        }
        free(small_out);
        free(small_rel);
    }

    // 6f. Deterministic WFEVEX1 + CRC32C roundtrip and corruption rejection.
    if (ok)
    {
        char fix_path[PATH_MAX];
        char bad_path[PATH_MAX];
        snprintf(fix_path, sizeof(fix_path), "%s/roundtrip.wfevex", tmp_dir);
        snprintf(bad_path, sizeof(bad_path), "%s/corrupt.wfevex", tmp_dir);
        static const char* const s_names[2] = { "wf_ext_vec_const", "wf_ext_crc_poly" };
        if (!wf_wide_enc_fixture_write(fix_path, BUSTER_WF_ISA_MASK_ZNVER5, insns, count, s_names, 2u))
        {
            fprintf(stderr, "[fixture] FAIL: WFEVEX1 write failed\n");
            ok = false;
        }
        else
        {
            uint64_t r_isa = 0u;
            WfWideEncInsn* r_insns = NULL;
            uint32_t r_cnt = 0u;
            char** r_syms = NULL;
            uint32_t r_scnt = 0u;
            if (!wf_wide_enc_fixture_read(fix_path, &r_isa, &r_insns, &r_cnt, &r_syms, &r_scnt) ||
                r_isa != BUSTER_WF_ISA_MASK_ZNVER5 || r_cnt != count || r_scnt != 2u ||
                memcmp(r_insns, insns, (size_t)count * sizeof(WfWideEncInsn)) != 0 ||
                strcmp(r_syms[0], s_names[0]) != 0 || strcmp(r_syms[1], s_names[1]) != 0)
            {
                fprintf(stderr, "[fixture] FAIL: WFEVEX1 roundtrip mismatch\n");
                ok = false;
            }
            free(r_insns);
            if (r_syms != NULL)
            {
                for (uint32_t si = 0u; si < r_scnt; si += 1u)
                {
                    free(r_syms[si]);
                }
                free(r_syms);
            }

            // Corruption cases: bad magic, bad version, bad CRC32C, truncated payload, nonzero reserved.
            size_t flen = 0u;
            uint8_t* const fbuf = wf_wt_read_file(fix_path, &flen);
            if (ok && fbuf != NULL && flen > sizeof(WfWideEncFixtureHdr) + 8u)
            {
                static const size_t flips[4] = { 0u, 8u, sizeof(WfWideEncFixtureHdr) + 4u, 36u };
                for (uint32_t ci = 0u; ci < 5u && ok; ci += 1u)
                {
                    const size_t wlen = ci == 4u ? (flen - 1u) : flen;
                    if (ci < 4u)
                    {
                        fbuf[flips[ci]] ^= 0x01u;
                    }
                    FILE* const fp = fopen(bad_path, "wb");
                    if (fp != NULL)
                    {
                        (void)fwrite(fbuf, 1u, wlen, fp);
                        (void)fclose(fp);
                    }
                    if (ci < 4u)
                    {
                        fbuf[flips[ci]] ^= 0x01u;
                    }
                    uint64_t bi = 0u;
                    WfWideEncInsn* bin = NULL;
                    uint32_t bc = 0u;
                    char** bsy = NULL;
                    uint32_t bsc = 0u;
                    if (wf_wide_enc_fixture_read(bad_path, &bi, &bin, &bc, &bsy, &bsc))
                    {
                        fprintf(stderr, "[fixture] FAIL: corrupted WFEVEX1 case %u was accepted\n", ci);
                        ok = false;
                        free(bin);
                        if (bsy != NULL)
                        {
                            for (uint32_t si = 0u; si < bsc; si += 1u)
                            {
                                free(bsy[si]);
                            }
                            free(bsy);
                        }
                    }
                }
            }
            free(fbuf);
        }
        (void)unlink(fix_path);
        (void)unlink(bad_path);
    }

    return ok;
}

// ---------------------------------------------------------------------------
// Test Group 7: Negative ISA Feature-Gating & Encoding-Legality Tests
// ---------------------------------------------------------------------------

static bool wf_wt_expect_status(const WfWideEncInsn* insn, uint64_t isa, WfWideEncStatus want, const char* label)
{
    uint8_t buf[64];
    WfWideEncReloc rel[4];
    const WfWideEncResult r = wf_wide_enc_encode_batch(insn, 1u, isa, buf, sizeof(buf), rel, 4u);
    const bool ok = (r.status == want);
    if (!ok)
    {
        fprintf(stderr, "[neg] FAIL: %s expected status=%u got=%u (%s)\n", label, (unsigned)want, (unsigned)r.status,
                r.message != NULL ? r.message : "ok");
    }
    return ok;
}

static bool wf_wt_test_negative_and_isa_gating(void)
{
    bool ok = true;
    // Generic x86-64-v4 MUST reject VBMI, VBMI2, VPCLMULQDQ, PCLMUL (#5525/#5522), and each exact bit enables it!
    const WfWideEncInsn i_vpermb = wf_wt_make_reg(WF_WENC_VPERMB, WF_WENC_VL_512, 0u, false, 16u, 17u, 18u, 0u);
    const WfWideEncInsn i_vpcompb = wf_wt_make_reg(WF_WENC_VPCOMPRESSB, WF_WENC_VL_512, 1u, true, 16u, 0u, 17u, 0u);
    const WfWideEncInsn i_vpclmul = wf_wt_make_reg(WF_WENC_VPCLMULQDQ, WF_WENC_VL_512, 0u, false, 23u, 22u, 21u, 0x11u);
    const WfWideEncInsn i_pclmul = wf_wt_make_reg(WF_WENC_PCLMULQDQ, 0u, 0u, false, 1u, 0u, 2u, 0x01u);
    const WfWideEncInsn i_ymm16 = wf_wt_make_base(WF_WENC_VMOVDQU64_LOAD, WF_WENC_VL_256, 0u, false, false, false, 16u, 0u, 0u, 64, 0u);
    const WfWideEncInsn i_zmm16 = wf_wt_make_base(WF_WENC_VMOVDQU64_LOAD, WF_WENC_VL_512, 0u, false, false, false, 16u, 0u, 0u, 64, 0u);
    const WfWideEncInsn i_cmpeqb = wf_wt_make_reg(WF_WENC_VPCMPEQB, WF_WENC_VL_512, 0u, false, 5u, 16u, 17u, 0u);
    const WfWideEncInsn i_shlx = wf_wt_make_reg(WF_WENC_SHLX64, 0u, 0u, false, 0u, 1u, 2u, 0u);
    const WfWideEncInsn i_kmovb = wf_wt_make_reg(WF_WENC_KMOVB_TO_GPR, 0u, 0u, false, 0u, 0u, 1u, 0u);

    ok = ok && wf_wt_expect_status(&i_vpermb, BUSTER_WF_ISA_MASK_V4, WF_WENC_ERR_ISA_GATED, "vpermb on v4");
    ok = ok && wf_wt_expect_status(&i_vpermb, BUSTER_WF_ISA_MASK_V4 | BUSTER_WF_ISA_AVX512VBMI, WF_WENC_OK, "vpermb on v4+vbmi");
    ok = ok && wf_wt_expect_status(&i_vpcompb, BUSTER_WF_ISA_MASK_V4, WF_WENC_ERR_ISA_GATED, "vpcompressb on v4");
    ok = ok && wf_wt_expect_status(&i_vpcompb, BUSTER_WF_ISA_MASK_V4 | BUSTER_WF_ISA_AVX512VBMI2, WF_WENC_OK, "vpcompressb on v4+vbmi2");
    ok = ok && wf_wt_expect_status(&i_vpclmul, BUSTER_WF_ISA_MASK_V4, WF_WENC_ERR_ISA_GATED, "vpclmulqdq on v4");
    ok = ok && wf_wt_expect_status(&i_vpclmul, BUSTER_WF_ISA_MASK_V4 | BUSTER_WF_ISA_VPCLMULQDQ, WF_WENC_OK, "vpclmulqdq on v4+vpclmul");
    ok = ok && wf_wt_expect_status(&i_pclmul, BUSTER_WF_ISA_MASK_V4, WF_WENC_ERR_ISA_GATED, "pclmulqdq on v4");
    ok = ok && wf_wt_expect_status(&i_pclmul, BUSTER_WF_ISA_MASK_V4 | BUSTER_WF_ISA_PCLMUL, WF_WENC_OK, "pclmulqdq on v4+pclmul");
    ok = ok && wf_wt_expect_status(&i_zmm16, BUSTER_WF_ISA_AVX512F, WF_WENC_OK, "zmm16 on avx512f alone");
    ok = ok && wf_wt_expect_status(&i_ymm16, BUSTER_WF_ISA_AVX512F, WF_WENC_ERR_ISA_GATED, "ymm16 without avx512vl");
    ok = ok && wf_wt_expect_status(&i_ymm16, BUSTER_WF_ISA_AVX512F | BUSTER_WF_ISA_AVX512VL, WF_WENC_OK, "ymm16 with avx512vl");
    ok = ok && wf_wt_expect_status(&i_cmpeqb, BUSTER_WF_ISA_AVX512F, WF_WENC_ERR_ISA_GATED, "vpcmpeqb without avx512bw");
    ok = ok && wf_wt_expect_status(&i_shlx, BUSTER_WF_ISA_MASK_V2, WF_WENC_ERR_ISA_GATED, "shlx on v2");
    ok = ok && wf_wt_expect_status(&i_kmovb, BUSTER_WF_ISA_AVX512F | BUSTER_WF_ISA_AVX512BW, WF_WENC_ERR_ISA_GATED, "kmovb without avx512dq");

    // Legality rejections.
    const WfWideEncInsn n_zk0 = wf_wt_make_base(WF_WENC_VMOVDQU64_LOAD, WF_WENC_VL_512, 0u, true, false, false, 16u, 0u, 0u, 0, 0u);
    const WfWideEncInsn n_zstore = wf_wt_make_base(WF_WENC_VMOVDQU64_STORE, WF_WENC_VL_512, 1u, true, false, false, 16u, 0u, 0u, 0, 0u);
    const WfWideEncInsn n_zcomp_mem = wf_wt_make_base(WF_WENC_VPCOMPRESSD, WF_WENC_VL_512, 1u, true, false, false, 16u, 0u, 0u, 0, 0u);
    const WfWideEncInsn n_zcmp = wf_wt_make_reg(WF_WENC_VPCMPEQB, WF_WENC_VL_512, 1u, true, 5u, 16u, 17u, 0u);
    const WfWideEncInsn n_mclmul = wf_wt_make_reg(WF_WENC_VPCLMULQDQ, WF_WENC_VL_512, 1u, false, 23u, 22u, 21u, 0x11u);
    const WfWideEncInsn n_bcast_mov = wf_wt_make_base(WF_WENC_VMOVDQU64_LOAD, WF_WENC_VL_512, 0u, false, true, false, 16u, 0u, 0u, 0, 0u);
    const WfWideEncInsn n_bcast_reg = (WfWideEncInsn){
        .op = WF_WENC_VPXORQ,
        .vl_mask = wf_wenc_pack_vl_mask(WF_WENC_VL_512, 0u, false, true, false),
        .mode_scale = wf_wenc_pack_mode_scale(WF_WENC_ADDR_REG, 0u, false),
        .dst_or_reg = 16u,
        .vvvv = 16u,
        .base_or_rm = 16u,
    };
    const WfWideEncInsn n_sib_rsp = wf_wt_make_sib(WF_WENC_VMOVDQU64_LOAD, WF_WENC_VL_512, 0u, false, false, false, 16u, 0u, 0u, 4u, 0u, 0, 0u);
    const WfWideEncInsn n_vex_hi = wf_wt_make_reg(WF_WENC_VPMOVMSKB, WF_WENC_VL_256, 0u, false, 0u, 0u, 16u, 0u);
    const WfWideEncInsn n_kreg_hi = wf_wt_make_reg(WF_WENC_KMOVQ_TO_GPR, 0u, 0u, false, 0u, 0u, 8u, 0u);
    const WfWideEncInsn n_bad_op = { .op = WF_WENC_OP_COUNT };
    const WfWideEncInsn n_bad_vl = wf_wt_make_reg(WF_WENC_VPXORQ, 3u, 0u, false, 16u, 16u, 16u, 0u);
    const WfWideEncInsn n_bad_reloc = (WfWideEncInsn){
        .op = WF_WENC_VMOVDQU64_LOAD,
        .vl_mask = wf_wenc_pack_vl_mask(WF_WENC_VL_512, 0u, false, false, false),
        .mode_scale = wf_wenc_pack_mode_scale(WF_WENC_ADDR_BASE, 0u, true),
        .dst_or_reg = 16u,
    };
    const WfWideEncInsn n_store_reg = wf_wt_make_reg(WF_WENC_VMOVDQU64_STORE, WF_WENC_VL_512, 0u, false, 16u, 0u, 17u, 0u);

    ok = ok && wf_wt_expect_status(&n_zk0, BUSTER_WF_ISA_MASK_ZNVER5, WF_WENC_ERR_ZERO_MASK_K0, "{z} with k0");
    ok = ok && wf_wt_expect_status(&n_zstore, BUSTER_WF_ISA_MASK_ZNVER5, WF_WENC_ERR_ZERO_MASK_MEM, "{z} on vmovdqu64 store");
    ok = ok && wf_wt_expect_status(&n_zcomp_mem, BUSTER_WF_ISA_MASK_ZNVER5, WF_WENC_ERR_ZERO_MASK_MEM, "{z} on vpcompressd mem");
    ok = ok && wf_wt_expect_status(&n_zcmp, BUSTER_WF_ISA_MASK_ZNVER5, WF_WENC_ERR_ZERO_MASK_DEST, "{z} on vpcmpeqb");
    ok = ok && wf_wt_expect_status(&n_mclmul, BUSTER_WF_ISA_MASK_ZNVER5, WF_WENC_ERR_MASK_UNSUPPORTED, "mask on vpclmulqdq");
    ok = ok && wf_wt_expect_status(&n_bcast_mov, BUSTER_WF_ISA_MASK_ZNVER5, WF_WENC_ERR_BAD_BROADCAST, "bcast on vmovdqu64");
    ok = ok && wf_wt_expect_status(&n_bcast_reg, BUSTER_WF_ISA_MASK_ZNVER5, WF_WENC_ERR_BAD_BROADCAST, "bcast on reg-reg vpxorq");
    ok = ok && wf_wt_expect_status(&n_sib_rsp, BUSTER_WF_ISA_MASK_ZNVER5, WF_WENC_ERR_SIB_INDEX_RSP, "SIB index rsp");
    ok = ok && wf_wt_expect_status(&n_vex_hi, BUSTER_WF_ISA_MASK_ZNVER5, WF_WENC_ERR_REG_RANGE, "VEX reg >= 16");
    ok = ok && wf_wt_expect_status(&n_kreg_hi, BUSTER_WF_ISA_MASK_ZNVER5, WF_WENC_ERR_REG_RANGE, "kmov reg >= 8");
    ok = ok && wf_wt_expect_status(&n_bad_op, BUSTER_WF_ISA_MASK_ZNVER5, WF_WENC_ERR_BAD_OP, "unknown op");
    ok = ok && wf_wt_expect_status(&n_bad_vl, BUSTER_WF_ISA_MASK_ZNVER5, WF_WENC_ERR_BAD_VL, "bad vl == 3");
    ok = ok && wf_wt_expect_status(&n_bad_reloc, BUSTER_WF_ISA_MASK_ZNVER5, WF_WENC_ERR_BAD_RELOC, "reloc on BASE");
    ok = ok && wf_wt_expect_status(&n_store_reg, BUSTER_WF_ISA_MASK_ZNVER5, WF_WENC_ERR_BAD_ADDR_MODE, "store reg mode");

    const WfWideEncInsn n_bad_ret = {
        .op = WF_WENC_RET,
        .disp = 1,
    };
    ok = ok && wf_wt_expect_status(&n_bad_ret, BUSTER_WF_ISA_MASK_ZNVER5, WF_WENC_ERR_BAD_ADDR_MODE, "RET with nonzero disp");

    // Verify 16-wide VPERMB validation tables match wf_wenc_meta across all 62 opcodes.
    for (uint32_t op = 0u; op < WF_WENC_OP_COUNT && ok; op += 1u)
    {
        const WfWideEncOpMeta* const m = &wf_wenc_meta[op];
        const uint8_t max_vl = (m->flags & BUSTER_WF_WMF_USES_VL) != 0u ? 2u : ((m->flags & BUSTER_WF_WMF_VEX_VL12) != 0u ? 1u : 0u);
        const uint8_t want_vf = BUSTER_WF_WENC_VF(
            max_vl,
            (m->flags & BUSTER_WF_WMF_REG_ONLY) != 0u ? 1u : 0u,
            (m->flags & BUSTER_WF_WMF_MEM_ONLY) != 0u ? 1u : 0u,
            (m->flags & BUSTER_WF_WMF_MASK_OK) != 0u ? 1u : 0u,
            (m->flags & BUSTER_WF_WMF_MASK_DST) != 0u ? 1u : 0u,
            (m->flags & BUSTER_WF_WMF_STORE_MEM) != 0u ? 1u : 0u,
            (m->flags & BUSTER_WF_WMF_BCAST_OK) != 0u ? 1u : 0u);
        static const uint8_t rk_to_rc[6] = {
            BUSTER_WF_WENC_RC_NONE,
            BUSTER_WF_WENC_RC_32,
            BUSTER_WF_WENC_RC_16,
            BUSTER_WF_WENC_RC_16,
            BUSTER_WF_WENC_RC_16,
            BUSTER_WF_WENC_RC_8,
        };
        const uint8_t want_vr = BUSTER_WF_WENC_VR(rk_to_rc[m->reg_kind], rk_to_rc[m->vvvv_kind], rk_to_rc[m->rm_reg_kind]);
        if (wf_wenc_tbl_vflags[op] != want_vf || wf_wenc_tbl_vreg[op] != want_vr ||
            (m->base_isa & ~BUSTER_WF_WENC_ALL_ISA) != 0u)
        {
            fprintf(stderr, "[neg] FAIL: VPERMB validation table mismatch at op=%u\n", op);
            ok = false;
        }
    }

    // Multi-batch (20 insns, lane 19 in batch 1) exact fail_index & bytes_written == 0 checks.
    if (ok)
    {
        WfWideEncInsn multi[20];
        for (uint32_t i = 0u; i < 20u; i += 1u)
        {
            multi[i] = i_zmm16;
        }
        uint8_t mbuf[512];
        multi[19] = n_sib_rsp;
        const WfWideEncResult r1 = wf_wide_enc_encode_batch(multi, 20u, BUSTER_WF_ISA_MASK_ZNVER5, mbuf, sizeof(mbuf), NULL, 0u);
        if (r1.status != WF_WENC_ERR_SIB_INDEX_RSP || r1.fail_index != 19u || r1.bytes_written != 0u)
        {
            fprintf(stderr, "[neg] FAIL: multi-batch legality check status=%u idx=%u bytes=%u\n", (unsigned)r1.status,
                    r1.fail_index, r1.bytes_written);
            ok = false;
        }
        multi[19] = i_vpermb;
        const WfWideEncResult r2 = wf_wide_enc_encode_batch(multi, 20u, BUSTER_WF_ISA_MASK_V4, mbuf, sizeof(mbuf), NULL, 0u);
        if (r2.status != WF_WENC_ERR_ISA_GATED || r2.fail_index != 19u || r2.bytes_written != 0u)
        {
            fprintf(stderr, "[neg] FAIL: multi-batch ISA check status=%u idx=%u bytes=%u\n", (unsigned)r2.status,
                    r2.fail_index, r2.bytes_written);
            ok = false;
        }
    }

    return ok;
}

int main(int argc, char** argv)
{
    int rc = 1;
    const char* clang_bin = "clang";
    const char* llvm_objdump_arg = NULL;
    const char* llvm_readobj_arg = NULL;
    const char* dump_fixture = NULL;
    const char* dump_obj = NULL;
    const char* dump_asm = NULL;
    bool quiet = false;
    bool arg_ok = true;

    for (int i = 1; i < argc && arg_ok; i += 1)
    {
        if (strcmp(argv[i], "--clang") == 0 && i + 1 < argc)
        {
            clang_bin = argv[++i];
        }
        else if (strcmp(argv[i], "--llvm-objdump") == 0 && i + 1 < argc)
        {
            llvm_objdump_arg = argv[++i];
        }
        else if (strcmp(argv[i], "--llvm-readobj") == 0 && i + 1 < argc)
        {
            llvm_readobj_arg = argv[++i];
        }
        else if (strcmp(argv[i], "--dump-fixture") == 0 && i + 1 < argc)
        {
            dump_fixture = argv[++i];
        }
        else if (strcmp(argv[i], "--dump-obj") == 0 && i + 1 < argc)
        {
            dump_obj = argv[++i];
        }
        else if (strcmp(argv[i], "--dump-asm") == 0 && i + 1 < argc)
        {
            dump_asm = argv[++i];
        }
        else if (strcmp(argv[i], "--quiet") == 0)
        {
            quiet = true;
        }
        else if (strcmp(argv[i], "--self-test") == 0)
        {
            // Default behavior.
        }
        else
        {
            fprintf(stderr, "wf_opt_enc_wide_test: unknown option '%s'\n", argv[i]);
            arg_ok = false;
        }
    }

    char tmp_tmpl[PATH_MAX];
    snprintf(tmp_tmpl, sizeof(tmp_tmpl), "/tmp/wf_enc_wide_XXXXXX");
    char* const tmp_dir = arg_ok ? mkdtemp(tmp_tmpl) : NULL;
    if (arg_ok && tmp_dir == NULL)
    {
        fprintf(stderr, "wf_opt_enc_wide_test: mkdtemp failed\n");
        arg_ok = false;
    }

    WfWencFixtureBuf* const fb = arg_ok ? (WfWencFixtureBuf*)malloc(sizeof(WfWencFixtureBuf)) : NULL;
    uint8_t* const text_buf = arg_ok ? (uint8_t*)malloc(BUSTER_WF_WENC_TEST_MAX_BYTES) : NULL;
    WfWideEncReloc* const rel_buf = arg_ok ? (WfWideEncReloc*)malloc(BUSTER_WF_WENC_TEST_MAX_RELOCS * sizeof(WfWideEncReloc)) : NULL;

    if (arg_ok && fb != NULL && text_buf != NULL && rel_buf != NULL)
    {
        wf_wt_build_full_corpus(fb);
        bool ok = !fb->overflowed && fb->count > 300u;
        if (!ok)
        {
            fprintf(stderr, "[corpus] FAIL: fixture buffer overflowed or too small (%u)\n", fb->count);
        }

        WfWideEncResult enc_res;
        memset(&enc_res, 0, sizeof(enc_res));
        if (ok)
        {
            enc_res = wf_wide_enc_encode_batch(
                fb->insns, fb->count, BUSTER_WF_ISA_MASK_ZNVER5, text_buf, BUSTER_WF_WENC_TEST_MAX_BYTES, rel_buf,
                BUSTER_WF_WENC_TEST_MAX_RELOCS);
            if (enc_res.status != WF_WENC_OK || enc_res.stats.lane_overflows != 0u || enc_res.stats.wide_gt8_insns < 150u ||
                enc_res.stats.evex_disp8_hits < 50u || enc_res.stats.evex_disp32_insns < 100u ||
                enc_res.stats.evex_disp0_hits < 10u || enc_res.stats.sib_insns < 30u || enc_res.stats.rip_relocs != 14u ||
                enc_res.relocs_written != 14u)
            {
                fprintf(stderr,
                        "[encode] FAIL: status=%u (%s) insns=%u bytes=%u gt8=%u d0=%u d8=%u d32=%u sib=%u rel=%u ovf=%u\n",
                        (unsigned)enc_res.status, enc_res.message != NULL ? enc_res.message : "ok",
                        enc_res.stats.total_insns, enc_res.bytes_written, enc_res.stats.wide_gt8_insns,
                        enc_res.stats.evex_disp0_hits, enc_res.stats.evex_disp8_hits, enc_res.stats.evex_disp32_insns,
                        enc_res.stats.sib_insns, enc_res.stats.rip_relocs, enc_res.stats.lane_overflows);
                ok = false;
            }
            else
            {
                static const int64_t want_addends[14] = {
                    INT64_C(-4),
                    INT64_C(60),
                    INT64_C(-5),
                    INT64_C(123),
                    INT64_C(-37),
                    INT64_C(11),
                    INT64_C(-2147483652),
                    INT64_C(-2147483652),
                    INT64_C(-2147483649),
                    INT64_C(-2147483648),
                    INT64_C(-2147483653),
                    INT64_C(-2147483649),
                    INT64_C(-2147483653),
                    INT64_C(2147483643),
                };
                for (uint32_t ri = 0u; ri < 14u && ok; ri += 1u)
                {
                    if (rel_buf[ri].addend != want_addends[ri] || rel_buf[ri].reserved != 0u)
                    {
                        fprintf(stderr, "[encode] FAIL: reloc[%u] addend=%lld want=%lld reserved=%u\n", ri,
                                (long long)rel_buf[ri].addend, (long long)want_addends[ri], rel_buf[ri].reserved);
                        ok = false;
                    }
                }
                fb->syms[0].size = enc_res.bytes_written;
            }
        }

        char ours_obj[PATH_MAX];
        char oracle_asm[PATH_MAX];
        char oracle_obj[PATH_MAX];
        char asm_log[PATH_MAX];
        snprintf(ours_obj, sizeof(ours_obj), "%s/ours.o", tmp_dir);
        snprintf(oracle_asm, sizeof(oracle_asm), "%s/oracle.s", tmp_dir);
        snprintf(oracle_obj, sizeof(oracle_obj), "%s/oracle.o", tmp_dir);
        snprintf(asm_log, sizeof(asm_log), "%s/clang_asm.log", tmp_dir);

        if (ok)
        {
            if (!wf_wide_enc_write_elf(ours_obj, text_buf, enc_res.bytes_written, rel_buf, enc_res.relocs_written, fb->syms,
                                       fb->sym_count) ||
                !wf_wide_enc_emit_asm(oracle_asm, fb->insns, fb->count, fb->syms, fb->sym_count, fb->func_starts,
                                      fb->func_count))
            {
                fprintf(stderr, "[parity] FAIL: could not write ELF or ASM oracle\n");
                ok = false;
            }
        }

        if (ok)
        {
            char* av_as[] = {
                (char*)clang_bin, "-c", "-target", "x86_64-unknown-linux-gnu", "-march=znver5", "-x", "assembler",
                oracle_asm, "-o", oracle_obj, NULL,
            };
            if (wf_wt_run_cmd(av_as, asm_log) != 0)
            {
                fprintf(stderr, "[parity] FAIL: clang assembler oracle failed:\n");
                size_t llen = 0u;
                uint8_t* const lb = wf_wt_read_file(asm_log, &llen);
                if (lb != NULL)
                {
                    fwrite(lb, 1u, llen, stderr);
                    free(lb);
                }
                ok = false;
            }
        }

        char objdump_bin[PATH_MAX];
        char readobj_bin[PATH_MAX];
        objdump_bin[0] = '\0';
        readobj_bin[0] = '\0';
        if (ok)
        {
            if (!wf_wt_find_tool(llvm_objdump_arg, clang_bin, "llvm-objdump", objdump_bin, sizeof(objdump_bin)))
            {
                (void)wf_wt_find_tool(NULL, clang_bin, "objdump", objdump_bin, sizeof(objdump_bin));
            }
            (void)wf_wt_find_tool(llvm_readobj_arg, clang_bin, "llvm-readobj", readobj_bin, sizeof(readobj_bin));

            ok = wf_wt_compare_elf_objects(ours_obj, oracle_obj, true);
            if (ok && objdump_bin[0] != '\0')
            {
                ok = wf_wt_compare_objdump(objdump_bin, ours_obj, oracle_obj, tmp_dir, true);
            }
            if (ok && readobj_bin[0] != '\0')
            {
                ok = wf_wt_compare_readobj(readobj_bin, ours_obj, oracle_obj, tmp_dir, true);
            }
        }

        if (ok)
        {
            ok = wf_wt_test_failing_controls(
                text_buf, enc_res.bytes_written, rel_buf, enc_res.relocs_written, fb->syms, fb->sym_count, oracle_obj,
                objdump_bin, readobj_bin, tmp_dir);
        }
        if (ok)
        {
            ok = wf_wt_test_silicon_exec();
        }
        if (ok)
        {
            ok = wf_wt_test_batching_and_guards(
                fb->insns, fb->count, text_buf, enc_res.bytes_written, rel_buf, enc_res.relocs_written, tmp_dir);
        }
        if (ok)
        {
            ok = wf_wt_test_negative_and_isa_gating();
        }

        if (ok && dump_fixture != NULL)
        {
            const char* sym_names[BUSTER_WF_WENC_TEST_MAX_SYMS];
            for (uint32_t i = 0u; i < fb->sym_count; i += 1u)
            {
                sym_names[i] = fb->syms[i].name;
            }
            ok = wf_wide_enc_fixture_write(dump_fixture, BUSTER_WF_ISA_MASK_ZNVER5, fb->insns, fb->count, sym_names,
                                           fb->sym_count);
            if (!ok)
            {
                fprintf(stderr, "wf_opt_enc_wide_test: failed to write fixture '%s'\n", dump_fixture);
            }
        }
        if (ok && dump_obj != NULL)
        {
            ok = wf_wide_enc_write_elf(dump_obj, text_buf, enc_res.bytes_written, rel_buf, enc_res.relocs_written, fb->syms,
                                       fb->sym_count);
            if (!ok)
            {
                fprintf(stderr, "wf_opt_enc_wide_test: failed to write ELF '%s'\n", dump_obj);
            }
        }
        if (ok && dump_asm != NULL)
        {
            ok = wf_wide_enc_emit_asm(dump_asm, fb->insns, fb->count, fb->syms, fb->sym_count, fb->func_starts,
                                      fb->func_count);
            if (!ok)
            {
                fprintf(stderr, "wf_opt_enc_wide_test: failed to write ASM '%s'\n", dump_asm);
            }
        }

        if (ok)
        {
            if (!quiet)
            {
                printf("[wf_opt_enc_wide_test] PASS: insns=%u bytes=%u gt8=%u evex(d0=%u d8=%u d32=%u) "
                       "sib=%u relocs=%u ovf=%u objdump=%s readobj=%s\n",
                       enc_res.stats.total_insns, enc_res.bytes_written, enc_res.stats.wide_gt8_insns,
                       enc_res.stats.evex_disp0_hits, enc_res.stats.evex_disp8_hits, enc_res.stats.evex_disp32_insns,
                       enc_res.stats.sib_insns, enc_res.stats.rip_relocs, enc_res.stats.lane_overflows,
                       objdump_bin[0] != '\0' ? "verified" : "unavailable",
                       readobj_bin[0] != '\0' ? "verified" : "unavailable");
            }
            rc = 0;
        }

        (void)unlink(ours_obj);
        (void)unlink(oracle_asm);
        (void)unlink(oracle_obj);
        (void)unlink(asm_log);
    }

    free(fb);
    free(text_buf);
    free(rel_buf);
    if (tmp_dir != NULL)
    {
        (void)rmdir(tmp_dir);
    }
    return rc;
}
