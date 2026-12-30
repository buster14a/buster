// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Wavefront Stage 5: 16-Wide Branch-Free AVX-512 x86-64 Encoder + Vectorized ELF64 Writer.
#pragma once

#include <buster/compiler/engine.h>

// Section indices in emitted ELF64 ET_REL:
//   0: NULL, 1: .text, 2: .rodata, 3: .data, 4: .bss, 5: .rela.text, 6: .symtab, 7: .strtab, 8: .shstrtab, 9: .comment, 10: .note.GNU-stack
#define BUSTER_WF_SH_TEXT 1u
#define BUSTER_WF_SH_RODATA 2u
#define BUSTER_WF_SH_DATA 3u
#define BUSTER_WF_SH_BSS 4u
#define BUSTER_WF_SH_RELA 5u
#define BUSTER_WF_SH_SYMTAB 6u
#define BUSTER_WF_SH_STRTAB 7u
#define BUSTER_WF_SH_SHSTRTAB 8u
#define BUSTER_WF_SH_COMMENT 9u
#define BUSTER_WF_SH_GNUSTACK 10u
#define BUSTER_WF_SH_COUNT 11u
#define BUSTER_WF_SH_TDATA 12u
#define BUSTER_WF_SH_TBSS 13u

// Section layout offsets shared by wf_build_elf and the slab writev emitter (#5238). Large .rodata, .data and .tdata
// sections (at least BUSTER_WF_DIRECT_SECTION_MIN bytes) are sent straight from their slabs on the file path; memory
// consumers still get a contiguous image.
#define BUSTER_WF_DIRECT_SECTION_MIN 4096u

static inline uint32_t wf_elf_rodata_offset(const WfEngine* eng)
{
    return (64u + eng->text_used + 15u) & ~15u;
}

static inline uint32_t wf_elf_data_offset(const WfEngine* eng)
{
    return (wf_elf_rodata_offset(eng) + eng->rodata_used + 15u) & ~15u;
}

static inline uint32_t wf_elf_tdata_offset(const WfEngine* eng)
{
    return (wf_elf_data_offset(eng) + eng->data_used + 15u) & ~15u;
}

static inline bool wf_elf_section_direct(const WfEngine* eng, bool mapped, uint32_t used)
{
    return !mapped && eng->elf_direct_data && used >= BUSTER_WF_DIRECT_SECTION_MIN;
}

enum WfEncFmt
{
    WF_FMT_RR_SD = 0,
    WF_FMT_IMM32 = 1,   // Handles BOTH unary (len 3/4) AND imm32 (len 7) identically!
    WF_FMT_MEM_DS = 2,
    WF_FMT_CTRL = 3,    // Branch-free RET / LEAVE_RET / JMP / CALL / JCC!
    WF_FMT_PUSHPOP = 4, // Branch-free PUSH_R / POP_R!
    WF_FMT_0F_DS = 5,   // Guarded via bit 7: IMUL_RR / LOAD_DISP8/16 / MOVZX / MOVSX / MOVUPS!
    WF_FMT_RARE = 6,    // Truly rare formats (bit 7 == 1 -> single vpmovmskb guard)!
};

// Unified 1-byte table: len[3:0] | (fmt[2:0] << 4) | rare_bit[7]. Cuts 4x vpermb -> 3x vpermb & 0 branch mispredicts on common ops!
// Every W=1 op (LOAD_DISP32S, LEA_DISP, LEA_RIP, MOVSXD_RR) is emitted with sz=3; every W=0 op has sz<=2 (or ignores v_rex_w).
#define BUSTER_WF_LF(len, fmt) ((uint8_t)((len) | ((fmt) << 4) | (((fmt) >= WF_FMT_RARE) ? 0x80u : 0u)))

static const uint8_t wf_enc_lwfmt[64] __attribute__((aligned(64))) = {
    [WF_MOP_NOP] = BUSTER_WF_LF(0, WF_FMT_RR_SD),          [WF_MOP_LABEL] = BUSTER_WF_LF(0, WF_FMT_RR_SD),
    [WF_MOP_RET] = BUSTER_WF_LF(1, WF_FMT_CTRL),           [WF_MOP_LEAVE_RET] = BUSTER_WF_LF(2, WF_FMT_CTRL),
    [WF_MOP_PUSH_R] = BUSTER_WF_LF(2, WF_FMT_PUSHPOP),     [WF_MOP_POP_R] = BUSTER_WF_LF(2, WF_FMT_PUSHPOP),
    [WF_MOP_MOV_RR] = BUSTER_WF_LF(3, WF_FMT_RR_SD),       [WF_MOP_ADD_RR] = BUSTER_WF_LF(3, WF_FMT_RR_SD),
    [WF_MOP_SUB_RR] = BUSTER_WF_LF(3, WF_FMT_RR_SD),       [WF_MOP_AND_RR] = BUSTER_WF_LF(3, WF_FMT_RR_SD),
    [WF_MOP_OR_RR] = BUSTER_WF_LF(3, WF_FMT_RR_SD),        [WF_MOP_XOR_RR] = BUSTER_WF_LF(3, WF_FMT_RR_SD),
    [WF_MOP_CMP_RR] = BUSTER_WF_LF(3, WF_FMT_RR_SD),       [WF_MOP_TEST_RR] = BUSTER_WF_LF(3, WF_FMT_RR_SD),
    [WF_MOP_IMUL_RR] = BUSTER_WF_LF(4, WF_FMT_0F_DS),      [WF_MOP_NEG_R] = BUSTER_WF_LF(3, WF_FMT_IMM32),
    [WF_MOP_NOT_R] = BUSTER_WF_LF(3, WF_FMT_IMM32),        [WF_MOP_SHL_CL] = BUSTER_WF_LF(3, WF_FMT_IMM32),
    [WF_MOP_SHR_CL] = BUSTER_WF_LF(3, WF_FMT_IMM32),       [WF_MOP_SAR_CL] = BUSTER_WF_LF(3, WF_FMT_IMM32),
    [WF_MOP_SHL_RI] = BUSTER_WF_LF(4, WF_FMT_IMM32),       [WF_MOP_SHR_RI] = BUSTER_WF_LF(4, WF_FMT_IMM32),
    [WF_MOP_SAR_RI] = BUSTER_WF_LF(4, WF_FMT_IMM32),       [WF_MOP_MOV_RI32] = BUSTER_WF_LF(7, WF_FMT_IMM32),
    [WF_MOP_ADD_RI] = BUSTER_WF_LF(7, WF_FMT_IMM32),       [WF_MOP_SUB_RI] = BUSTER_WF_LF(7, WF_FMT_IMM32),
    [WF_MOP_AND_RI] = BUSTER_WF_LF(7, WF_FMT_IMM32),       [WF_MOP_OR_RI] = BUSTER_WF_LF(7, WF_FMT_IMM32),
    [WF_MOP_XOR_RI] = BUSTER_WF_LF(7, WF_FMT_IMM32),       [WF_MOP_CMP_RI] = BUSTER_WF_LF(7, WF_FMT_IMM32),
    [WF_MOP_LOAD_DISP] = BUSTER_WF_LF(7, WF_FMT_MEM_DS),   [WF_MOP_LOAD_DISP8U] = BUSTER_WF_LF(8, WF_FMT_0F_DS),
    [WF_MOP_LOAD_DISP8S] = BUSTER_WF_LF(8, WF_FMT_0F_DS),  [WF_MOP_LOAD_DISP16U] = BUSTER_WF_LF(8, WF_FMT_0F_DS),
    [WF_MOP_LOAD_DISP16S] = BUSTER_WF_LF(8, WF_FMT_0F_DS), [WF_MOP_LOAD_DISP32S] = BUSTER_WF_LF(7, WF_FMT_MEM_DS),
    [WF_MOP_STORE_DISP] = BUSTER_WF_LF(7, WF_FMT_MEM_DS),  [WF_MOP_STORE_DISP8] = BUSTER_WF_LF(7, WF_FMT_MEM_DS),
    [WF_MOP_STORE_DISP16] = BUSTER_WF_LF(8, WF_FMT_RARE),  [WF_MOP_LEA_DISP] = BUSTER_WF_LF(7, WF_FMT_MEM_DS),
    [WF_MOP_LEA_RIP] = BUSTER_WF_LF(7, WF_FMT_MEM_DS),     [WF_MOP_LOAD_RIP] = BUSTER_WF_LF(7, WF_FMT_MEM_DS),
    [WF_MOP_MOVUPS_STORE] = BUSTER_WF_LF(8, WF_FMT_0F_DS), [WF_MOP_ADD_MEM] = BUSTER_WF_LF(7, WF_FMT_MEM_DS),
    [WF_MOP_SUB_MEM] = BUSTER_WF_LF(7, WF_FMT_MEM_DS),     [WF_MOP_AND_MEM] = BUSTER_WF_LF(7, WF_FMT_MEM_DS),
    [WF_MOP_OR_MEM] = BUSTER_WF_LF(7, WF_FMT_MEM_DS),      [WF_MOP_XOR_MEM] = BUSTER_WF_LF(7, WF_FMT_MEM_DS),
    [WF_MOP_CMP_MEM] = BUSTER_WF_LF(7, WF_FMT_MEM_DS),     [WF_MOP_CDQ_IDIV] = BUSTER_WF_LF(5, WF_FMT_RARE),
    [WF_MOP_XOR_DIV] = BUSTER_WF_LF(5, WF_FMT_RARE),       [WF_MOP_SETCC] = BUSTER_WF_LF(8, WF_FMT_RARE),
    [WF_MOP_JCC_REL32] = BUSTER_WF_LF(6, WF_FMT_CTRL),     [WF_MOP_JMP_REL32] = BUSTER_WF_LF(5, WF_FMT_CTRL),
    [WF_MOP_CALL_REL32] = BUSTER_WF_LF(5, WF_FMT_CTRL),    [WF_MOP_CALL_REG] = BUSTER_WF_LF(3, WF_FMT_IMM32),
    [WF_MOP_MOVSXD_RR] = BUSTER_WF_LF(3, WF_FMT_MEM_DS),   [WF_MOP_LEA_SIB] = BUSTER_WF_LF(5, WF_FMT_RARE),
    [WF_MOP_ADD_MI8] = BUSTER_WF_LF(8, WF_FMT_RARE),       [WF_MOP_MOVZX8_RR] = BUSTER_WF_LF(4, WF_FMT_0F_DS),
    [WF_MOP_MOVSX8_RR] = BUSTER_WF_LF(4, WF_FMT_0F_DS),    [WF_MOP_MOVZX16_RR] = BUSTER_WF_LF(4, WF_FMT_0F_DS),
    [WF_MOP_MOVSX16_RR] = BUSTER_WF_LF(4, WF_FMT_0F_DS),   [WF_MOP_IMUL_RI] = BUSTER_WF_LF(7, WF_FMT_IMM32),
};

static const uint8_t wf_enc_len_mask16[16] __attribute__((aligned(16))) = {
    0x00, 0x01, 0x03, 0x07, 0x0f, 0x1f, 0x3f, 0x7f, 0xff,
    0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
};

static const uint32_t wf_enc_interleave_lo[16] __attribute__((aligned(64))) = {
    0, 16, 1, 17, 2, 18, 3, 19, 4, 20, 5, 21, 6, 22, 7, 23,
};

static const uint32_t wf_enc_interleave_hi[16] __attribute__((aligned(64))) = {
    8, 24, 9, 25, 10, 26, 11, 27, 12, 28, 13, 29, 14, 30, 15, 31,
};

static const uint32_t wf_enc_deint_lo[16] __attribute__((aligned(64))) = {
    0, 2, 4, 6, 8, 10, 12, 14, 16, 18, 20, 22, 24, 26, 28, 30,
};

static const uint32_t wf_enc_deint_hi[16] __attribute__((aligned(64))) = {
    1, 3, 5, 7, 9, 11, 13, 15, 17, 19, 21, 23, 25, 27, 29, 31,
};

static const uint8_t wf_enc_op0[64] __attribute__((aligned(64))) = {
    [WF_MOP_RET] = 0xC3,          [WF_MOP_LEAVE_RET] = 0xC9,
    [WF_MOP_PUSH_R] = 0x50,       [WF_MOP_POP_R] = 0x58,        [WF_MOP_MOV_RR] = 0x89,       [WF_MOP_ADD_RR] = 0x01,
    [WF_MOP_SUB_RR] = 0x29,       [WF_MOP_AND_RR] = 0x21,       [WF_MOP_OR_RR] = 0x09,        [WF_MOP_XOR_RR] = 0x31,
    [WF_MOP_CMP_RR] = 0x39,       [WF_MOP_TEST_RR] = 0x85,      [WF_MOP_IMUL_RR] = 0xAF,      [WF_MOP_NEG_R] = 0xF7,
    [WF_MOP_NOT_R] = 0xF7,        [WF_MOP_SHL_CL] = 0xD3,       [WF_MOP_SHR_CL] = 0xD3,       [WF_MOP_SAR_CL] = 0xD3,
    [WF_MOP_SHL_RI] = 0xC1,       [WF_MOP_SHR_RI] = 0xC1,       [WF_MOP_SAR_RI] = 0xC1,       [WF_MOP_MOV_RI32] = 0xC7,
    [WF_MOP_ADD_RI] = 0x81,       [WF_MOP_SUB_RI] = 0x81,       [WF_MOP_AND_RI] = 0x81,       [WF_MOP_OR_RI] = 0x81,
    [WF_MOP_XOR_RI] = 0x81,       [WF_MOP_CMP_RI] = 0x81,       [WF_MOP_LOAD_DISP] = 0x8B,    [WF_MOP_LOAD_DISP8U] = 0xB6,
    [WF_MOP_LOAD_DISP8S] = 0xBE,  [WF_MOP_LOAD_DISP16U] = 0xB7, [WF_MOP_LOAD_DISP16S] = 0xBF, [WF_MOP_LOAD_DISP32S] = 0x63,
    [WF_MOP_STORE_DISP] = 0x89,   [WF_MOP_STORE_DISP8] = 0x88,  [WF_MOP_STORE_DISP16] = 0x89, [WF_MOP_LEA_DISP] = 0x8D,
    [WF_MOP_LEA_RIP] = 0x8D,      [WF_MOP_LOAD_RIP] = 0x8B,     [WF_MOP_MOVUPS_STORE] = 0x11, [WF_MOP_ADD_MEM] = 0x03,
    [WF_MOP_SUB_MEM] = 0x2B,      [WF_MOP_AND_MEM] = 0x23,      [WF_MOP_OR_MEM] = 0x0B,       [WF_MOP_XOR_MEM] = 0x33,
    [WF_MOP_CMP_MEM] = 0x3B,      [WF_MOP_JCC_REL32] = 0x0F,    [WF_MOP_JMP_REL32] = 0xE9,    [WF_MOP_CALL_REL32] = 0xE8,
    [WF_MOP_CALL_REG] = 0xFF,     [WF_MOP_MOVSXD_RR] = 0x63,    [WF_MOP_LEA_SIB] = 0x8D,      [WF_MOP_ADD_MI8] = 0x83,
    [WF_MOP_MOVZX8_RR] = 0xB6,    [WF_MOP_MOVSX8_RR] = 0xBE,    [WF_MOP_MOVZX16_RR] = 0xB7,   [WF_MOP_MOVSX16_RR] = 0xBF,
    [WF_MOP_IMUL_RI] = 0x69,
};

// op1: /r digit shifted <<3 (or modRM base 0x80/0xC0/0x05; or second byte for WF_FMT_CTRL).
static const uint8_t wf_enc_op1[64] __attribute__((aligned(64))) = {
    [WF_MOP_LEAVE_RET] = 0xC3,    [WF_MOP_MOV_RR] = 0xC0,       [WF_MOP_ADD_RR] = 0xC0,       [WF_MOP_SUB_RR] = 0xC0,
    [WF_MOP_AND_RR] = 0xC0,       [WF_MOP_OR_RR] = 0xC0,        [WF_MOP_XOR_RR] = 0xC0,       [WF_MOP_CMP_RR] = 0xC0,
    [WF_MOP_TEST_RR] = 0xC0,      [WF_MOP_IMUL_RR] = 0xC0,      [WF_MOP_NEG_R] = 0xD8,        [WF_MOP_NOT_R] = 0xD0,
    [WF_MOP_SHL_CL] = 0xE0,       [WF_MOP_SHR_CL] = 0xE8,       [WF_MOP_SAR_CL] = 0xF8,       [WF_MOP_SHL_RI] = 0xE0,
    [WF_MOP_SHR_RI] = 0xE8,       [WF_MOP_SAR_RI] = 0xF8,       [WF_MOP_MOV_RI32] = 0xC0,     [WF_MOP_ADD_RI] = 0xC0,
    [WF_MOP_SUB_RI] = 0xE8,       [WF_MOP_AND_RI] = 0xE0,       [WF_MOP_OR_RI] = 0xC8,        [WF_MOP_XOR_RI] = 0xF0,
    [WF_MOP_CMP_RI] = 0xF8,       [WF_MOP_LOAD_DISP] = 0x80,    [WF_MOP_LOAD_DISP8U] = 0x80,  [WF_MOP_LOAD_DISP8S] = 0x80,
    [WF_MOP_LOAD_DISP16U] = 0x80, [WF_MOP_LOAD_DISP16S] = 0x80, [WF_MOP_LOAD_DISP32S] = 0x80, [WF_MOP_STORE_DISP] = 0x80,
    [WF_MOP_STORE_DISP8] = 0x80,  [WF_MOP_STORE_DISP16] = 0x80, [WF_MOP_LEA_DISP] = 0x80,     [WF_MOP_LEA_RIP] = 0x05,
    [WF_MOP_LOAD_RIP] = 0x05,     [WF_MOP_MOVUPS_STORE] = 0x80, [WF_MOP_ADD_MEM] = 0x80,      [WF_MOP_SUB_MEM] = 0x80,
    [WF_MOP_AND_MEM] = 0x80,      [WF_MOP_OR_MEM] = 0x80,       [WF_MOP_XOR_MEM] = 0x80,      [WF_MOP_CMP_MEM] = 0x80,
    [WF_MOP_JCC_REL32] = 0x80,    [WF_MOP_CALL_REG] = 0xD0,     [WF_MOP_MOVSXD_RR] = 0xC0,    [WF_MOP_LEA_SIB] = 0x44,
    [WF_MOP_ADD_MI8] = 0x80,      [WF_MOP_MOVZX8_RR] = 0xC0,    [WF_MOP_MOVSX8_RR] = 0xC0,    [WF_MOP_MOVZX16_RR] = 0xC0,
    [WF_MOP_MOVSX16_RR] = 0xC0,   [WF_MOP_IMUL_RI] = 0xC0,
};

// Static per-opcode compact-encoding flags (#5239) for 1-cycle VPERMB lookup:
// BYTE_DST (bit 2) and BYTE_SRC (bit 6) match dst_ge4 and src_ge4 in reg_b16 = (src<<4)|dst so one
// vptestmb guards PUSH/POP, RARE, NOP/LABEL, STORE_DISP8(spl..dil), and MOVZX8/SX8(spl..dil).
enum WfEncFlag
{
    WF_EF_MEM_DISP = 0x01u,
    WF_EF_SIB_OP = 0x02u,
    WF_EF_BYTE_DST = 0x04u,
    WF_EF_IMM8_ALU = 0x08u,
    WF_EF_MOV_RI = 0x10u,
    WF_EF_NO_DROP_REX = 0x20u,
    WF_EF_BYTE_SRC = 0x40u,
    WF_EF_IMUL_RI = 0x80u,
};

static const uint8_t wf_enc_flags[64] __attribute__((aligned(64))) = {
    [WF_MOP_NOP] = WF_EF_NO_DROP_REX,
    [WF_MOP_LABEL] = WF_EF_NO_DROP_REX,
    [WF_MOP_PUSH_R] = WF_EF_NO_DROP_REX,
    [WF_MOP_POP_R] = WF_EF_NO_DROP_REX,
    [WF_MOP_MOV_RI32] = WF_EF_MOV_RI,
    [WF_MOP_ADD_RI] = WF_EF_IMM8_ALU,
    [WF_MOP_SUB_RI] = WF_EF_IMM8_ALU,
    [WF_MOP_AND_RI] = WF_EF_IMM8_ALU,
    [WF_MOP_OR_RI] = WF_EF_IMM8_ALU,
    [WF_MOP_XOR_RI] = WF_EF_IMM8_ALU,
    [WF_MOP_CMP_RI] = WF_EF_IMM8_ALU,
    [WF_MOP_LOAD_DISP] = WF_EF_MEM_DISP | WF_EF_SIB_OP,
    [WF_MOP_LOAD_DISP8U] = WF_EF_MEM_DISP | WF_EF_SIB_OP,
    [WF_MOP_LOAD_DISP8S] = WF_EF_MEM_DISP | WF_EF_SIB_OP,
    [WF_MOP_LOAD_DISP16U] = WF_EF_MEM_DISP | WF_EF_SIB_OP,
    [WF_MOP_LOAD_DISP16S] = WF_EF_MEM_DISP | WF_EF_SIB_OP,
    [WF_MOP_LOAD_DISP32S] = WF_EF_MEM_DISP | WF_EF_SIB_OP,
    [WF_MOP_STORE_DISP] = WF_EF_MEM_DISP | WF_EF_SIB_OP,
    [WF_MOP_STORE_DISP8] = WF_EF_MEM_DISP | WF_EF_SIB_OP | WF_EF_BYTE_DST,
    [WF_MOP_STORE_DISP16] = WF_EF_MEM_DISP | WF_EF_SIB_OP | WF_EF_NO_DROP_REX,
    [WF_MOP_LEA_DISP] = WF_EF_MEM_DISP | WF_EF_SIB_OP,
    [WF_MOP_MOVUPS_STORE] = WF_EF_MEM_DISP | WF_EF_SIB_OP,
    [WF_MOP_ADD_MEM] = WF_EF_MEM_DISP | WF_EF_SIB_OP,
    [WF_MOP_SUB_MEM] = WF_EF_MEM_DISP | WF_EF_SIB_OP,
    [WF_MOP_AND_MEM] = WF_EF_MEM_DISP | WF_EF_SIB_OP,
    [WF_MOP_OR_MEM] = WF_EF_MEM_DISP | WF_EF_SIB_OP,
    [WF_MOP_XOR_MEM] = WF_EF_MEM_DISP | WF_EF_SIB_OP,
    [WF_MOP_CMP_MEM] = WF_EF_MEM_DISP | WF_EF_SIB_OP,
    [WF_MOP_CDQ_IDIV] = WF_EF_NO_DROP_REX,
    [WF_MOP_XOR_DIV] = WF_EF_NO_DROP_REX,
    [WF_MOP_SETCC] = WF_EF_NO_DROP_REX,
    [WF_MOP_LEA_SIB] = WF_EF_NO_DROP_REX,
    [WF_MOP_ADD_MI8] = WF_EF_SIB_OP | WF_EF_NO_DROP_REX,
    [WF_MOP_MOVZX8_RR] = WF_EF_BYTE_SRC,
    [WF_MOP_MOVSX8_RR] = WF_EF_BYTE_SRC,
    [WF_MOP_IMUL_RI] = WF_EF_IMM8_ALU | WF_EF_IMUL_RI,
};

// Whether a name leads to a certain file. It doesn't if it leads to none. Nobody can say where the kernel doesn't, for a
// directory that may not be searched as an example.
typedef enum WfSameFile
{
    WF_FILE_OTHER,
    WF_FILE_SAME,
    WF_FILE_UNKNOWN,
} WfSameFile;

// Whether stat's error, 0 for none, leaves open which file a name leads to. The three that don't say that it leads to none.
static inline bool wf_is_file_unknown(long error)
{
    return error != 0 && error != -ENOENT && error != -ENOTDIR && error != -ELOOP;
}

BUSTER_WF_COLD_END
static WfSameFile wf_is_file_cold(const char* path, const struct stat* st)
{
    struct stat other;
    const long error = wf_sys_call3(SYS_stat, (long)path, (long)&other, 0);
    const bool same = error == 0 && other.st_dev == st->st_dev && other.st_ino == st->st_ino;
    return same ? WF_FILE_SAME : wf_is_file_unknown(error) ? WF_FILE_UNKNOWN : WF_FILE_OTHER;
}

static inline uint64_t wf_file_id(const struct stat* st)
{
    return (uint64_t)st->st_ino ^ ((uint64_t)st->st_dev << 32);
}

// Whether the file that ST describes is one of those the driver was given to compile, by whatever name. An input whose
// identity isn't noted, in_ids having 0 or being NULL, is asked who it is.
BUSTER_WF_COLD_END
static WfSameFile wf_is_input_cold(const WfEngine* eng, const struct stat* st)
{
    const __m512i id = _mm512_set1_epi64((long long)wf_file_id(st));
    WfSameFile result = WF_FILE_OTHER;
    for (uint32_t i = 0u; i < eng->in_file_count && result != WF_FILE_SAME; i += 8u)
    {
        const __m512i ids = eng->in_ids != NULL ? _mm512_loadu_si512((const void*)(eng->in_ids + i)) : _mm512_setzero_si512();
        uint32_t left = (uint32_t)_mm512_cmpeq_epi64_mask(ids, id) | (uint32_t)_mm512_testn_epi64_mask(ids, ids);
        for (; left != 0u && result != WF_FILE_SAME; left &= left - 1u)
        {
            const uint32_t at = i + (uint32_t)__builtin_ctz(left);
            const WfSameFile same = at < eng->in_file_count ? wf_is_file_cold(eng->in_files[at], st) : WF_FILE_OTHER;
            result = same != WF_FILE_OTHER ? same : result;
        }
    }
    return result;
}

// Direct ftruncate + mmap(MAP_SHARED) ELF output helpers (#5105).
// Uses a 64 MiB PROT_NONE reservation with MAP_FIXED|MAP_SHARED|MAP_POPULATE on existing tmpfs
// files (batched filemap_map_pages, zero anonymous ELF THP, zero write() copy) and chunked
// MADV_POPULATE_WRITE when extending or creating fresh tmpfs unity objects. Non-tmpfs filesystems
// (e.g. btrfs, where per-page page_mkwrite loses to buffered writev), /dev/null, FIFOs, and -o -
// fall back cleanly to the anonymous slab buffer.
BUSTER_WF_COLD
static bool wf_elf_map_ensure_cold(WfEngine* eng, uint32_t need_bytes, uint32_t pop_chunk)
{
    bool ok = false;
    if (eng->elf_map != NULL && need_bytes <= eng->elf_map_cap)
    {
        ok = true;
        if (need_bytes > eng->elf_map_file_size)
        {
            uint32_t new_sz = eng->elf_map_file_size;
            const uint32_t step = 4u << 20;
            if (new_sz < step)
            {
                new_sz = step;
            }
            while (new_sz < need_bytes && new_sz < eng->elf_map_cap)
            {
                new_sz = new_sz <= (eng->elf_map_cap >> 1) ? (new_sz << 1) : eng->elf_map_cap;
            }
            new_sz = (new_sz + 4095u) & ~4095u;
            if (new_sz > eng->elf_map_cap)
            {
                new_sz = eng->elf_map_cap;
            }
            if (ftruncate(eng->elf_map_fd, (off_t)new_sz) == 0)
            {
                eng->elf_map_file_size = new_sz;
                if (new_sz > eng->elf_map_mapped_end)
                {
                    const uint32_t old_end = eng->elf_map_mapped_end;
                    void* const gm = mmap(eng->elf_map + old_end, (size_t)(new_sz - old_end),
                                          PROT_READ | PROT_WRITE, MAP_SHARED | MAP_FIXED,
                                          eng->elf_map_fd, (off_t)old_end);
                    if (gm != MAP_FAILED)
                    {
                        eng->elf_map_mapped_end = new_sz;
                    }
                    else
                    {
                        ok = false;
                    }
                }
            }
            else
            {
                ok = false;
            }
        }
        if (ok && need_bytes > eng->elf_map_pop_end)
        {
            const uint32_t chunk = pop_chunk >= 4096u ? pop_chunk : 4096u;
            uint32_t target = (need_bytes + chunk - 1u) & ~(chunk - 1u);
            if (target > eng->elf_map_file_size)
            {
                target = eng->elf_map_file_size;
            }
            if (target > eng->elf_map_pop_end)
            {
                const uint32_t start = eng->elf_map_pop_end;
                (void)madvise(eng->elf_map + start, (size_t)(target - start), BUSTER_WF_MADV_POPULATE_WRITE);
                eng->elf_map_pop_end = (target + 4095u) & ~4095u;
            }
        }
    }
    return ok;
}

// Where a unit's object starts: that of one that is compiled alone in the memory that it has anyway.
static void wf_elf_start(WfEngine* eng)
{
    const bool window = eng->elf_window_cap != 0u;
    eng->elf_out = window ? eng->elf_window : eng->elf_slab_out;
    eng->elf_out_cap = window ? eng->elf_window_cap : BUSTER_WF_ELF_OUT_BYTES;
    eng->text = eng->elf_out + 64u;
    eng->text_cap = window ? eng->elf_window_cap - 64u : BUSTER_WF_TEXT_MOST;
}

static inline bool wf_elf_is_small(const WfEngine* eng)
{
    return eng->elf_out_cap < BUSTER_WF_ELF_OUT_BYTES;
}

// Gives the object NEED bytes: the tile's place, if the unit is LOWERED and that is enough, or half as much again, or, for a large one,
// all that there are.
BUSTER_WF_PRESERVE_COLD
static void wf_elf_grow_cold(WfEngine* eng, uint64_t need, bool lowered)
{
    uint64_t most = 0u;
    uint8_t* some = lowered ? wf_tile_dead_block(eng, &most) : NULL;
    if (most < need)
    {
        most = need + need / 2u;
        some = most <= BUSTER_WF_ELF_SOME_BYTES ? (uint8_t*)wf_grow_alloc_cold(eng, most) : NULL;
    }
    uint8_t* const to = some != NULL ? some : eng->elf_slab_out;
    memcpy(to, eng->elf_out, 64u + (size_t)eng->text_used);
    if (!lowered && some != NULL)
    {
        // Another look at the text starts there, and takes no more memory.
        eng->elf_window = some;
        eng->elf_window_cap = (uint32_t)most;
    }
    eng->elf_out = to;
    eng->elf_out_cap = some != NULL ? (uint32_t)most : BUSTER_WF_ELF_OUT_BYTES;
    eng->text = eng->elf_out + 64u;
    eng->text_cap = some != NULL ? eng->elf_out_cap - 64u : BUSTER_WF_TEXT_MOST;
}

BUSTER_WF_PRESERVE_COLD
static bool wf_elf_map_grow_text_cold(WfEngine* eng, uint64_t need_text)
{
    bool ok = false;
    const uint64_t max_text = BUSTER_WF_TEXT_MOST;
    if (wf_elf_is_small(eng))
    {
        ok = need_text <= max_text;
        if (ok)
        {
            wf_elf_grow_cold(eng, need_text + 64u, false);
        }
    }
    else if (eng->elf_map != NULL && need_text <= max_text)
    {
        const uint32_t need_file = (uint32_t)(need_text + 64u);
        if (wf_elf_map_ensure_cold(eng, need_file, BUSTER_WF_MMAP_POP_CHUNK))
        {
            uint32_t limit = eng->elf_map_pop_end < eng->elf_map_file_size ? eng->elf_map_pop_end : eng->elf_map_file_size;
            if (limit > (uint32_t)max_text + 64u)
            {
                limit = (uint32_t)max_text + 64u;
            }
            if (limit >= need_file)
            {
                eng->text_cap = limit - 64u;
                ok = true;
            }
        }
    }
    return ok;
}

BUSTER_WF_COLD
static void wf_elf_map_abort_cold(WfEngine* eng, bool unlink_file)
{
    if (eng->elf_map != NULL)
    {
        (void)munmap(eng->elf_map, (size_t)eng->elf_map_cap);
        eng->elf_map = NULL;
    }
    if (eng->elf_map_fd >= 0)
    {
        (void)close(eng->elf_map_fd);
        eng->elf_map_fd = -1;
    }
    if (unlink_file && eng->elf_map_path != NULL)
    {
        (void)unlink(eng->elf_map_path);
    }
    eng->elf_map_path = NULL;
    eng->elf_map_cap = 0u;
    eng->elf_map_mapped_end = 0u;
    eng->elf_map_file_size = 0u;
    eng->elf_map_pop_end = 0u;
    eng->elf_map_built = false;
    eng->elf_map_keep_alive = false;
    eng->elf_map_oversized = false;
    if (eng->elf_slab_out != NULL)
    {
        wf_elf_start(eng);
    }
}

BUSTER_WF_COLD
static bool wf_elf_map_begin_cold(
    WfEngine* eng, const char* out_path, uint32_t initial_reserve,
    bool allow_fresh, bool keep_alive, uint64_t fallback_huge_bytes)
{
    bool ok = false;
    if (out_path != NULL && out_path[0] != '\0' && strcmp(out_path, "-") != 0 &&
        eng->elf_map == NULL && eng->elf_out_cap >= BUSTER_WF_MMAP_ELF_MIN_BYTES)
    {
        int fd = -1;
        bool created_fresh = false;
        if (allow_fresh)
        {
            const long raw = wf_sys_openat_raw(AT_FDCWD, out_path, O_RDWR | O_CREAT | O_EXCL | O_NONBLOCK, 0644);
            if (raw >= 0)
            {
                fd = (int)raw;
                created_fresh = true;
            }
            else if (raw == -EEXIST)
            {
                fd = open(out_path, O_RDWR | O_NONBLOCK);
            }
        }
        else
        {
            fd = open(out_path, O_RDWR | O_NONBLOCK);
        }
        if (fd >= 0)
        {
            struct stat st;
            struct statfs sfs;
            const bool reg_ok = created_fresh || (fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && wf_is_input_cold(eng, &st) == WF_FILE_OTHER);
            if (reg_ok && fstatfs(fd, &sfs) == 0 && (uint64_t)sfs.f_type == BUSTER_WF_TMPFS_MAGIC)
            {
                const uint32_t map_cap = eng->elf_out_cap;
                uint32_t init_cap = initial_reserve < BUSTER_WF_MMAP_ELF_MIN_BYTES ? BUSTER_WF_MMAP_ELF_MIN_BYTES : initial_reserve;
                init_cap = (init_cap + 4095u) & ~4095u;
                if (init_cap > map_cap)
                {
                    init_cap = map_cap;
                }
                const bool reuse_existing = !created_fresh && st.st_size >= (off_t)BUSTER_WF_MMAP_ELF_MIN_BYTES;
                uint32_t file_sz = 0u;
                bool oversized = false;
                bool sized_ok = true;
                if (reuse_existing)
                {
                    if ((uint64_t)st.st_size > (uint64_t)init_cap)
                    {
                        file_sz = init_cap;
                        oversized = true;
                    }
                    else
                    {
                        file_sz = (uint32_t)st.st_size;
                    }
                }
                else if (allow_fresh)
                {
                    if (ftruncate(fd, (off_t)init_cap) == 0)
                    {
                        file_sz = init_cap;
                    }
                    else
                    {
                        sized_ok = false;
                    }
                }
                else
                {
                    sized_ok = false;
                }
                if (sized_ok)
                {
                    uint32_t map_end = (file_sz + 4095u) & ~4095u;
                    if (map_end > map_cap)
                    {
                        map_end = map_cap;
                    }
                    void* const base = mmap(NULL, (size_t)map_cap, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
                    if (base != MAP_FAILED)
                    {
                        const int mflags = MAP_SHARED | MAP_FIXED | (reuse_existing ? MAP_POPULATE : 0);
                        void* const m = mmap(base, (size_t)map_end, PROT_READ | PROT_WRITE, mflags, fd, 0);
                        if (m != MAP_FAILED)
                        {
                            const uint32_t max_text = (24u << 20) + 64u;
                            eng->elf_map = (uint8_t*)base;
                            eng->elf_map_fd = fd;
                            eng->elf_map_path = out_path;
                            eng->elf_map_cap = map_cap;
                            eng->elf_map_mapped_end = map_end;
                            eng->elf_map_file_size = file_sz;
                            eng->elf_map_pop_end = reuse_existing ? map_end : 0u;
                            eng->elf_map_built = false;
                            eng->elf_map_keep_alive = keep_alive;
                            eng->elf_map_oversized = oversized;
                            eng->elf_out = eng->elf_map;
                            eng->text = eng->elf_map + 64u;
                            if (!reuse_existing)
                            {
                                const uint32_t init_pop = file_sz < BUSTER_WF_MMAP_POP_CHUNK ? file_sz : BUSTER_WF_MMAP_POP_CHUNK;
                                (void)wf_elf_map_ensure_cold(eng, init_pop, BUSTER_WF_MMAP_POP_CHUNK);
                            }
                            uint32_t lim = eng->elf_map_pop_end < file_sz ? eng->elf_map_pop_end : file_sz;
                            if (lim > max_text)
                            {
                                lim = max_text;
                            }
                            eng->text_cap = lim - 64u;
                            ok = true;
                        }
                        else
                        {
                            (void)munmap(base, (size_t)map_cap);
                        }
                    }
                }
            }
            if (!ok)
            {
                (void)close(fd);
                if (created_fresh)
                {
                    (void)unlink(out_path);
                }
            }
        }
    }
    if (!ok && fallback_huge_bytes != 0u && eng->elf_slab_out != NULL)
    {
        (void)madvise(eng->elf_slab_out, (size_t)fallback_huge_bytes, MADV_HUGEPAGE);
    }
    return ok;
}

// Room for NEED labels.
static inline __attribute__((always_inline)) bool wf_grow_label_off_cold(WfEngine* eng, uint32_t need)
{
#if BUSTER_WF_CHECK_LABELS
    const uint32_t old_cap = eng->label_off_cap;
#endif
    const bool ok = wf_grow_cold(eng, WF_TABLE_LABEL_OFF, need);
#if BUSTER_WF_CHECK_LABELS
    if (ok)
    {
        memset(eng->label_off + old_cap, 0xff, (size_t)(eng->label_off_cap + 1u - old_cap) * sizeof(uint32_t));
    }
#endif
    return ok;
}

// 16-wide branch-free AVX-512 x86-64 encoder draining AoS 8B mops[] straight into eng->text via 2x VPCOMPRESSB + 2 ZMM stores!
BUSTER_WF_PRESERVE_COLD
static uint32_t wf_encode_flush_sib_cold(
    WfEngine* eng, uint32_t b, uint32_t text_pos, __mmask16 km_sib, __mmask16 km_drop_rex,
    __m512i out_lo, __m512i out_hi, __m128i len_b16, uint32_t* pc_io, uint32_t* rc_io)
{
    uint8_t* const text_base = eng->text;
    WfBranchPatch* const patches = eng->patches;
    WfObjReloc* const relocs = eng->relocs;
    uint32_t pc = *pc_io;
    uint32_t rc = *rc_io;
    uint32_t slo_arr[16] __attribute__((aligned(64)));
    uint32_t shi_arr[16] __attribute__((aligned(64)));
    uint8_t slen_arr[16] __attribute__((aligned(16)));
    _mm512_store_si512((void*)slo_arr, out_lo);
    _mm512_store_si512((void*)shi_arr, out_hi);
    _mm_store_si128((__m128i*)slen_arr, len_b16);
    for (uint32_t lane = 0u; lane < 16u; lane += 1u)
    {
        const uint64_t mop = eng->mops[b + lane];
        const uint32_t lo = (uint32_t)mop;
        const uint32_t imm = (uint32_t)(mop >> 32);
        const uint32_t op = lo & 0x3fu;
        const uint32_t fl = (lo >> 20) & 0xfu;
        const uint32_t insn_off = text_pos;
        uint8_t raw[8];
        memcpy(raw, &slo_arr[lane], 4u);
        memcpy(raw + 4u, &shi_arr[lane], 4u);
        const uint32_t drop_rex = (uint32_t)((km_drop_rex >> lane) & 1u);
        const uint8_t* const insn = raw + drop_rex;
        const uint32_t ilen = slen_arr[lane];
        uint32_t emit_len = ilen;
        if (((km_sib >> lane) & 1u) != 0u)
        {
            const uint32_t mpos = ((op == WF_MOP_LOAD_DISP8U || op == WF_MOP_LOAD_DISP8S ||
                                    op == WF_MOP_LOAD_DISP16U || op == WF_MOP_LOAD_DISP16S ||
                                    op == WF_MOP_MOVUPS_STORE ||
                                    op == WF_MOP_STORE_DISP16) ? 3u : 2u) - drop_rex;
            const uint32_t pre = mpos + 1u;
            memcpy(text_base + text_pos, insn, pre);
            text_base[text_pos + pre] = 0x24u;
            if (ilen > pre)
            {
                memcpy(text_base + text_pos + pre + 1u, insn + pre, ilen - pre);
            }
            emit_len = ilen + 1u;
            text_pos += emit_len;
        }
        else if (ilen != 0u)
        {
            memcpy(text_base + text_pos, insn, ilen);
            text_pos += ilen;
        }
        if ((fl & 7u) != 0u)
        {
            if ((fl & BUSTER_WF_MOP_FLAG_LABEL) != 0u)
            {
                if (BUSTER_UNLIKELY(imm >= eng->label_off_cap &&
                                    (imm >= BUSTER_WF_LABEL_OFF_CAP || !wf_grow_label_off_cold(eng, BUSTER_WF_LABEL_OFF_CAP))))
                {
                    wf_fail_cold(eng, "label capacity exceeded");
                }
                else
                {
                    eng->label_off[imm] = insn_off;
                }
            }
            else if ((fl & BUSTER_WF_MOP_FLAG_BRANCH) != 0u)
            {
                const uint32_t disp_off = insn_off + emit_len - 4u;
                patches[pc++] = (WfBranchPatch){ .text_off = disp_off, .label_id = imm };
            }
            else
            {
                const uint32_t disp_off = insn_off + emit_len - 4u;
                const uint32_t rtype = op == WF_MOP_CALL_REL32 ? R_X86_64_PLT32 : R_X86_64_PC32;
                const bool is_rodata = (op == WF_MOP_LEA_RIP && ((lo >> 16) & 15u) != 0u);
                relocs[rc++] = (WfObjReloc){
                    .offset = disp_off,
                    .sym_idx = is_rodata ? (UINT32_C(0x80000000) | BUSTER_WF_SH_RODATA) : imm,
                    .addend = is_rodata ? ((int32_t)imm - 4) : -4,
                    .type = rtype,
                };
            }
        }
    }
    // The tables have room for 16 behind their end, which the micro-ops after these need again.
    eng->patch_count = pc;
    eng->reloc_count = rc;
    if (BUSTER_UNLIKELY(pc >= eng->patch_cap && !wf_grow_cold(eng, WF_TABLE_PATCH, pc + 1u)))
    {
        wf_fail_cold(eng, "branch patch capacity exceeded");
        pc = eng->patch_cap;
    }
    if (BUSTER_UNLIKELY(rc >= eng->reloc_cap && !wf_grow_cold(eng, WF_TABLE_RELOC, rc + 1u)))
    {
        wf_fail_cold(eng, "relocation capacity exceeded");
        rc = eng->reloc_cap;
    }
    *pc_io = pc;
    *rc_io = rc;
    return text_pos;
}

// Drain buffered raw-byte relocations (#5488) into eng->tls_relocs[] (4 KiB slab, zero merge shifts).
// Uses dedicated label_off slots [BUSTER_WF_RAW_RELOC_LBL_BASE .. BUSTER_WF_LABEL_OFF_CAP) reclaimed on drain,
// so buffered TLS accesses never consume the control-flow eng->label_count budget.
BUSTER_WF_COLD
static void wf_drain_raw_relocs_cold(WfEngine* eng)
{
    const uint32_t raw_cnt = eng->raw_reloc_count;
    eng->raw_reloc_count = 0u;
    if (BUSTER_UNLIKELY(eng->label_count > BUSTER_WF_MAX_LABELS || eng->label_count > eng->label_off_cap ||
                        (raw_cnt != 0u && eng->label_off_cap < BUSTER_WF_LABEL_OFF_CAP)))
    {
        wf_fail_cold(eng, "label capacity exceeded");
    }
    if (raw_cnt != 0u && !eng->failed)
    {
        bool cap_ok = true;
        while (cap_ok && eng->tls_reloc_count + raw_cnt > eng->tls_reloc_cap)
        {
            const uint32_t old_cap = eng->tls_reloc_cap;
            uint32_t ncap = old_cap == 0u ? 512u : (old_cap * 2u);
            if (ncap > BUSTER_WF_MAX_RELOCS || ncap < old_cap)
            {
                ncap = BUSTER_WF_MAX_RELOCS;
            }
            if (ncap <= old_cap)
            {
                cap_ok = false;
            }
            else
            {
                WfObjReloc* const nr = (WfObjReloc*)wf_slab_alloc(&eng->slab, (uint64_t)ncap * sizeof(WfObjReloc), 64u);
                if (nr != NULL)
                {
                    if (eng->tls_reloc_count > 0u)
                    {
                        memcpy(nr, eng->tls_relocs, (size_t)eng->tls_reloc_count * sizeof(WfObjReloc));
                    }
                    eng->tls_relocs = nr;
                    eng->tls_reloc_cap = ncap;
                }
                else
                {
                    cap_ok = false;
                }
            }
        }
        if (cap_ok)
        {
            WfObjReloc* const dst = eng->tls_relocs + eng->tls_reloc_count;
            const WfRawReloc* const raws = eng->raw_relocs;
            uint32_t* const label_off = eng->label_off + BUSTER_WF_RAW_RELOC_LBL_BASE;
            for (uint32_t i = 0u; i < raw_cnt; i += 1u)
            {
                const WfRawReloc rr = raws[i];
                const uint32_t base_off = label_off[i];
#if BUSTER_WF_CHECK_LABELS
                if (base_off == UINT32_MAX)
                {
                    wf_fail_cold(eng, "raw relocation marker label was never placed");
                }
                label_off[i] = UINT32_MAX;
#endif
                dst[i] = (WfObjReloc){
                    .offset = base_off + rr.disp_off,
                    .sym_idx = rr.sym_idx,
                    .addend = rr.addend,
                    .type = rr.type,
                };
            }
            eng->tls_reloc_count += raw_cnt;
        }
        else
        {
            wf_fail_cold(eng, "relocation capacity exceeded");
        }
    }
}

BUSTER_WF_COLD
static void wf_append_tls_relocs_cold(WfEngine* eng)
{
    const uint32_t n = eng->tls_reloc_count;
    eng->tls_reloc_count = 0u;
    if (n != 0u && !eng->failed)
    {
        bool cap_ok = true;
        while (cap_ok && eng->reloc_count + n > eng->reloc_cap)
        {
            cap_ok = wf_grow_cold(eng, WF_TABLE_RELOC, eng->reloc_count + 1u);
        }
        if (cap_ok)
        {
            memcpy(eng->relocs + eng->reloc_count, eng->tls_relocs, (size_t)n * sizeof(WfObjReloc));
            eng->reloc_count += n;
        }
        else
        {
            wf_fail_cold(eng, "relocation capacity exceeded");
        }
    }
}

// Marks the loads of an outside function's address that are only compared with null, as for `!f`, `f == 0` or `if (f)`: the lowering loads the
// address, may hand it on to another register once, and then has a test whose flags a je, jne, sete or setne reads. Nothing reads the register
// again, since it holds an operand, which that test takes off the expression's stack. The exceptions look different:
// - a variable's home, which is one of the registers that a function saves;
// - GNU C's `a ?: b`, which gives the value that it tests, and has an `or` for that (wf_lower_cond_gnu_cold);
// - a `switch`, which compares its value again and again, and loads it from the frame for that;
// - code that comes as raw bytes, such as a conversion to double, which is no test here.
// A later declaration may make the function weak, or the unit may define it, so wf_settle_null_tests decides at the unit's end. The mark is
// REX.B, which the processor ignores in `lea sym(%rip), %reg`.
BUSTER_WF_PRESERVE_END_COLD
static void wf_mark_null_tests(WfEngine* eng)
{
    const uint32_t homes = 1u << WF_REG_RBX | 1u << WF_REG_R12 | 1u << WF_REG_R13 | 1u << WF_REG_R14 | 1u << WF_REG_R15;
    const uint64_t to_any = ~(UINT64_C(15) << 8);
    const __m512i v_what = _mm512_set1_epi64((long long)(to_any & UINT32_MAX)); // all but the register and the symbol
    const __m512i v_load = _mm512_set1_epi64((long long)wf_mop_pack(WF_MOP_LEA_RIP, 3u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_RELOC, 0));
    uint64_t* const mops = eng->mops;
    const uint32_t total = eng->mop_count;
    eng->outside_fns_seen = eng->outside_fns;
    for (uint32_t i = 0u; i < total; i += 32u)
    {
        const uint32_t some = total - i < 32u ? (1u << (total - i)) - 1u : UINT32_MAX;
        const __m512i a = _mm512_maskz_loadu_epi64((__mmask8)some, mops + i);
        const __m512i b = _mm512_maskz_loadu_epi64((__mmask8)(some >> 8), mops + i + 8u);
        const __m512i c = _mm512_maskz_loadu_epi64((__mmask8)(some >> 16), mops + i + 16u);
        const __m512i d = _mm512_maskz_loadu_epi64((__mmask8)(some >> 24), mops + i + 24u);
        const __mmask16 low = _mm512_kunpackb(_mm512_cmpeq_epi64_mask(_mm512_and_si512(b, v_what), v_load), _mm512_cmpeq_epi64_mask(_mm512_and_si512(a, v_what), v_load));
        const __mmask16 high = _mm512_kunpackb(_mm512_cmpeq_epi64_mask(_mm512_and_si512(d, v_what), v_load), _mm512_cmpeq_epi64_mask(_mm512_and_si512(c, v_what), v_load));
        uint32_t left = _mm512_kunpackw(high, low);
        while (left != 0u)
        {
            const uint32_t at = i + (uint32_t)__builtin_ctz(left);
            const WfObjSym* const sym = &eng->syms[mops[at] >> 32];
            uint32_t reg = (uint32_t)(mops[at] >> 8) & 15u;
            uint32_t used = 1u << reg;
            uint32_t next = at + 1u;
            if (next < total && (mops[next] & to_any) == wf_mop_pack(WF_MOP_MOV_RR, 3u, 0u, reg, 0u, 0u, 0))
            {
                reg = (uint32_t)(mops[next] >> 8) & 15u;
                used |= 1u << reg;
                next += 1u;
            }
            if (next + 1u < total && (used & homes) == 0u && sym->shndx == SHN_UNDEF && (sym->type == STT_NOTYPE || sym->type == STT_FUNC))
            {
                const uint32_t user = (uint32_t)mops[next + 1u];
                const uint32_t op = user & 0x3fu;
                const uint32_t cc = user >> 16 & 15u;
                const bool test = mops[next] == wf_mop_pack(WF_MOP_TEST_RR, 3u, reg, reg, 0u, 0u, 0) || mops[next] == wf_mop_pack(WF_MOP_CMP_RI, 3u, reg, 0u, 0u, 0u, 0);
                const bool null = test && (op == WF_MOP_SETCC || op == WF_MOP_JCC_REL32) && (cc == WF_CC_E || cc == WF_CC_NE);
                mops[at] |= null ? UINT64_C(8) << 12 : 0u;
                eng->null_tests += null ? 1u : 0u;
            }
            left &= left - 1u;
        }
    }
}

// How far the encoder can go on from micro-op AT of COUNT, each of which may take nine bytes, with TEXT_POS bytes written: to STOP. Most take
// half of that, so a small object first gets as many as surely fit where it is, and then has room again for others. Otherwise it gets a
// larger place, TEXT. False at the end, or if there is no more room.
BUSTER_WF_PRESERVE_COLD
static bool wf_encode_go_on_cold(WfEngine* eng, uint32_t at, uint32_t count, uint32_t text_pos, uint32_t* stop, uint8_t** text)
{
    bool ok = at < count;
    if (ok)
    {
        const uint32_t left = count - at;
        const uint32_t room = eng->text_cap > text_pos + 64u ? ((eng->text_cap - text_pos - 64u) / 9u) & ~15u : 0u;
        const bool part = wf_elf_is_small(eng) && room >= 256u;
        if (room < left && !part)
        {
            eng->text_used = text_pos;
            ok = wf_elf_map_grow_text_cold(eng, (uint64_t)text_pos + (uint64_t)left * 9u + 64u);
            if (!ok)
            {
                wf_fail_cold(eng, "text section overflow");
            }
        }
        *stop = room < left && part ? at + room : count;
        *text = eng->text;
    }
    return ok;
}

BUSTER_WF_HOT_ENC
static void wf_encode_flush(WfEngine* eng)
{
    bool done = false;
#if BUSTER_WF_ENABLE_TRACE
    // Whatever puts many in for one expression or statement asks for room on the way (wf_maybe_flush_mops, #6968).
    if (BUSTER_UNLIKELY(eng->mop_count > BUSTER_WF_MOP_RING_CAP))
    {
        wf_fail_cold(eng, "the ring of micro-ops overflowed");
        eng->mop_count = 0u; // what lies behind the ring isn't read
    }
#endif
    const uint32_t total = eng->mop_count;
    if (total != 0u)
    {
#if BUSTER_WF_ENABLE_TRACE
        if (BUSTER_UNLIKELY(eng->census != NULL && eng->census->cfg_in_func != 0u))
        {
            wf_census_drain_mops_cold(eng);
        }
        if (BUSTER_UNLIKELY(eng->census != NULL && eng->census->mop_sink != NULL))
        {
            eng->census->mop_sink(eng, BUSTER_WF_MOP_SINK_BATCH, 0u, total);
        }
#endif
        const uint32_t prev_stg = wf_perf_push(eng, WF_STG_ENCODE);
        eng->stats.total_mops += total;
        eng->flush_gen += 1u;
        eng->last_mop = eng->mops[total - 1u];
        if (BUSTER_UNLIKELY(eng->outside_fns != eng->outside_fns_seen))
        {
            wf_mark_null_tests(eng);
        }

        // Pad tail up to a multiple of 16 with WF_MOP_NOP (0 bytes emitted; masked ZMM stores = zero memset@plt!).
        const uint32_t padded = (total + 15u) & ~15u;
        const uint32_t tail_rem = padded - total;
        if (tail_rem != 0u)
        {
            const __m512i vz = _mm512_setzero_si512();
            const __mmask8 km0 = (__mmask8)(tail_rem >= 8u ? 0xffu : ((1u << tail_rem) - 1u));
            _mm512_mask_storeu_epi64((void*)(eng->mops + total), km0, vz);
            if (tail_rem > 8u)
            {
                const __mmask8 km1 = (__mmask8)((1u << (tail_rem - 8u)) - 1u);
                _mm512_mask_storeu_epi64((void*)(eng->mops + total + 8u), km1, vz);
            }
        }

        const __m512i lut_lwfmt = _mm512_load_si512((const void*)wf_enc_lwfmt);
        const __m512i lut_op0 = _mm512_load_si512((const void*)wf_enc_op0);
        const __m512i lut_op1 = _mm512_load_si512((const void*)wf_enc_op1);
        const __m512i lut_flags = _mm512_load_si512((const void*)wf_enc_flags);
        const __m512i v_ilo = _mm512_load_si512((const void*)wf_enc_interleave_lo);
        const __m512i v_ihi = _mm512_load_si512((const void*)wf_enc_interleave_hi);
        const __m512i v_dlo_idx = _mm512_load_si512((const void*)wf_enc_deint_lo);
        const __m512i v_dhi_idx = _mm512_load_si512((const void*)wf_enc_deint_hi);
        const __m128i lut_lmask = _mm_load_si128((const __m128i*)wf_enc_len_mask16);
        const __m512i v_rex_base = _mm512_set1_epi32(0x40);

        uint32_t text_pos = eng->text_used;
        WfBranchPatch* patches = eng->patches;
        WfObjReloc* relocs = eng->relocs;
        uint32_t patch_cap = eng->patch_cap;
        uint32_t reloc_cap = eng->reloc_cap;
        uint32_t pc = eng->patch_count;
        uint32_t rc = eng->reloc_count;
        if (BUSTER_UNLIKELY(eng->label_count > eng->label_off_cap &&
                            (eng->label_off_cap >= BUSTER_WF_LABEL_OFF_CAP || !wf_grow_label_off_cold(eng, eng->label_count))))
        {
            wf_fail_cold(eng, "label capacity exceeded");
            eng->mop_count = 0u;
            wf_perf_pop(eng, prev_stg);
            done = true;
        }

        if (!done)
        {
            uint8_t* text_base = eng->text;
            // Where the loop stops first: nowhere, or at once, to find out how far there is room.
            uint32_t stop = (uint64_t)text_pos + (uint64_t)padded * 9u + 64u <= (uint64_t)eng->text_cap ? padded : 0u;
            uint32_t* const restrict label_off = eng->label_off;
            const __m512i v_dummy_lbl = _mm512_set1_epi32((int)eng->label_off_cap);
            for (uint32_t b = 0u; b < stop || wf_encode_go_on_cold(eng, b, padded, text_pos, &stop, &text_base); b += 16u)
            {
                const __m512i m0 = _mm512_load_si512((const void*)(eng->mops + b));
                const __m512i m1 = _mm512_load_si512((const void*)(eng->mops + b + 8u));
                const __m512i v_lo = _mm512_permutex2var_epi32(m0, v_dlo_idx, m1);
                const __m512i v_imm_raw = _mm512_permutex2var_epi32(m0, v_dhi_idx, m1);

                // VPERMB ignores index bits [7:6], so feed raw_b16 directly (zero hot-path op_b16!).
                const __m128i raw_b16 = _mm512_cvtepi32_epi8(v_lo);
                const __m512i op_z = _mm512_zextsi128_si512(raw_b16);
                const __m128i lwfmt_b16 = _mm512_castsi512_si128(_mm512_permutexvar_epi8(op_z, lut_lwfmt));
                __m128i op0_b16 = _mm512_castsi512_si128(_mm512_permutexvar_epi8(op_z, lut_op0));
                __m128i op1_b16 = _mm512_castsi512_si128(_mm512_permutexvar_epi8(op_z, lut_op1));
                const __m128i flags_b16 = _mm512_castsi512_si128(_mm512_permutexvar_epi8(op_z, lut_flags));

                const __m128i fmt_b16 = _mm_and_si128(lwfmt_b16, _mm_set1_epi8(0x70));
                const __mmask16 km_raw = _mm512_test_epi32_mask(v_lo, _mm512_set1_epi32(BUSTER_WF_MOP_FLAG_RAW << 20));
                const __m128i raw_len16 = _mm512_cvtepi32_epi8(_mm512_and_si512(_mm512_srli_epi32(v_lo, 16), _mm512_set1_epi32(7)));
                __m128i len_b16 = _mm_mask_mov_epi8(_mm_and_si128(lwfmt_b16, _mm_set1_epi8(0x0f)), km_raw, raw_len16);

                // A register contributes to both the REX and ModRM bytes. Choose
                // operand roles first, then place all four pieces with two permutes.
                const __m512i rm_slots = _mm512_setr_epi32(
                    0x00000, 0x10000, 0x20000, 0x30000, 0x40000, 0x50000, 0x60000, 0x70000,
                    0x00001, 0x10001, 0x20001, 0x30001, 0x40001, 0x50001, 0x60001, 0x70001);
                const __m512i reg_slots = _mm512_setr_epi32(
                    0x000000, 0x080000, 0x100000, 0x180000, 0x200000, 0x280000, 0x300000, 0x380000,
                    0x000004, 0x080004, 0x100004, 0x180004, 0x200004, 0x280004, 0x300004, 0x380004);
                const __m512i d_idx = _mm512_srli_epi32(v_lo, 8);
                const __m512i s_idx = _mm512_srli_epi32(v_lo, 12);
                // Every REX.W=1 op has sz=3 (bit 6 = 1); every REX.W=0 op using v_rex_w has sz=2 (bit 6 = 0).
                const __m512i v_rex_w = _mm512_ternarylogic_epi32(v_rex_base, _mm512_srli_epi32(v_lo, 3), _mm512_set1_epi32(8), 0xF8);

                const __mmask16 km_zero_imm = _mm512_test_epi32_mask(v_lo, _mm512_set1_epi32((BUSTER_WF_MOP_FLAG_RELOC | BUSTER_WF_MOP_FLAG_BRANCH) << 20));
                const __m512i v_imm = _mm512_maskz_mov_epi32(_knot_mask16(km_zero_imm), v_imm_raw);
                const __m512i v_imm_sh24 = _mm512_slli_epi32(v_imm, 24);

                // Branch-free XMM compact narrowing (#5239) driven by 1-cycle VPERMB wf_enc_flags:
                //   - disp0 (Mod=00, excluding base&7==5 rbp/r13) and disp8 (Mod=01, [-128,127] + rbp/r13+0).
                //   - ALU/CMP/IMUL imm8 (0x81->0x83, 0x69->0x6B; flushed prologue `sub rsp, >=256` never narrows).
                //   - MOV_RI32 r, 0 -> XOR r32, r32 (0x31, W=0; Wavefront never holds live EFLAGS across MOV_RI32).
                const __m128i v_40_b16 = _mm_set1_epi8(0x40);
                const __m128i reg_b16 = _mm512_cvtepi32_epi8(_mm512_srli_epi32(v_lo, 8));
                const __mmask16 km_imm8 = _mm512_cmpeq_epi32_mask(_mm512_srai_epi32(v_imm_sh24, 24), v_imm);
                const __mmask16 km_zero = _mm512_testn_epi32_mask(v_imm, v_imm);
                const __mmask16 km_mem_disp = _mm_test_epi8_mask(flags_b16, _mm_set1_epi8((char)WF_EF_MEM_DISP));
                const __mmask16 km_rm5 = _mm_mask_cmpeq_epi8_mask(km_mem_disp, _mm_and_si128(reg_b16, _mm_set1_epi8(0x70)), _mm_set1_epi8(0x50));
                const __mmask16 km_d0 = _kandn_mask16(km_rm5, _kand_mask16(km_mem_disp, km_zero));
                const __mmask16 km_d8 = _kandn_mask16(km_d0, _kand_mask16(km_mem_disp, km_imm8));
                const __mmask16 km_alu8 = _mm_mask_test_epi8_mask(km_imm8, flags_b16, _mm_set1_epi8((char)WF_EF_IMM8_ALU));
                const __mmask16 km_mov0 = _mm_mask_test_epi8_mask(km_zero, flags_b16, _mm_set1_epi8((char)WF_EF_MOV_RI));

                op0_b16 = _mm_mask_add_epi8(op0_b16, km_alu8, op0_b16, _mm_set1_epi8(2));
                op0_b16 = _mm_mask_mov_epi8(op0_b16, km_mov0, _mm_set1_epi8(0x31));
                op1_b16 = _mm_maskz_mov_epi8(_knot_mask16(km_d0), op1_b16);
                op1_b16 = _mm_mask_mov_epi8(op1_b16, km_d8, v_40_b16);
                len_b16 = _mm_mask_sub_epi8(len_b16, _kor_mask16(km_d8, km_alu8), len_b16, _mm_set1_epi8(3));
                len_b16 = _mm_mask_sub_epi8(len_b16, _kor_mask16(km_d0, km_mov0), len_b16, _mm_set1_epi8(4));

                const __m512i v_op0 = _mm512_cvtepu8_epi32(op0_b16);
                const __m512i v_op1 = _mm512_cvtepu8_epi32(op1_b16);
                const __m512i v_op0_sh8 = _mm512_slli_epi32(v_op0, 8);
                const __m512i v_op1_sh16 = _mm512_slli_epi32(v_op1, 16);

                const __mmask16 km_mem = _mm_cmpeq_epi8_mask(fmt_b16, _mm_set1_epi8(WF_FMT_MEM_DS << 4));
                const __mmask16 km_ext = _mm_cmpeq_epi8_mask(fmt_b16, _mm_set1_epi8(WF_FMT_0F_DS << 4));
                const __mmask16 km_imm = _mm_cmpeq_epi8_mask(fmt_b16, _mm_set1_epi8(WF_FMT_IMM32 << 4));
                const __mmask16 km_dup = _kor_mask16(_mm_movepi8_mask(flags_b16), km_mov0);
                const __mmask16 biased = _mm_movepi8_mask(lwfmt_b16);
                const __mmask16 reverse = km_mem | km_ext | biased;
                const __m512i rm = _mm512_mask_blend_epi32(reverse, d_idx, s_idx);
                const __m512i r = _mm512_maskz_mov_epi32((__mmask16)~km_imm | km_dup,
                                                        _mm512_mask_blend_epi32(reverse | km_dup, s_idx, d_idx));
                const __m512i rm_bits = _mm512_permutexvar_epi32(rm, rm_slots);
                const __m512i reg_bits = _mm512_permutexvar_epi32(r, reg_slots);
                const __m512i prefix = _mm512_mask_mov_epi32(v_rex_w, km_mov0, v_rex_base);
                const __m512i rr = _mm512_ternarylogic_epi32(prefix, rm_bits, reg_bits, 0xfe);
                const __m512i form = _mm512_ternarylogic_epi32(rr, v_op0_sh8, v_op1_sh16, 0xfe);
                __m512i out_lo = _mm512_or_si512(form, v_imm_sh24);
                __m512i out_hi = _mm512_srli_epi32(v_imm, 8);
                const __m512i mod = _mm512_and_si512(form, _mm512_set1_epi32(0xffff00));
                const __m512i head = _mm512_ternarylogic_epi32(_mm512_set1_epi32(0x0f00), rr, _mm512_set1_epi32(255), 0xf8);
                out_lo = _mm512_mask_or_epi32(out_lo, km_ext, head, _mm512_slli_epi32(mod, 8));
                out_hi = _mm512_mask_mov_epi32(out_hi, km_ext, v_imm);

                const __mmask16 km_ctrl = _mm_cmpeq_epi8_mask(fmt_b16, _mm_set1_epi8(WF_FMT_CTRL << 4));
                const __m512i ctrl = _mm512_ternarylogic_epi32(v_op1, _mm512_srli_epi32(v_lo, 16), _mm512_set1_epi32(15), 0xf8);
                out_lo = _mm512_mask_or_epi32(out_lo, km_ctrl, v_op0, _mm512_slli_epi32(ctrl, 8));
                const __mmask16 km_pp = _mm_cmpeq_epi8_mask(fmt_b16, _mm_set1_epi8(WF_FMT_PUSHPOP << 4));
                const __m512i push = _mm512_setr_epi32(0x40, 0x140, 0x240, 0x340, 0x440, 0x540, 0x640, 0x740,
                                                        0x41, 0x141, 0x241, 0x341, 0x441, 0x541, 0x641, 0x741);
                out_lo = _mm512_mask_or_epi32(out_lo, km_pp, v_op0_sh8, _mm512_permutexvar_epi32(d_idx, push));

                // Single-bit VPMOVMSKB guard for rare formats + single-vptestmb bare REX 0x40 omission off byte 0 of out_lo!
                // keep_mask_b16 aligns bit 5 (NO_DROP_REX), bit 2 (STORE_DISP8 dst 4..7), and bit 6 (MOVZX8/SX8 src 4..7).
                const uint32_t rare_bits = (uint32_t)_mm_movemask_epi8(lwfmt_b16);
                const __mmask16 km_is_40 = _mm_cmpeq_epi8_mask(_mm512_cvtepi32_epi8(out_lo), v_40_b16);
                const __m128i keep_mask_b16 = _mm_or_si128(_mm_and_si128(reg_b16, _mm_set1_epi8(0x44)), _mm_set1_epi8((char)WF_EF_NO_DROP_REX));
                const __mmask16 km_drop_rex = _kandn_mask16(
                    _kor_mask16(km_raw, _mm_mask_test_epi8_mask(km_is_40, flags_b16, keep_mask_b16)), km_is_40);
                const __m128i v_one_b16 = _mm_set1_epi8(1);
                const __m128i mask16_full = _mm_shuffle_epi8(lut_lmask, len_b16);
                const __m128i mask16 = _mm_mask_subs_epu8(mask16_full, km_drop_rex, mask16_full, v_one_b16);
                len_b16 = _mm_mask_subs_epu8(len_b16, km_drop_rex, len_b16, v_one_b16);
                const uint64_t km0 = (uint64_t)_mm_cvtsi128_si64(mask16);
                const uint64_t km1 = (uint64_t)_mm_extract_epi64(mask16, 1);

                // The index byte and both copies of a SETcc destination are permutations
                // of 16 register numbers. Materialize their byte positions in one lookup.
                const __m128i op_b16 = _mm_and_si128(raw_b16, _mm_set1_epi8(0x3f));
                const __mmask16 km_lea = _mm_cmpeq_epi8_mask(op_b16, _mm_set1_epi8(WF_MOP_LEA_SIB));
                const __mmask16 km_setcc = _mm_cmpeq_epi8_mask(op_b16, _mm_set1_epi8(WF_MOP_SETCC));
                const __m512i lea_table = _mm512_setr_epi32(
                    (int)0x00448d48u, (int)0x08448d48u, (int)0x10448d48u, (int)0x18448d48u,
                    (int)0x20448d48u, (int)0x28448d48u, (int)0x30448d48u, (int)0x38448d48u,
                    (int)0x00448d4au, (int)0x08448d4au, (int)0x10448d4au, (int)0x18448d4au,
                    (int)0x20448d4au, (int)0x28448d4au, (int)0x30448d4au, (int)0x38448d4au);
                const __m512i set_table = _mm512_setr_epi32(
                    (int)0xc0b60f40u, (int)0xc9b60f40u, (int)0xd2b60f40u, (int)0xdbb60f40u,
                    (int)0xe4b60f40u, (int)0xedb60f40u, (int)0xf6b60f40u, (int)0xffb60f40u,
                    (int)0xc0b60f45u, (int)0xc9b60f45u, (int)0xd2b60f45u, (int)0xdbb60f45u,
                    (int)0xe4b60f45u, (int)0xedb60f45u, (int)0xf6b60f45u, (int)0xffb60f45u);
                const __m512i index = _mm512_permutexvar_epi32(_mm512_srli_epi32(v_lo, 16), lea_table);
                const __m512i base = _mm512_ternarylogic_epi32(reg_bits, rm_bits, _mm512_set1_epi32(1), 0xf8);
                const __m512i scale = _mm512_and_si512(_mm512_slli_epi32(v_lo, 24), _mm512_set1_epi32((int)0xc0000000u));
                const __m512i addressing = _mm512_ternarylogic_epi32(base, scale, _mm512_slli_epi32(_mm512_and_si512(rm_bits, _mm512_set1_epi32(0x70000)), 8), 0xfe);
                out_lo = _mm512_mask_or_epi32(out_lo, km_lea, index, addressing);
                out_hi = _mm512_mask_mov_epi32(out_hi, km_lea, _mm512_setzero_si512());
                const __m512i cc = _mm512_and_si512(v_lo, _mm512_set1_epi32(15 << 16));
                const __m512i dd = _mm512_permutexvar_epi32(_mm512_srli_epi32(v_lo, 8), set_table);
                const __m512i setmod = _mm512_permutexvar_epi32(d_idx, _mm512_setr_epi32(
                    0x00000000, 0x01000000, 0x02000000, 0x03000000, 0x04000000, 0x05000000, 0x06000000, 0x07000000,
                    0x00000001, 0x01000001, 0x02000001, 0x03000001, 0x04000001, 0x05000001, 0x06000001, 0x07000001));
                const __m512i cc_rex = _mm512_or_si512(cc, setmod);
                out_lo = _mm512_mask_or_epi32(out_lo, km_setcc, cc_rex, _mm512_set1_epi32((int)0xc0900f40u));
                out_hi = _mm512_mask_mov_epi32(out_hi, km_setcc, dd);
                const __mmask16 km_rare = (__mmask16)rare_bits & ~(km_lea | km_setcc);
                if (BUSTER_UNLIKELY(km_rare != 0u))
                {
                    const __m512i v_slo = _mm512_and_si512(s_idx, _mm512_set1_epi32(7));
                    const __m512i v_shi = _mm512_and_si512(rm_bits, _mm512_set1_epi32(1));
                    const __m512i v_aux = _mm512_and_si512(_mm512_srli_epi32(v_lo, 16), _mm512_set1_epi32(15));
                    const __mmask16 km_s16 = _mm_cmpeq_epi8_mask(op_b16, _mm_set1_epi8(WF_MOP_STORE_DISP16));
                    out_lo = _mm512_mask_or_epi32(out_lo, km_s16, _mm512_slli_epi32(form, 8), _mm512_set1_epi32(0x66));
                    out_hi = _mm512_mask_mov_epi32(out_hi, km_s16, v_imm);

                    const __mmask16 km_ami8 = _mm_cmpeq_epi8_mask(op_b16, _mm_set1_epi8(WF_MOP_ADD_MI8));
                    const __m512i a_rex = _mm512_or_si512(v_rex_w, v_shi);
                    const __m512i a_mrm = _mm512_or_si512(_mm512_set1_epi32(0x80), v_slo);
                    const __m512i a_imm8 = _mm512_and_si512(
                        _mm512_sub_epi32(_mm512_xor_si512(v_aux, _mm512_set1_epi32(8)), _mm512_set1_epi32(8)),
                        _mm512_set1_epi32(0xff));
                    const __m512i a_lo = _mm512_ternarylogic_epi32(
                        _mm512_or_si512(a_rex, _mm512_set1_epi32(0x83 << 8)),
                        _mm512_slli_epi32(a_mrm, 16), v_imm_sh24, 0xFE);
                    const __m512i a_hi = _mm512_or_si512(out_hi, _mm512_slli_epi32(a_imm8, 24));
                    out_lo = _mm512_mask_mov_epi32(out_lo, km_ami8, a_lo);
                    out_hi = _mm512_mask_mov_epi32(out_hi, km_ami8, a_hi);

                    const __mmask16 km_div = km_rare & ~(km_s16 | km_ami8);
                    if (BUSTER_UNLIKELY(km_div != 0))
                    {
                        const __mmask16 km_idiv = _mm_cmpeq_epi8_mask(op_b16, _mm_set1_epi8(WF_MOP_CDQ_IDIV));
                        const __m512i d_lo = _mm512_or_si512(
                            v_rex_w,
                            _mm512_or_si512(_mm512_set1_epi32(0x99 << 8),
                                            _mm512_or_si512(_mm512_slli_epi32(_mm512_or_si512(v_rex_w, v_shi), 16), _mm512_set1_epi32((int)(0xF7u << 24)))));
                        const __m512i d_hi = _mm512_or_si512(_mm512_set1_epi32(0xF8), v_slo);
                        out_lo = _mm512_mask_mov_epi32(out_lo, km_idiv, d_lo);
                        out_hi = _mm512_mask_mov_epi32(out_hi, km_idiv, d_hi);

                        const __mmask16 km_udiv = _mm_cmpeq_epi8_mask(op_b16, _mm_set1_epi8(WF_MOP_XOR_DIV));
                        const __m512i u_lo = _mm512_or_si512(
                            _mm512_set1_epi32(0xD231),
                            _mm512_or_si512(_mm512_slli_epi32(_mm512_or_si512(v_rex_w, v_shi), 16), _mm512_set1_epi32((int)(0xF7u << 24))));
                        const __m512i u_hi = _mm512_or_si512(_mm512_set1_epi32(0xF0), v_slo);
                        out_lo = _mm512_mask_mov_epi32(out_lo, km_udiv, u_lo);
                        out_hi = _mm512_mask_mov_epi32(out_hi, km_udiv, u_hi);
                    }
                }

                // Inline raw MicroOp lanes (op=WF_MOP_NOP, flags=RAW, aux=1..4, imm=raw bytes) -> 1 masked move, ZERO flushes!
                out_lo = _mm512_mask_mov_epi32(out_lo, km_raw, v_imm_raw);

                // x86-64 ModRM rm==4 (RSP/R12) on base+disp memory ops requires a mandatory SIB byte 0x24 after ModRM!
                const __mmask16 km_sib_op = _mm_test_epi8_mask(flags_b16, _mm_set1_epi8((char)WF_EF_SIB_OP));
                const __mmask16 km_sib = _mm_mask_cmpeq_epi8_mask(km_sib_op, _mm_and_si128(reg_b16, _mm_set1_epi8(0x70)), v_40_b16);
                if (BUSTER_UNLIKELY(km_sib != 0))
                {
                    text_pos = wf_encode_flush_sib_cold(eng, b, text_pos, km_sib, km_drop_rex, out_lo, out_hi, len_b16, &pc, &rc);
                    patches = eng->patches;
                    patch_cap = eng->patch_cap;
                    relocs = eng->relocs;
                    reloc_cap = eng->reloc_cap;
                    continue;
                }

                // Pack all 16 variable-length x86-64 encodings in-register via 2x VPERMT2D + 2x VPCOMPRESSB -> ONLY 2 ZMM stores!
                const __m512i w0 = _mm512_permutex2var_epi32(out_lo, v_ilo, out_hi);
                const __m512i w1 = _mm512_permutex2var_epi32(out_lo, v_ihi, out_hi);
                const __m512i p0 = _mm512_maskz_compress_epi8((__mmask64)km0, w0);
                const __m512i p1 = _mm512_maskz_compress_epi8((__mmask64)km1, w1);
                const uint32_t n0 = (uint32_t)__builtin_popcountll(km0);
                const uint32_t n1 = (uint32_t)__builtin_popcountll(km1);

                uint8_t* const dst = text_base + text_pos;
                _mm512_storeu_si512((void*)dst, p0);
                _mm512_storeu_si512((void*)(dst + n0), p1);

                // Calculate all byte positions once for labels, branch patches and relocations.
                const __m128i ps1 = _mm_add_epi8(len_b16, _mm_slli_si128(len_b16, 1));
                const __m128i ps2 = _mm_add_epi8(ps1, _mm_slli_si128(ps1, 2));
                const __m128i ps3 = _mm_add_epi8(ps2, _mm_slli_si128(ps2, 4));
                const __m128i inc_b16 = _mm_add_epi8(ps3, _mm_slli_si128(ps3, 8));
                const __m128i exc_b16 = _mm_slli_si128(inc_b16, 1);
                const __m512i v_off = _mm512_add_epi32(_mm512_set1_epi32((int)text_pos), _mm512_cvtepu8_epi32(exc_b16));

                // 1. Label offsets, four without a branch: a lane without a label writes the slot behind the last one.
                const __mmask16 km_lbl_raw = _mm512_test_epi32_mask(v_lo, _mm512_set1_epi32(BUSTER_WF_MOP_FLAG_LABEL << 20));
                const __mmask16 km_lbl = _mm512_mask_cmplt_epu32_mask(km_lbl_raw, v_imm_raw, v_dummy_lbl);
                if (BUSTER_UNLIKELY(km_lbl != km_lbl_raw))
                {
                    wf_fail_cold(eng, "label capacity exceeded");
                }
                const __m512i lids = _mm512_mask_compress_epi32(v_dummy_lbl, km_lbl, v_imm_raw);
                const __m512i loffs = _mm512_maskz_compress_epi32(km_lbl, v_off);
                const __m128i lid4 = _mm512_castsi512_si128(lids);
                const __m128i loff4 = _mm512_castsi512_si128(loffs);
                const uint64_t lid01 = (uint64_t)_mm_cvtsi128_si64(lid4);
                const uint64_t lid23 = (uint64_t)_mm_extract_epi64(lid4, 1);
                const uint64_t loff01 = (uint64_t)_mm_cvtsi128_si64(loff4);
                const uint64_t loff23 = (uint64_t)_mm_extract_epi64(loff4, 1);
                label_off[(uint32_t)lid01] = (uint32_t)loff01;
                label_off[lid01 >> 32] = (uint32_t)(loff01 >> 32);
                label_off[(uint32_t)lid23] = (uint32_t)loff23;
                label_off[lid23 >> 32] = (uint32_t)(loff23 >> 32);
                const uint32_t n_lbl = (uint32_t)__builtin_popcount((uint32_t)km_lbl);
                if (BUSTER_UNLIKELY(n_lbl > 4u))
                {
                    uint32_t ids[16];
                    uint32_t offs[16];
                    _mm512_storeu_si512((void*)ids, lids);
                    _mm512_storeu_si512((void*)offs, loffs);
                    for (uint32_t li = 4u; li < n_lbl; li += 1u)
                    {
                        label_off[ids[li]] = offs[li];
                    }
                }

                // 2. Branch patches: branch-free 0..16 patches via inclusive-end - 4 (covers JMP_REL32, JCC_REL32, LEA_RIP)!
                const __mmask16 km_br = _mm512_test_epi32_mask(v_lo, _mm512_set1_epi32(BUSTER_WF_MOP_FLAG_BRANCH << 20));
                const __m512i v_br_off = _mm512_add_epi32(_mm512_set1_epi32((int)text_pos - 4), _mm512_cvtepu8_epi32(inc_b16));
                const __m512i bp0 = _mm512_permutex2var_epi32(v_br_off, v_ilo, v_imm_raw);
                const __m512i bp1 = _mm512_permutex2var_epi32(v_br_off, v_ihi, v_imm_raw);
                const uint32_t n_br0 = (uint32_t)__builtin_popcount((uint32_t)km_br & 0xffu);
                const uint32_t n_br = (uint32_t)__builtin_popcount((uint32_t)km_br);
                _mm512_storeu_si512((void*)(patches + pc), _mm512_maskz_compress_epi64((__mmask8)km_br, bp0));
                _mm512_storeu_si512((void*)(patches + pc + n_br0), _mm512_maskz_compress_epi64((__mmask8)(km_br >> 8), bp1));
                pc += n_br;
                if (BUSTER_UNLIKELY(pc >= patch_cap))
                {
                    eng->patch_count = pc;
                    if (wf_grow_cold(eng, WF_TABLE_PATCH, eng->patch_count + 1u))
                    {
                        patches = eng->patches;
                        patch_cap = eng->patch_cap;
                    }
                    else
                    {
                        wf_fail_cold(eng, "branch patch capacity exceeded");
                        pc = patch_cap;
                    }
                }

                // 3. Transpose the active relocation lanes into records in source order.
                // Both the original and the grown allocation have 16 spare records.
                {
                    _Static_assert(sizeof(WfObjReloc) == 16u, "four words per relocation");
                    const __mmask16 rel = _mm512_test_epi32_mask(v_lo, _mm512_set1_epi32(BUSTER_WF_MOP_FLAG_RELOC << 20));
                    const uint32_t count = (uint32_t)__builtin_popcount((uint32_t)rel);
                    const __m512i off = _mm512_maskz_compress_epi32(rel, v_br_off);
                    const __m512i info = _mm512_maskz_compress_epi32(rel, v_lo);
                    const __m512i data = _mm512_maskz_compress_epi32(rel, v_imm_raw);
                    const __m512i op = _mm512_and_si512(info, _mm512_set1_epi32(63));
                    const __mmask16 call = _mm512_cmpeq_epi32_mask(op, _mm512_set1_epi32(WF_MOP_CALL_REL32));
                    const __mmask16 aux = _mm512_test_epi32_mask(info, _mm512_set1_epi32(15 << 16));
                    const __mmask16 ro = _mm512_mask_cmpeq_epi32_mask(aux, op, _mm512_set1_epi32(WF_MOP_LEA_RIP));
                    const __m512i sym = _mm512_mask_set1_epi32(data, ro, (int)(UINT32_C(0x80000000) | BUSTER_WF_SH_RODATA));
                    const __m512i add = _mm512_sub_epi32(_mm512_maskz_mov_epi32(ro, data), _mm512_set1_epi32(4));
                    const __m512i type = _mm512_mask_set1_epi32(_mm512_set1_epi32(R_X86_64_PC32), call, R_X86_64_PLT32);
                    const __m512i index0 = _mm512_setr_epi64(0, 8, 1, 9, 2, 10, 3, 11);
                    const __m512i index1 = _mm512_setr_epi64(4, 12, 5, 13, 6, 14, 7, 15);
                    const __m512i a = _mm512_permutex2var_epi32(off, v_ilo, sym);
                    const __m512i b0 = _mm512_permutex2var_epi32(add, v_ilo, type);
                    _mm512_storeu_si512(relocs + rc, _mm512_permutex2var_epi64(a, index0, b0));
                    if (BUSTER_UNLIKELY(count > 4u))
                    {
                        _mm512_storeu_si512(relocs + rc + 4u, _mm512_permutex2var_epi64(a, index1, b0));
                        if (BUSTER_UNLIKELY(count > 8u))
                        {
                            const __m512i c = _mm512_permutex2var_epi32(off, v_ihi, sym);
                            const __m512i d = _mm512_permutex2var_epi32(add, v_ihi, type);
                            _mm512_storeu_si512(relocs + rc + 8u, _mm512_permutex2var_epi64(c, index0, d));
                            _mm512_storeu_si512(relocs + rc + 12u, _mm512_permutex2var_epi64(c, index1, d));
                        }
                    }
                    rc += count;
                    if (BUSTER_UNLIKELY(rc >= reloc_cap))
                    {
                        eng->reloc_count = rc;
                        if (wf_grow_cold(eng, WF_TABLE_RELOC, eng->reloc_count + 1u))
                        {
                            relocs = eng->relocs;
                            reloc_cap = eng->reloc_cap;
                        }
                        else
                        {
                            wf_fail_cold(eng, "relocation capacity exceeded");
                            rc = reloc_cap;
                        }
                    }
                }
                text_pos += n0 + n1;
            }

            eng->patch_count = pc;
            eng->reloc_count = rc;
            eng->text_used = text_pos;
            eng->mop_count = 0u;
#if BUSTER_WF_ENABLE_TRACE
            if (BUSTER_UNLIKELY(eng->census != NULL && eng->census->cfg_in_func != 0u))
            {
                eng->census->cfg_mop_cursor = 0u;
            }
#endif
            wf_perf_pop(eng, prev_stg);
        }
    }
}

static inline __attribute__((always_inline)) void wf_mop_put(WfEngine* eng, uint64_t idx, uint64_t mop)
{
    eng->mops[idx] = mop;
}

// Single 8-byte AoS MicroOp store (replaces dual 4-byte disp32 stores -> 3x smaller emitter code, 2x fewer store uops!).
static inline __attribute__((always_inline)) void wf_store_mop32(WfEngine* eng, uint64_t mc, uint32_t lo, uint32_t hi)
{
    eng->mops[mc] = (uint64_t)lo | ((uint64_t)hi << 32);
}

// The same for the displacement or constant that the value PLACE has in its high word: a store of the whole value and one of LO over its low word take
// neither a shift nor a mask. Nothing reads the micro-op back in one piece before both have reached the cache.
static inline __attribute__((always_inline)) void wf_store_mop_at(WfEngine* eng, uint32_t mc, uint32_t lo, WfVal place)
{
    eng->mops[mc] = place;
    memcpy(&eng->mops[mc], &lo, sizeof(lo));
}

static inline __attribute__((always_inline)) void wf_emit_mop_fast(WfEngine* eng, uint64_t mop)
{
    const uint32_t c = eng->mop_count;
    eng->mops[c] = mop;
    eng->mop_count = c + 1u;
}

static inline __attribute__((always_inline)) void wf_maybe_flush_mops(WfEngine* eng)
{
    if (BUSTER_UNLIKELY(eng->mop_count >= BUSTER_WF_MOP_MID_FLUSH_AT))
    {
        wf_encode_flush(eng);
    }
}

static inline void wf_emit_mop(WfEngine* eng, uint64_t mop)
{
    const uint32_t c = eng->mop_count;
    eng->mops[c] = mop;
    eng->mop_count = c + 1u;
    if (BUSTER_UNLIKELY(c + 1u >= BUSTER_WF_MOP_MID_FLUSH_AT))
    {
        wf_encode_flush(eng);
    }
}

// Zero-flush inline fixed-width raw word emitters (SSE2 FP, movabs, rep movsb, x87, etc.) -> zero memcpy/memmove calls!
static inline __attribute__((always_inline)) void wf_emit_raw_u32(WfEngine* eng, uint32_t w, uint32_t n)
{
    const uint32_t mc = eng->mop_count;
    wf_store_mop32(eng, mc, (n << 16) | (BUSTER_WF_MOP_FLAG_RAW << 20), w);
    eng->mop_count = mc + 1u;
    if (BUSTER_UNLIKELY(mc + 1u >= BUSTER_WF_MOP_MID_FLUSH_AT))
    {
        wf_encode_flush(eng);
    }
}

static inline __attribute__((always_inline)) void wf_emit_raw_u64(WfEngine* eng, uint64_t w, uint32_t n)
{
    const uint32_t mc = eng->mop_count;
    if (n <= 4u)
    {
        wf_store_mop32(eng, mc, (n << 16) | (BUSTER_WF_MOP_FLAG_RAW << 20), (uint32_t)w);
        eng->mop_count = mc + 1u;
        if (BUSTER_UNLIKELY(mc + 1u >= BUSTER_WF_MOP_MID_FLUSH_AT))
        {
            wf_encode_flush(eng);
        }
    }
    else
    {
        wf_store_mop32(eng, mc, (4u << 16) | (BUSTER_WF_MOP_FLAG_RAW << 20), (uint32_t)w);
        wf_store_mop32(eng, mc + 1u, ((n - 4u) << 16) | (BUSTER_WF_MOP_FLAG_RAW << 20), (uint32_t)(w >> 32));
        eng->mop_count = mc + 2u;
        if (BUSTER_UNLIKELY(mc + 2u >= BUSTER_WF_MOP_MID_FLUSH_AT))
        {
            wf_encode_flush(eng);
        }
    }
}

// Zero-flush inline raw emitter (movabs, SSE2 FP, rep movsb, x87, etc.) -> cold .text.unlikely (C17 cold helpers only).
BUSTER_WF_PRESERVE_COLD_OZ
static void wf_emit_raw_cold(WfEngine* eng, const uint8_t* bytes, uint32_t n)
{
    if (n != 0u)
    {
        const uint32_t nmops = (n + 3u) >> 2;
        if (BUSTER_UNLIKELY(eng->mop_count + nmops + 8u >= BUSTER_WF_MOP_RING_CAP))
        {
            wf_encode_flush(eng);
        }
        uint32_t mc = eng->mop_count;
        uint32_t i = 0u;
        while (i + 4u <= n)
        {
            uint32_t w;
            memcpy(&w, bytes + i, 4u);
            wf_store_mop32(eng, mc++, (4u << 16) | (BUSTER_WF_MOP_FLAG_RAW << 20), w);
            i += 4u;
        }
        const uint32_t rem = n - i;
        if (rem != 0u)
        {
            uint32_t w = (uint32_t)bytes[i];
            if (rem >= 2u)
            {
                w |= (uint32_t)bytes[i + 1u] << 8;
            }
            if (rem == 3u)
            {
                w |= (uint32_t)bytes[i + 2u] << 16;
            }
            wf_store_mop32(eng, mc++, (rem << 16) | (BUSTER_WF_MOP_FLAG_RAW << 20), w);
        }
        eng->mop_count = mc;
        wf_maybe_flush_mops(eng);
    }
}

// Zero-flush buffered raw-byte + relocation emitter (TLS accesses, #5488): places a zero-byte WF_MOP_LABEL
// using a dedicated marker slot above BUSTER_WF_MAX_LABELS (zero impact on control-flow label budget),
// followed directly by raw mops, and drains raw_relocs[] into eng->tls_relocs[] on tile/buffer boundary.
BUSTER_WF_PRESERVE_COLD_OZ
static void wf_emit_raw_reloc_cold(WfEngine* eng, const uint8_t* bytes, uint32_t n, uint32_t disp_off, uint32_t sym_idx, int32_t addend, uint32_t rtype)
{
    const uint32_t nmops = 1u + ((n + 3u) >> 2);
    if (BUSTER_LIKELY(nmops + 16u < BUSTER_WF_MOP_RING_CAP))
    {
        if (BUSTER_UNLIKELY(eng->raw_reloc_count >= BUSTER_WF_MAX_RAW_RELOCS))
        {
            wf_encode_flush(eng);
            wf_drain_raw_relocs_cold(eng);
        }
        else if (BUSTER_UNLIKELY(eng->mop_count + nmops + 8u >= BUSTER_WF_MOP_RING_CAP))
        {
            wf_encode_flush(eng);
        }
        if (BUSTER_UNLIKELY(eng->label_off_cap < BUSTER_WF_LABEL_OFF_CAP && !wf_grow_label_off_cold(eng, BUSTER_WF_LABEL_OFF_CAP)))
        {
            wf_fail_cold(eng, "label capacity exceeded");
        }
        else
        {
            const uint32_t slot = eng->raw_reloc_count++;
            const uint32_t lid = BUSTER_WF_RAW_RELOC_LBL_BASE + slot;
            eng->raw_relocs[slot] = (WfRawReloc){
                .disp_off = disp_off,
                .sym_idx = sym_idx,
                .addend = addend,
                .type = rtype,
            };
            uint32_t mc = eng->mop_count;
            wf_mop_put(eng, mc++, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)lid));
            uint32_t i = 0u;
            while (i + 4u <= n)
            {
                uint32_t w;
                memcpy(&w, bytes + i, 4u);
                wf_store_mop32(eng, mc++, (4u << 16) | (BUSTER_WF_MOP_FLAG_RAW << 20), w);
                i += 4u;
            }
            const uint32_t rem = n - i;
            if (rem != 0u)
            {
                uint32_t w = (uint32_t)bytes[i];
                if (rem >= 2u)
                {
                    w |= (uint32_t)bytes[i + 1u] << 8;
                }
                if (rem == 3u)
                {
                    w |= (uint32_t)bytes[i + 2u] << 16;
                }
                wf_store_mop32(eng, mc++, (rem << 16) | (BUSTER_WF_MOP_FLAG_RAW << 20), w);
            }
            eng->mop_count = mc;
            wf_maybe_flush_mops(eng);
        }
    }
    else
    {
        wf_encode_flush(eng);
        if (BUSTER_UNLIKELY(eng->raw_reloc_count != 0u))
        {
            wf_drain_raw_relocs_cold(eng);
        }
        if (BUSTER_UNLIKELY((uint64_t)eng->text_used + (uint64_t)n + 64u > (uint64_t)eng->text_cap))
        {
            (void)wf_elf_map_grow_text_cold(eng, (uint64_t)eng->text_used + (uint64_t)n + 64u);
        }
        if (BUSTER_UNLIKELY(eng->reloc_count >= eng->reloc_cap))
        {
            (void)wf_grow_cold(eng, WF_TABLE_RELOC, eng->reloc_count + 1u);
        }
        if (BUSTER_LIKELY((uint64_t)eng->text_used + (uint64_t)n + 64u <= (uint64_t)eng->text_cap && eng->reloc_count < eng->reloc_cap))
        {
            const uint32_t base_off = eng->text_used;
            memcpy(eng->text + base_off, bytes, n);
            eng->text_used = base_off + n;
            eng->relocs[eng->reloc_count++] = (WfObjReloc){
                .offset = base_off + disp_off,
                .sym_idx = sym_idx,
                .addend = addend,
                .type = rtype,
            };
        }
        else
        {
            eng->failed = true;
            eng->fail_reason = "text/reloc overflow";
        }
    }
}

#if BUSTER_WF_CHECK_LABELS
// A branch whose label was never placed would read the offset that label number last had in an earlier tile or unit:
// fail, naming the function and the branch's offset in it.
BUSTER_WF_COLD
static void wf_check_label_fail_cold(WfEngine* eng, uint32_t off)
{
    static char reason[256];
    const uint32_t* const labels = eng->label_off;
    const char* fname = "?";
    int flen = 1;
    uint32_t fst = 0u;
    for (uint32_t k = 0u; k < eng->fn_fixup_count; k += 1u)
    {
        const WfFnSymFixup* const f = wf_fn_fixup(eng, k);
        const uint32_t st = labels[f->start_lbl];
        const uint32_t en = labels[f->end_lbl];
        if (st != UINT32_MAX && en != UINT32_MAX && off >= st && off < en)
        {
            const uint32_t noff = eng->syms[f->sym_idx].name_off;
            if ((noff & BUSTER_WF_IDENT_SRC_BIT) != 0u)
            {
                const uint32_t fid = noff & ~BUSTER_WF_IDENT_SRC_BIT;
                fname = (const char*)wf_ident_ptr(eng, fid);
                flen = (int)eng->ident_str_len[fid];
            }
            else
            {
                fname = (const char*)eng->str_pool + noff;
                flen = (int)strlen(fname);
            }
            fst = st;
        }
    }
    snprintf(reason, sizeof(reason), "branch to a label that is never placed, in %.*s at +0x%x", flen, fname, off - fst);
    wf_fail_cold(eng, reason);
}
#endif

// Completes the static initializer elements that name labels, whose offsets are now known (#5857).
BUSTER_WF_COLD
static void wf_label_data_resolve_cold(WfEngine* eng)
{
    const uint32_t* const labels = eng->label_off;
    const uint32_t lcap = eng->label_off_cap;
    for (uint32_t i = 0u; i < eng->label_data_fixup_count && !eng->failed; i += 1u)
    {
        const WfLabelDataFixup lf = eng->label_data_fixups[i];
        if (BUSTER_UNLIKELY(lf.label_a >= lcap || (lf.data_reloc_idx == UINT32_MAX && lf.label_b >= lcap)))
        {
            wf_fail_cold(eng, "label capacity exceeded");
        }
        else
        {
            const int64_t a = (int64_t)labels[lf.label_a];
            if (lf.data_reloc_idx == UINT32_MAX)
            {
                const int64_t v = (int64_t)((uint64_t)(a - (int64_t)labels[lf.label_b]) + (uint64_t)lf.add);
                if (lf.width == 8u || (v >= INT32_MIN && v <= (lf.is_unsigned ? (int64_t)UINT32_MAX : INT32_MAX)))
                {
                    memcpy((lf.is_tls ? eng->tdata : eng->data_sec) + lf.data_off, &v, lf.width);
                }
                else
                {
                    wf_fail_cold(eng, "a difference of two label addresses does not fit its initializer element");
                }
            }
            else if (a + lf.add <= INT32_MAX)
            {
                (lf.is_tls ? eng->init_other.relocs : eng->data_relocs)[lf.data_reloc_idx].addend = (int32_t)(a + lf.add);
            }
            else
            {
                wf_fail_cold(eng, "initializer element is not a compile-time constant: an address offset outside 32 bits");
            }
        }
    }
    eng->label_data_fixup_count = 0u;
}

// Appends one resolved per-instruction .eh_frame transition (#6568). Lazy-allocated so ordinary units touch nothing.
BUSTER_WF_COLD_END
static void wf_eh_note_event_cold(WfEngine* eng, uint32_t text_off, uint8_t kind, uint8_t reg, uint8_t src_reg)
{
    WfEhEvent* const events = (WfEhEvent*)wf_grow_rare_cold(eng, eng->eh_events, &eng->eh_event_cap, eng->eh_event_count + 1u, 256u, (uint32_t)sizeof(WfEhEvent));
    if (events == NULL)
    {
        wf_fail_cold(eng, "out of memory for .eh_frame events");
    }
    else
    {
        eng->eh_events = events;
        eng->eh_events[eng->eh_event_count] = (WfEhEvent){
            .text_off = text_off,
            .kind = kind,
            .reg = reg,
            .src_reg = src_reg,
            .pad = 0u,
        };
        eng->eh_event_count += 1u;
    }
}

// Appends a batch of resolved .eh_frame transitions (#6568); used by opt/codegen.c to avoid per-event calls.
__attribute__((noinline, unused BUSTER_WF_PLACED(".text.wf_eh")))
static void wf_eh_append_events(WfEngine* eng, const WfEhEvent* evs, uint32_t count)
{
    if (count != 0u && !eng->failed)
    {
        WfEhEvent* const events = (WfEhEvent*)wf_grow_rare_cold(eng, eng->eh_events, &eng->eh_event_cap, eng->eh_event_count + count, 256u, (uint32_t)sizeof(WfEhEvent));
        if (events == NULL)
        {
            wf_fail_cold(eng, "out of memory for .eh_frame events");
        }
        else
        {
            eng->eh_events = events;
            memcpy(eng->eh_events + eng->eh_event_count, evs, (size_t)count * sizeof(WfEhEvent));
            eng->eh_event_count += count;
        }
    }
}

// Records a label-keyed -O0 unwind transition to resolve when wf_flush_and_patch_tile maps labels to .text offsets.
BUSTER_WF_COLD_END
static void wf_eh_note_pending_cold(WfEngine* eng, uint32_t label_id, uint8_t kind, uint8_t reg, uint8_t src_reg)
{
    WfEhPending* const pending = (WfEhPending*)wf_grow_rare_cold(eng, eng->eh_pending, &eng->eh_pending_cap, eng->eh_pending_count + 1u, 16u, (uint32_t)sizeof(WfEhPending));
    if (pending == NULL)
    {
        wf_fail_cold(eng, "out of memory for pending .eh_frame events");
    }
    else
    {
        eng->eh_pending = pending;
        eng->eh_pending[eng->eh_pending_count] = (WfEhPending){
            .label_id = label_id,
            .kind = kind,
            .reg = reg,
            .src_reg = src_reg,
            .pad = 0u,
        };
        eng->eh_pending_count += 1u;
    }
}

BUSTER_WF_COLD_END
static void wf_encode_resolve_eh_pending_cold(WfEngine* eng)
{
    const uint32_t* const labels = eng->label_off;
    const uint32_t lcap = eng->label_off_cap;
    for (uint32_t i = 0u; i < eng->eh_pending_count && !eng->failed; i += 1u)
    {
        const WfEhPending p = eng->eh_pending[i];
        if (BUSTER_UNLIKELY(p.label_id >= lcap))
        {
            wf_fail_cold(eng, "label capacity exceeded");
        }
        else
        {
            const uint32_t text_off = labels[p.label_id];
#if BUSTER_WF_CHECK_LABELS
            if (text_off == UINT32_MAX)
            {
                wf_fail_cold(eng, "unresolved .eh_frame event label");
            }
            else
#endif
            {
                wf_eh_note_event_cold(eng, text_off, p.kind, p.reg, p.src_reg);
            }
        }
    }
    eng->eh_pending_count = 0u;
}

// Deferred per-tile flush + branch patching + function symbol offset/size fixup!
// Eliminates per-function wf_encode_flush calls and per-function 16-lane NOP padding waste!
BUSTER_WF_PRESERVE_MOST
static void wf_flush_and_patch_tile(WfEngine* eng)
{
    const uint32_t prev_stg = wf_perf_push(eng, WF_STG_ENCODE);
    wf_encode_flush(eng);
    if (BUSTER_UNLIKELY(eng->label_count > BUSTER_WF_MAX_LABELS ||
                        (eng->label_count > eng->label_off_cap &&
                         (eng->label_off_cap >= BUSTER_WF_LABEL_OFF_CAP || !wf_grow_label_off_cold(eng, eng->label_count)))))
    {
        wf_fail_cold(eng, "label capacity exceeded");
    }
    if (BUSTER_LIKELY(!eng->failed))
    {
        if (BUSTER_UNLIKELY(eng->raw_reloc_count != 0u))
        {
            wf_drain_raw_relocs_cold(eng);
        }
        uint8_t* const text = eng->text;
        const uint32_t* const labels = eng->label_off;
        const uint32_t n = eng->patch_count;
#if BUSTER_WF_CHECK_LABELS
        for (uint32_t i = 0u; i < n && !eng->failed; i += 1u)
        {
            if (labels[eng->patches[i].label_id] == UINT32_MAX)
            {
                wf_check_label_fail_cold(eng, eng->patches[i].text_off);
            }
        }
        for (uint32_t i = 0u; i < eng->label_data_fixup_count && !eng->failed; i += 1u)
        {
            const WfLabelDataFixup* const lf = &eng->label_data_fixups[i];
            if (labels[lf->label_a] == UINT32_MAX || labels[lf->label_b] == UINT32_MAX)
            {
                wf_check_label_fail_cold(eng, UINT32_MAX);
            }
        }
        for (uint32_t i = 0u; i < eng->eh_pending_count && !eng->failed; i += 1u)
        {
            if (labels[eng->eh_pending[i].label_id] == UINT32_MAX)
            {
                wf_check_label_fail_cold(eng, UINT32_MAX);
            }
        }
#endif
        if (BUSTER_LIKELY(!eng->failed))
        {
            for (uint32_t i = 0u; i < n; i += 1u)
            {
                const uint32_t off = eng->patches[i].text_off;
                const uint32_t target = labels[eng->patches[i].label_id];
                const int32_t rel = (int32_t)target - (int32_t)(off + 4u);
                memcpy(text + off, &rel, 4u);
            }
            const uint32_t nf = eng->fn_fixup_count;
            for (uint32_t i = 0u; i < nf; i += 1u)
            {
                const WfFnSymFixup f = *wf_fn_fixup(eng, i);
                const uint32_t st = labels[f.start_lbl];
                const uint32_t en = labels[f.end_lbl];
                eng->syms[f.sym_idx].value = st;
                eng->syms[f.sym_idx].size = en - st;
            }
            if (BUSTER_UNLIKELY((eng->label_data_fixup_count | eng->eh_pending_count) != 0u))
            {
                if (eng->label_data_fixup_count != 0u)
                {
                    wf_label_data_resolve_cold(eng);
                }
                if (eng->eh_pending_count != 0u)
                {
                    wf_encode_resolve_eh_pending_cold(eng);
                }
            }
        }
    }
#if BUSTER_WF_ENABLE_TRACE
    if (BUSTER_UNLIKELY(eng->census != NULL && eng->census->mop_sink != NULL))
    {
        eng->census->mop_sink(eng, BUSTER_WF_MOP_SINK_TILE, 0u, 0u);
    }
#endif
#if BUSTER_WF_CHECK_LABELS
    memset(eng->label_off, 0xff, (size_t)(eng->label_off_cap + 1u) * sizeof(uint32_t));
#endif
    eng->raw_reloc_count = 0u;
    eng->label_data_fixup_count = 0u;
    eng->eh_pending_count = 0u;
    eng->patch_count = 0u;
    eng->label_count = 0u;
    eng->fn_fixup_count = 0u;
    wf_perf_pop(eng, prev_stg);
}

// The largest alignment a declaration of the function asked for with `aligned`, 0 when none did (#5861). The id list is
// a whole number of vectors, so the last load stays inside it.
BUSTER_WF_COLD
static uint32_t wf_fn_align_of_cold(const WfEngine* eng, uint32_t name_id)
{
    _Static_assert(BUSTER_WF_MAX_FN_ALIGNS % 16u == 0u, "whole vectors");
    const uint32_t n = eng->fn_align_count;
    const __m512i want = _mm512_set1_epi32((int)name_id);
    __m512i best = _mm512_setzero_si512();
    for (uint32_t i = 0u; i < n; i += 16u)
    {
        const __mmask16 live = n - i >= 16u ? (__mmask16)0xffffu : (__mmask16)((1u << (n - i)) - 1u);
        const __mmask16 hit = _mm512_mask_cmpeq_epi32_mask(live, _mm512_loadu_si512((const void*)(eng->fn_align_ids + i)), want);
        best = _mm512_mask_max_epu32(best, hit, best, _mm512_loadu_si512((const void*)(eng->fn_align_vals + i)));
    }
    return _mm512_reduce_max_epu32(best);
}

// Pads .text with int3 up to the alignment the function about to be lowered asked for (#5861). Everything before it
// is encoded and patched first, so its labels, symbol, .eh_frame record and relocations take their place from the
// padded end. Encoded bytes do not depend on where flushes fall, so the object is the same at every tile target.
BUSTER_WF_COLD
static void wf_place_aligned_fn_cold(WfEngine* eng, uint32_t name_id)
{
    const uint32_t align = wf_fn_align_of_cold(eng, name_id);
    if (align > 1u)
    {
        wf_flush_and_patch_tile(eng);
        const uint32_t pad = (0u - eng->text_used) & (align - 1u);
        const uint64_t need = (uint64_t)eng->text_used + pad + 64u;
        if (need > (uint64_t)eng->text_cap && !wf_elf_map_grow_text_cold(eng, need))
        {
            wf_fail_cold(eng, "text section overflow");
        }
        else
        {
            memset(eng->text + eng->text_used, 0xCC, pad);
            eng->text_used += pad;
        }
    }
}

// Zero-copy symbol registration: stores tagged ident_id (or asm label str_pool offset) in WfObjSym.name_off.
static inline __attribute__((always_inline)) uint32_t wf_add_sym_id(WfEngine* eng, uint32_t ident_id, uint16_t shndx, uint32_t value, uint32_t size, uint8_t bind, uint8_t type)
{
    uint32_t idx = 0u;
    if (BUSTER_UNLIKELY(eng->sym_count >= eng->sym_cap))
    {
        (void)wf_grow_cold(eng, WF_TABLE_SYM, eng->sym_count + 1u);
    }
    if (BUSTER_LIKELY(eng->sym_count < eng->sym_cap))
    {
        idx = eng->sym_count;
        const uint32_t aoff = eng->ident_asm_off[ident_id];
        const uint8_t vis = bind == STB_LOCAL ? STV_DEFAULT : wf_ident_vis_get(eng, ident_id);
        eng->syms[idx] = (WfObjSym){
            .name_off = aoff != 0u ? aoff : (ident_id != 0u ? (BUSTER_WF_IDENT_SRC_BIT | ident_id) : 0u),
            .value = value,
            .size = size,
            .shndx = shndx,
            .bind = bind,
            .type = wf_sym_type_vis(type, vis),
        };
        eng->sym_count = idx + 1u;
        eng->local_sym_count += (bind == STB_LOCAL) ? 1u : 0u;
    }
    else
    {
        wf_fail_cold(eng, "symbol table capacity exceeded");
    }
    return idx;
}

// Forgets the index of data_relocs: they or their offsets changed other than by the functions below.
static inline void wf_data_reloc_index_drop(WfEngine* eng)
{
    eng->data_reloc_index_lo = 0u;
    eng->data_reloc_index_hi = 0u;
}

// Relocations at the end of data_relocs were given back: the index keeps the ones before them.
static inline void wf_data_reloc_index_cut(WfEngine* eng)
{
    const uint32_t count = eng->data_reloc_count;
    eng->data_reloc_index_hi = eng->data_reloc_index_hi < count ? eng->data_reloc_index_hi : count;
    eng->data_reloc_index_lo = eng->data_reloc_index_lo < count ? eng->data_reloc_index_lo : count;
}

// The relocation that the index has in the 8 bytes `word`: its number from 1 on, or 0.
static inline uint32_t wf_data_reloc_in_word(const WfEngine* eng, uint32_t word)
{
    const uint32_t number = word < BUSTER_WF_DATA_RELOC_WORDS ? eng->data_reloc_index[word] : 0u;
    const bool held = number > eng->data_reloc_index_lo && number <= eng->data_reloc_index_hi;
    return held && eng->data_relocs[number - 1u].offset / 8u == word ? number : 0u;
}

// Puts relocation `number` in the index, unless another one in it starts in the same 8 bytes.
static bool wf_data_reloc_index_put(WfEngine* eng, uint32_t number)
{
    const uint32_t word = eng->data_relocs[number - 1u].offset / 8u;
    const uint32_t other = wf_data_reloc_in_word(eng, word);
    const bool fits = word < BUSTER_WF_DATA_RELOC_WORDS && (other == 0u || other == number);
    if (fits)
    {
        eng->data_reloc_index[word] = number;
    }
#if BUSTER_WF_ENABLE_TRACE
    if (BUSTER_UNLIKELY(eng->census != NULL))
    {
        eng->census->data_reloc_seen += 1u;
    }
#endif
    return fits;
}

// Whether the index has all relocations from data_reloc_from on, once this has added the ones it lacks: each is added once
// for as long as the index holds. A few are found faster by looking at them, as are all in a unit that seldom searches,
// for which the index's first pages would cost more, and those the index can't hold, two in the same 8 bytes.
BUSTER_WF_PRESERVE_COLD
static bool wf_data_reloc_index_ready_cold(WfEngine* eng)
{
    const uint32_t count = eng->data_reloc_count;
    const uint32_t from = eng->data_reloc_from;
    bool ready = eng->data_reloc_looks >= BUSTER_WF_DATA_RELOC_LOOKS && count > from && count - from > 16u;
#if BUSTER_WF_ENABLE_TRACE
    ready = ready && !(eng->census != NULL && eng->census->data_reloc_scan);
#endif
    if (ready && eng->data_reloc_index == NULL)
    {
        void* const m = mmap(NULL, BUSTER_WF_DATA_RELOC_WORDS * sizeof(uint32_t), PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
        eng->data_reloc_index = m != MAP_FAILED ? (uint32_t*)m : NULL;
        ready = eng->data_reloc_index != NULL;
        if (ready)
        {
            // Few of its pages are used, and the kernel takes longer to clear a huge one than all the searches of most units.
            (void)madvise(m, BUSTER_WF_DATA_RELOC_WORDS * sizeof(uint32_t), MADV_NOHUGEPAGE);
        }
    }
    if (ready)
    {
        if (eng->data_reloc_index_lo == eng->data_reloc_index_hi)
        {
            eng->data_reloc_index_lo = from;
            eng->data_reloc_index_hi = from;
        }
        while (ready && eng->data_reloc_index_hi < count)
        {
            eng->data_reloc_index_hi += 1u;
            ready = wf_data_reloc_index_put(eng, eng->data_reloc_index_hi);
        }
        while (ready && eng->data_reloc_index_lo > from)
        {
            eng->data_reloc_index_lo -= 1u;
            ready = wf_data_reloc_index_put(eng, eng->data_reloc_index_lo + 1u);
        }
        if (!ready)
        {
            wf_data_reloc_index_drop(eng);
        }
    }
#if BUSTER_WF_ENABLE_TRACE
    if (BUSTER_UNLIKELY(eng->census != NULL))
    {
        eng->census->data_reloc_indexed += ready ? 1u : 0u;
    }
#endif
    return ready;
}

// The relocation at data_off, from data_reloc_from on: its number from 1 on, or 0.
BUSTER_WF_PRESERVE_COLD
static uint32_t wf_data_reloc_find_cold(WfEngine* eng, uint32_t data_off)
{
    uint32_t number = 0u;
    if (wf_data_reloc_index_ready_cold(eng))
    {
        number = wf_data_reloc_in_word(eng, data_off / 8u);
        number = number > eng->data_reloc_from && eng->data_relocs[number - 1u].offset == data_off ? number : 0u;
#if BUSTER_WF_ENABLE_TRACE
        if (BUSTER_UNLIKELY(eng->census != NULL))
        {
            eng->census->data_reloc_seen += 1u;
        }
#endif
    }
    else
    {
        for (uint32_t i = eng->data_reloc_count; i > eng->data_reloc_from && number == 0u; i -= 1u)
        {
#if BUSTER_WF_ENABLE_TRACE
            if (BUSTER_UNLIKELY(eng->census != NULL))
            {
                eng->census->data_reloc_seen += 1u;
            }
#endif
            number = eng->data_relocs[i - 1u].offset == data_off ? i : 0u;
            eng->data_reloc_looks += eng->data_reloc_looks < BUSTER_WF_DATA_RELOC_LOOKS ? 1u : 0u;
        }
    }
    return number;
}

BUSTER_WF_PRESERVE_MOST
static uint32_t wf_add_data_reloc_cold(WfEngine* eng, uint32_t data_off, uint32_t sym_idx, int32_t addend, uint32_t rtype)
{
    uint32_t result;
    bool done = false;
    if (BUSTER_UNLIKELY(eng->data_reloc_count > 0u && data_off <= eng->data_reloc_max_off))
    {
        const uint32_t number = wf_data_reloc_find_cold(eng, data_off);
        if (number != 0u)
        {
            eng->data_relocs[number - 1u].sym_idx = sym_idx;
            eng->data_relocs[number - 1u].addend = addend;
            eng->data_relocs[number - 1u].type = rtype;
            result = number - 1u;
            done = true;
        }
    }
    if (!done)
    {
        if (BUSTER_UNLIKELY(eng->data_reloc_count >= eng->data_reloc_cap))
        {
            (void)wf_grow_cold(eng, WF_TABLE_DATA_RELOC, eng->data_reloc_count + 1u);
        }
        if (BUSTER_LIKELY(eng->data_reloc_count < eng->data_reloc_cap))
        {
            if (data_off > eng->data_reloc_max_off)
            {
                eng->data_reloc_max_off = data_off;
            }
            const uint32_t idx = eng->data_reloc_count++;
            eng->data_relocs[idx] = (WfObjReloc){
                .offset = data_off,
                .sym_idx = sym_idx,
                .addend = addend,
                .type = rtype,
            };
            result = idx;
        }
        else
        {
            eng->failed = true;
            eng->fail_reason = "data reloc overflow";
            result = UINT32_MAX;
        }
    }
    return result;
}

// Takes out the relocation numbered `number` from 1 on; the last one takes its place.
BUSTER_WF_PRESERVE_COLD
static void wf_data_reloc_remove_cold(WfEngine* eng, uint32_t number)
{
    const uint32_t last = eng->data_reloc_count;
    eng->data_relocs[number - 1u] = eng->data_relocs[last - 1u];
    eng->data_reloc_count = last - 1u;
    wf_data_reloc_index_cut(eng);
    const bool moved = number > eng->data_reloc_index_lo && number <= eng->data_reloc_index_hi;
    if (moved && !wf_data_reloc_index_put(eng, number))
    {
        wf_data_reloc_index_drop(eng);
    }
    const bool is_tls = eng->data_sec == eng->tdata; // the other section's table keeps its order (#5850)
    for (uint32_t f = 0u; f < eng->label_data_fixup_count; f += 1u)
    {
        WfLabelDataFixup* const lf = &eng->label_data_fixups[f];
        lf->data_reloc_idx = lf->is_tls == is_tls && lf->data_reloc_idx == last - 1u ? number - 1u : lf->data_reloc_idx;
    }
}

BUSTER_WF_PRESERVE_MOST
static void wf_clear_data_reloc_cold(WfEngine* eng, uint32_t data_off)
{
    if (!BUSTER_LIKELY(eng->data_reloc_count == 0u || data_off > eng->data_reloc_max_off))
    {
        const uint32_t number = wf_data_reloc_find_cold(eng, data_off);
        if (number != 0u)
        {
            wf_data_reloc_remove_cold(eng, number);
        }
    }
}

// Whether an element at or past `off` still waits for its labels, so that a write from `off` on may replace it.
static inline bool wf_label_data_ahead(const WfEngine* eng, uint32_t off)
{
    return eng->label_data_fixup_count != 0u && off < eng->label_data_end;
}

// Forgets the elements that name labels in the `size` bytes at `off`, which a later initializer of the same object
// replaces (C17 6.7.9p19): a designator that goes back, or another member of a union.
BUSTER_WF_PRESERVE_MOST
BUSTER_WF_COLD
static void wf_label_data_drop_cold(WfEngine* eng, uint32_t off, uint32_t size)
{
    const bool is_tls = eng->data_sec == eng->tdata;
    for (uint32_t i = eng->label_data_fixup_count; i > 0u; i -= 1u)
    {
        const WfLabelDataFixup lf = eng->label_data_fixups[i - 1u];
        if (lf.is_tls == is_tls && lf.data_off < off + size && off < lf.data_off + lf.width)
        {
            eng->label_data_fixups[i - 1u] = eng->label_data_fixups[--eng->label_data_fixup_count];
            memset(eng->data_sec + lf.data_off, 0, lf.width);
            if (lf.data_reloc_idx != UINT32_MAX)
            {
                wf_clear_data_reloc_cold(eng, lf.data_off);
            }
        }
    }
}

// Records an element that names labels, or fails when the table is full.
BUSTER_WF_COLD
static void wf_label_data_add_cold(WfEngine* eng, WfLabelDataFixup lf)
{
    const uint32_t n = eng->label_data_fixup_count;
    if (n < BUSTER_WF_MAX_LABEL_DATA_FIXUPS)
    {
        const uint32_t end = lf.data_off + lf.width;
        eng->label_data_end = n == 0u || end > eng->label_data_end ? end : eng->label_data_end;
        eng->label_data_fixups[n] = lf;
        eng->label_data_fixup_count = n + 1u;
    }
    else
    {
        wf_fail_cold(eng, "label data fixup table capacity exceeded");
    }
}

// Four 16-byte records per vector. Both folding and ELF emission read only the live records, including
// at the end of a slab. The partial load has two mask bits per record and zeroes inactive lanes.
static inline void wf_load_relocs_16(const WfObjReloc* in, uint32_t left, __m512i* r0, __m512i* r1, __m512i* r2, __m512i* r3)
{
    _Static_assert(sizeof(WfObjReloc) == 16u, "WfObjReloc must be 16 bytes");
    _Static_assert(offsetof(WfObjReloc, offset) == 0u, "WfObjReloc.offset offset");
    _Static_assert(offsetof(WfObjReloc, sym_idx) == 4u, "WfObjReloc.sym_idx offset");
    _Static_assert(offsetof(WfObjReloc, addend) == 8u, "WfObjReloc.addend offset");
    _Static_assert(offsetof(WfObjReloc, type) == 12u, "WfObjReloc.type offset");

    if (BUSTER_LIKELY(left >= 16u))
    {
        *r0 = _mm512_loadu_si512(in);
        *r1 = _mm512_loadu_si512(in + 4u);
        *r2 = _mm512_loadu_si512(in + 8u);
        *r3 = _mm512_loadu_si512(in + 12u);
    }
    else
    {
        const uint32_t mask = (1u << (2u * left)) - 1u;
        *r0 = _mm512_maskz_loadu_epi64((__mmask8)mask, in);
        *r1 = left > 4u ? _mm512_maskz_loadu_epi64((__mmask8)(mask >> 8), in + 4u) : _mm512_setzero_si512();
        *r2 = left > 8u ? _mm512_maskz_loadu_epi64((__mmask8)(mask >> 16), in + 8u) : _mm512_setzero_si512();
        *r3 = left > 12u ? _mm512_maskz_loadu_epi64((__mmask8)(mask >> 24), in + 12u) : _mm512_setzero_si512();
    }
}

// #5292 (0C in-contract): resolve direct PC-relative .text -> .text relocations (R_X86_64_PLT32 / R_X86_64_PC32)
// targeting STB_LOCAL symbols defined in .text directly into eng->text before ELF section layout, compacting
// surviving relocations in order via AVX-512 register vpcompressq. Runs once in wf_build_elf (never in
// wf_flush_and_patch_tile, where per-reloc scalar branches cost 2.7x-4.1x more cycles on Zen 5).
// Preserves all STB_GLOBAL/STB_WEAK/SHN_UNDEF/cross-section/section-symbol/non-PC32-PLT32 relocations and .rela.data.
// Memory contract: reads syms[0..sym_end), writes loc_off[0..sym_end) (reusing eng->sym_remap before remap population),
// reads/compacts relocs[0..nrel) in place without touching elements >= nrel, and patches eng->text[off..off+3] only
// when off <= eng->text_used - 4 and the exact signed 64-bit displacement fits int32_t.
__attribute__((noinline))
static void wf_fold_local_text_relocs(WfEngine* eng)
{
    _Static_assert(sizeof(WfObjSym) == 16u, "WfObjSym must be 16 bytes");
    _Static_assert(offsetof(WfObjSym, value) == 4u, "WfObjSym.value offset");
    _Static_assert(offsetof(WfObjSym, shndx) == 12u, "WfObjSym.shndx offset");
    _Static_assert(offsetof(WfObjSym, bind) == 14u, "WfObjSym.bind offset");

    const uint32_t sym_end = eng->sym_count;
    const uint32_t nrel = eng->reloc_count;
    const WfObjSym* const syms = eng->syms;
    uint32_t* const loc_off = eng->sym_remap;

    const __m512i v_zero = _mm512_setzero_si512();
    const __m512i v_max = _mm512_set1_epi32(-1);
    const __m512i v_half_lim = _mm512_set1_epi32(0x40000000);
    const __m512i v_mask24 = _mm512_set1_epi32(0x00ffffff);
    const __m512i v_want_lt = _mm512_set1_epi32((int)((uint32_t)BUSTER_WF_SH_TEXT | ((uint32_t)STB_LOCAL << 16)));
    const __m512i idx_13 = _mm512_setr_epi32(1, 5, 9, 13, 17, 21, 25, 29, 3, 7, 11, 15, 19, 23, 27, 31);

    uint32_t min_lt = UINT32_MAX;
    uint32_t max_lt = 0u;
    bool large_text = eng->text_used > UINT32_C(0x40000000);

    for (uint32_t si = 0u; si < sym_end; si += 16u)
    {
        const uint32_t rem = sym_end - si;
        const bool full = rem >= 16u;
        __m512i s0;
        __m512i s1;
        __m512i s2;
        __m512i s3;
        __mmask16 m_store = 0xffffu;
        if (BUSTER_LIKELY(full))
        {
            s0 = _mm512_load_si512((const void*)(syms + si));
            s1 = _mm512_load_si512((const void*)(syms + si + 4u));
            s2 = _mm512_load_si512((const void*)(syms + si + 8u));
            s3 = _mm512_load_si512((const void*)(syms + si + 12u));
        }
        else
        {
            m_store = (__mmask16)((1u << rem) - 1u);
            s0 = _mm512_maskz_loadu_epi32((__mmask16)(rem >= 4u ? 0xffffu : ((1u << (rem * 4u)) - 1u)), (const void*)(syms + si));
            s1 = rem > 4u
                     ? _mm512_maskz_loadu_epi32((__mmask16)(rem >= 8u ? 0xffffu : ((1u << ((rem - 4u) * 4u)) - 1u)), (const void*)(syms + si + 4u))
                     : v_zero;
            s2 = rem > 8u
                     ? _mm512_maskz_loadu_epi32((__mmask16)(rem >= 12u ? 0xffffu : ((1u << ((rem - 8u) * 4u)) - 1u)), (const void*)(syms + si + 8u))
                     : v_zero;
            s3 = rem > 12u
                     ? _mm512_maskz_loadu_epi32((__mmask16)((1u << ((rem - 12u) * 4u)) - 1u), (const void*)(syms + si + 12u))
                     : v_zero;
        }
        // Index 0 is reserved (never a user symbol); keep loc_off[0] == UINT32_MAX.
        const __mmask16 m_check = (__mmask16)(m_store & (si == 0u ? 0xfffeu : 0xffffu));
        const __m512i t01 = _mm512_permutex2var_epi32(s0, idx_13, s1);
        const __m512i t23 = _mm512_permutex2var_epi32(s2, idx_13, s3);
        const __m512i v_val = _mm512_shuffle_i32x4(t01, t23, 0x44);
        const __m512i v_meta = _mm512_shuffle_i32x4(t01, t23, 0xEE);
        const __mmask16 m_sh = _mm512_mask_cmpeq_epi32_mask(m_check, _mm512_and_si512(v_meta, v_mask24), v_want_lt);
        const __mmask16 m_lt = _mm512_mask_cmpneq_epu32_mask(m_sh, v_val, v_max);
        const __m512i v_out = _mm512_mask_mov_epi32(v_max, m_lt, v_val);
        if (BUSTER_LIKELY(full))
        {
            _mm512_store_si512((void*)(loc_off + si), v_out);
        }
        else
        {
            _mm512_mask_storeu_epi32((void*)(loc_off + si), m_store, v_out);
        }
        if (m_lt != 0u)
        {
            if (min_lt == UINT32_MAX)
            {
                min_lt = si + (uint32_t)__builtin_ctz((uint32_t)m_lt);
            }
            max_lt = si + 31u - (uint32_t)__builtin_clz((uint32_t)m_lt);
            if (BUSTER_UNLIKELY(_mm512_mask_cmpgt_epu32_mask(m_lt, v_val, v_half_lim) != 0u))
            {
                large_text = true;
            }
        }
    }

    if (min_lt <= max_lt)
    {
        WfObjReloc* const relocs = eng->relocs;
        uint8_t* const text = eng->text;
        const uint32_t text_lim = eng->text_used - 4u;
        uint32_t out_pos = 0u;

        const __m512i v_plt32 = _mm512_set1_epi32((int)R_X86_64_PLT32);
        const __m512i v_pc32 = _mm512_set1_epi32((int)R_X86_64_PC32);
        const __m512i v_min_lt = _mm512_set1_epi32((int)min_lt);
        const __m512i v_max_lt = _mm512_set1_epi32((int)max_lt);
        const __m512i v_tlim = _mm512_set1_epi32((int)text_lim);
        const __m512i idx_01 = _mm512_setr_epi32(0, 4, 8, 12, 16, 20, 24, 28, 1, 5, 9, 13, 17, 21, 25, 29);
        const __m512i idx_23 = _mm512_setr_epi32(2, 6, 10, 14, 18, 22, 26, 30, 3, 7, 11, 15, 19, 23, 27, 31);
        // A patch loop per group of 16 costs nearly one branch miss a group on raddbg. Drain in
        // input order every 128 relocations. Each group appends at most 16 patches, so even the
        // full-width stores for the last group fit. Only the compressed prefix is read.
        enum
        {
            BUSTER_WF_PATCH_BATCH = 128
        };
        _Static_assert(BUSTER_WF_PATCH_BATCH % 16u == 0u, "whole groups of relocations");
        uint32_t f_off[BUSTER_WF_PATCH_BATCH] __attribute__((aligned(64)));
        int32_t f_disp[BUSTER_WF_PATCH_BATCH] __attribute__((aligned(64)));
        uint32_t pending = 0u;

        for (uint32_t i = 0u; i < nrel; i += 16u)
        {
            const uint32_t rem = nrel - i;
            const bool full = rem >= 16u;
            __m512i r0;
            __m512i r1;
            __m512i r2;
            __m512i r3;
            const __mmask16 m_valid = full ? 0xffffu : (__mmask16)((1u << rem) - 1u);
            wf_load_relocs_16(relocs + i, rem, &r0, &r1, &r2, &r3);

            const __m512i t01 = _mm512_permutex2var_epi32(r0, idx_01, r1);
            const __m512i t23 = _mm512_permutex2var_epi32(r2, idx_01, r3);
            const __m512i u01 = _mm512_permutex2var_epi32(r0, idx_23, r1);
            const __m512i u23 = _mm512_permutex2var_epi32(r2, idx_23, r3);

            const __m512i v_off = _mm512_shuffle_i32x4(t01, t23, 0x44);
            const __m512i v_sym = _mm512_shuffle_i32x4(t01, t23, 0xEE);
            const __m512i v_add = _mm512_shuffle_i32x4(u01, u23, 0x44);
            const __m512i v_typ = _mm512_shuffle_i32x4(u01, u23, 0xEE);

            const __mmask16 m_type = (__mmask16)(_mm512_mask_cmpeq_epi32_mask(m_valid, v_typ, v_plt32) |
                                                 _mm512_mask_cmpeq_epi32_mask(m_valid, v_typ, v_pc32));
            const __mmask16 m_sym = _mm512_mask_cmpge_epu32_mask(_mm512_mask_cmple_epu32_mask(m_type, v_sym, v_max_lt), v_sym, v_min_lt);
            const __mmask16 m_cand = _mm512_mask_cmple_epu32_mask(m_sym, v_off, v_tlim);

            uint32_t m_fold = 0u;
            if (m_cand != 0u)
            {
                const __m512i v_tval = _mm512_mask_i32gather_epi32(v_max, m_cand, v_sym, loc_off, 4);
                m_fold = (uint32_t)_mm512_mask_cmpneq_epu32_mask(m_cand, v_tval, v_max);
                if (m_fold != 0u)
                {
                    const __m512i v_disp = _mm512_add_epi32(_mm512_sub_epi32(v_tval, v_off), v_add);
                    const __mmask16 m_add_ok = _mm512_mask_cmpge_epi32_mask((__mmask16)m_fold, _mm512_add_epi32(v_add, v_half_lim), v_zero);
                    if (BUSTER_UNLIKELY(large_text || (uint32_t)m_add_ok != m_fold))
                    {
                        uint32_t m_chk = large_text ? m_fold : (m_fold & ~(uint32_t)m_add_ok);
                        while (m_chk != 0u)
                        {
                            const uint32_t lane = (uint32_t)__builtin_ctz(m_chk);
                            const WfObjReloc* const r = relocs + i + lane;
                            const int64_t disp64 = (int64_t)loc_off[r->sym_idx] + (int64_t)r->addend - (int64_t)r->offset;
                            if (disp64 < INT32_MIN || disp64 > INT32_MAX)
                            {
                                m_fold &= ~(1u << lane);
                            }
                            m_chk &= m_chk - 1u;
                        }
                    }
                    if (m_fold != 0u)
                    {
                        _mm512_storeu_si512(f_off + pending, _mm512_maskz_compress_epi32((__mmask16)m_fold, v_off));
                        _mm512_storeu_si512(f_disp + pending, _mm512_maskz_compress_epi32((__mmask16)m_fold, v_disp));
                        pending += (uint32_t)__builtin_popcount(m_fold);
                    }
                }
            }

            const uint32_t m_keep = (~m_fold) & (uint32_t)m_valid;
            if (m_fold == 0u && out_pos == i)
            {
                out_pos += full ? 16u : rem;
            }
            else if (m_keep != 0u)
            {
                const uint32_t k32 = _pdep_u32(m_keep, UINT32_C(0x55555555)) * 3u;
                const uint32_t c0 = (uint32_t)__builtin_popcount(m_keep & 0xfu);
                const uint32_t c1 = (uint32_t)__builtin_popcount((m_keep >> 4) & 0xfu);
                const uint32_t c2 = (uint32_t)__builtin_popcount((m_keep >> 8) & 0xfu);
                const uint32_t c3 = (uint32_t)__builtin_popcount(m_keep >> 12);
                const __m512i z0 = _mm512_maskz_compress_epi64((__mmask8)k32, r0);
                const __m512i z1 = _mm512_maskz_compress_epi64((__mmask8)(k32 >> 8), r1);
                const __m512i z2 = _mm512_maskz_compress_epi64((__mmask8)(k32 >> 16), r2);
                const __m512i z3 = _mm512_maskz_compress_epi64((__mmask8)(k32 >> 24), r3);
                if (BUSTER_LIKELY(full))
                {
                    // Because out_pos <= i and each quarter keeps <= 4 entries, p3 + 4 <= i + 16 <= nrel.
                    const uint32_t p0 = out_pos;
                    const uint32_t p1 = p0 + c0;
                    const uint32_t p2 = p1 + c1;
                    const uint32_t p3 = p2 + c2;
                    _mm512_storeu_si512((void*)(relocs + p0), z0);
                    _mm512_storeu_si512((void*)(relocs + p1), z1);
                    _mm512_storeu_si512((void*)(relocs + p2), z2);
                    _mm512_storeu_si512((void*)(relocs + p3), z3);
                    out_pos = p3 + c3;
                }
                else
                {
                    if (c0 != 0u)
                    {
                        _mm512_mask_storeu_epi64((void*)(relocs + out_pos), (__mmask8)((1u << (c0 * 2u)) - 1u), z0);
                        out_pos += c0;
                    }
                    if (c1 != 0u)
                    {
                        _mm512_mask_storeu_epi64((void*)(relocs + out_pos), (__mmask8)((1u << (c1 * 2u)) - 1u), z1);
                        out_pos += c1;
                    }
                    if (c2 != 0u)
                    {
                        _mm512_mask_storeu_epi64((void*)(relocs + out_pos), (__mmask8)((1u << (c2 * 2u)) - 1u), z2);
                        out_pos += c2;
                    }
                    if (c3 != 0u)
                    {
                        _mm512_mask_storeu_epi64((void*)(relocs + out_pos), (__mmask8)((1u << (c3 * 2u)) - 1u), z3);
                        out_pos += c3;
                    }
                }
            }

            if ((i + 16u) % BUSTER_WF_PATCH_BATCH == 0u || rem <= 16u)
            {
                // Clang's vpscatterqd and unrolling both cost more on Zen 5.
#if defined(__clang__)
#pragma clang loop vectorize(disable) interleave(disable) unroll(disable)
#endif
                for (uint32_t k = 0u; k < pending; k += 1u)
                {
                    memcpy(text + f_off[k], &f_disp[k], 4u);
                }
                pending = 0u;
            }
        }
        eng->reloc_count = out_pos;
    }
}

// Settles the loads that wf_mark_null_tests marked, now that it is known which functions are weak and which ones the unit defines. The address
// of an outside one that isn't weak is never null, so a 1 is as good there. It leaves no relocation, and the object no symbol (#6423), for which
// a linker would take a file out of a static library. clang and gcc don't look at the address there either.
BUSTER_WF_COLD_END
static void wf_settle_null_tests(WfEngine* eng)
{
    WfObjReloc* const relocs = eng->relocs;
    uint32_t kept = 0u;
    for (uint32_t i = 0u; i < eng->reloc_count; i += 1u)
    {
        const WfObjReloc r = relocs[i];
        uint8_t* const insn = eng->text + r.offset - 3u;
        bool one = false;
        if (r.type == R_X86_64_PC32 && r.sym_idx < eng->sym_count && (insn[0] & 0xFBu) == 0x49u && insn[1] == 0x8Du && (insn[2] & 0xC7u) == 0x05u)
        {
            one = eng->syms[r.sym_idx].shndx == SHN_UNDEF && eng->syms[r.sym_idx].bind != STB_WEAK;
            insn[0] &= 0xFEu;
            if (one)
            {
                const uint8_t load[7] = { (uint8_t)(0x48u | (insn[0] >> 2 & 1u)), 0xC7u, (uint8_t)(0xC0u | (insn[2] >> 3 & 7u)), 1u, 0u, 0u, 0u };
                memcpy(insn, load, sizeof(load)); // mov $1, %reg
            }
        }
        relocs[kept] = r;
        kept += one ? 0u : 1u;
    }
    eng->reloc_count = kept;
}

// The addresses of functions and weak symbols that this unit doesn't define come from the global offset table (#6106), as
// clang takes them. A PIE's code can't hold the distance to a shared library's function (GNU ld refuses it), nor to a weak
// symbol that nothing defines, whose address is 0. Every address is lowered to `lea sym(%rip), reg`, since the unit may
// define the symbol later. Here, with all definitions known, those `lea`s become `mov sym@GOTPCREL(%rip), reg`, which is
// as long and which a linker turns back into `lea` for a symbol that the executable has. Only calls name such a symbol
// otherwise (BUSTER_WF_IR_SYM_ADDRESS_FIRST in the optimizer). A function of hidden or protected visibility is in the
// executable, so it keeps its `lea`. So does an object that isn't weak, since the linker puts a copy of a library's there.
BUSTER_WF_COLD
static void wf_outside_addresses_cold(WfEngine* eng)
{
    WfObjReloc* const relocs = eng->relocs;
    uint8_t* const text = eng->text;
    const uint32_t nrel = eng->reloc_count;
    const __m512i idx_01 = _mm512_setr_epi32(0, 4, 8, 12, 16, 20, 24, 28, 1, 5, 9, 13, 17, 21, 25, 29);
    const __m512i idx_23 = _mm512_setr_epi32(2, 6, 10, 14, 18, 22, 26, 30, 3, 7, 11, 15, 19, 23, 27, 31);
    // shndx, bind and type of a WfObjSym, in one dword: SHN_UNDEF with STB_WEAK; SHN_UNDEF with default visibility and
    // STT_NOTYPE or STT_FUNC, where an undefined object has STT_OBJECT.
    const __m512i v_bound = _mm512_set1_epi32(0x00ffffff);
    const __m512i v_weak = _mm512_set1_epi32((int)((uint32_t)STB_WEAK << 16));
    const __m512i v_not_fn = _mm512_set1_epi32((int)(0x0000ffffu | (0xffu & ~(uint32_t)STT_FUNC) << 24));
    for (uint32_t i = 0u; i < nrel; i += 16u)
    {
        const uint32_t rem = nrel - i < 16u ? nrel - i : 16u;
        const uint32_t m_valid = (1u << rem) - 1u;
        const uint64_t m_qwords = (UINT64_C(1) << (2u * rem)) - 1u;
        const __m512i r0 = _mm512_maskz_loadu_epi64((__mmask8)m_qwords, (const void*)(relocs + i));
        const __m512i r1 = _mm512_maskz_loadu_epi64((__mmask8)(m_qwords >> 8), (const void*)(relocs + i + 4u));
        const __m512i r2 = _mm512_maskz_loadu_epi64((__mmask8)(m_qwords >> 16), (const void*)(relocs + i + 8u));
        const __m512i r3 = _mm512_maskz_loadu_epi64((__mmask8)(m_qwords >> 24), (const void*)(relocs + i + 12u));
        const __m512i v_sym = _mm512_shuffle_i32x4(_mm512_permutex2var_epi32(r0, idx_01, r1), _mm512_permutex2var_epi32(r2, idx_01, r3), 0xEE);
        const __m512i u01 = _mm512_permutex2var_epi32(r0, idx_23, r1);
        const __m512i u23 = _mm512_permutex2var_epi32(r2, idx_23, r3);
        const __mmask16 m_pc32 = _mm512_mask_cmpeq_epi32_mask((__mmask16)m_valid, _mm512_shuffle_i32x4(u01, u23, 0xEE), _mm512_set1_epi32((int)R_X86_64_PC32));
        const __mmask16 m_start = _mm512_mask_cmpeq_epi32_mask(m_pc32, _mm512_shuffle_i32x4(u01, u23, 0x44), _mm512_set1_epi32(-4));
        const __mmask16 m_named = _mm512_mask_cmplt_epu32_mask(m_start, v_sym, _mm512_set1_epi32((int)eng->sym_count)); // and not a section
        const __m512i v_meta = _mm512_mask_i32gather_epi32(_mm512_set1_epi32(-1), m_named, _mm512_add_epi32(v_sym, v_sym),
                                                           (const uint8_t*)eng->syms + offsetof(WfObjSym, shndx), 8);
        uint32_t left = _mm512_mask_cmpeq_epi32_mask(m_named, _mm512_and_si512(v_meta, v_bound), v_weak) |
                        _mm512_mask_testn_epi32_mask(m_named, v_meta, v_not_fn);
        while (left != 0u)
        {
            WfObjReloc* const r = relocs + i + (uint32_t)__builtin_ctz(left);
            uint8_t* const insn = text + r->offset - 3u;
            if ((insn[0] & 0xFBu) == 0x48u && insn[1] == 0x8Du && (insn[2] & 0xC7u) == 0x05u)
            {
                insn[1] = 0x8Bu;
                r->type = R_X86_64_REX_GOTPCRELX;
            }
            left &= left - 1u;
        }
    }
}

// Binds the symbol of the weak name ID, if an asm label named it.
BUSTER_WF_COLD_END
static void wf_bind_weak_label(WfEngine* eng, uint32_t id)
{
    WfObjSym* const sym = &eng->syms[eng->ident_sym_idx[id]];
    if (eng->ident_asm_off[id] != 0u && eng->ident_sym_idx[id] != 0u)
    {
        sym->bind = sym->bind == STB_GLOBAL ? STB_WEAK : sym->bind;
        if (sym->bind == STB_LOCAL)
        {
            wf_fail_cold(eng, "weak declaration of a static function or object");
        }
    }
}

// A symbol that an asm label named doesn't say whose it is (#6423). So this goes over the names that a pragma or an attribute makes weak.
BUSTER_WF_COLD_END
static void wf_bind_weak_labels(WfEngine* eng)
{
    for (uint32_t i = 0u; i < eng->pragma_weak_count; i += 1u)
    {
        wf_bind_weak_label(eng, eng->pragma_weak_ids[i]);
    }
    for (uint32_t i = 0u; i < eng->link_log_count; i += 1u)
    {
        const uint32_t entry = eng->link_log[i];
        if ((entry & BUSTER_WF_LINK_LOG_WEAK) != 0u)
        {
            wf_bind_weak_label(eng, entry & BUSTER_WF_LINK_LOG_ID_MASK);
        }
    }
}

// The file driver can supply .data directly from its slab at write time.
// Memory consumers always get the contiguous SysV x86-64 ET_REL object.
__attribute__((noinline))
// `#pragma weak` (#5303): each global symbol of a name in pragma_weak_ids is bound STB_WEAK, defined or not, as clang
// binds a name the pragma named before any declaration of it; a static one fails the compile, as it does in clang.
BUSTER_WF_COLD
static void wf_apply_pragma_weak_cold(WfEngine* eng)
{
    for (uint32_t si = 0u; si < eng->sym_count; si += 1u)
    {
        WfObjSym* const sym = &eng->syms[si];
        if ((sym->name_off & BUSTER_WF_IDENT_SRC_BIT) != 0u)
        {
            const uint32_t id = sym->name_off & ~BUSTER_WF_IDENT_SRC_BIT;
            bool weak = false;
            for (uint32_t i = 0u; i < eng->pragma_weak_count; i += 1u)
            {
                weak = weak || eng->pragma_weak_ids[i] == id;
            }
            if (weak && sym->bind == STB_LOCAL)
            {
                wf_fail_cold(eng, "#pragma weak names a static function or object");
            }
            sym->bind = (weak && sym->bind == STB_GLOBAL) ? STB_WEAK : sym->bind;
        }
    }
    wf_bind_weak_labels(eng);
}

// A data section's alignment: 16, or the largest alignment one of its objects asked for (#5571).
static inline uint64_t wf_sec_align(uint32_t asked)
{
    return asked > 16u ? (uint64_t)asked : 16u;
}

// .eh_frame for every instruction of every wavefront function (#5615, #6568): one x86-64 CIE and one FDE per function.
// Ordinary functions share the prologue (`push rbp; mov rbp,rsp;` plus up to five 2-byte callee-saved pushes) and end
// with `leave; ret`: their FDE uses a 64-byte SIMD over-store of the prologue template plus a trailing advance and
// ret-CFI (`DW_CFA_def_cfa rsp, 8` and `DW_CFA_restore` of rbp and every pushed callee-saved register), still <= 52 B.
// Special functions (realigned frames with epilogue + stub transitions, -O0 rbx borrows, and -O2 mid/multi/no-ret or
// borrowed-register functions) are marked only when realign_fn_count != 0 || eh_event_count != 0 and share one exact
// builder for measurement and writing. The tables sit in .rodata.wf_eh and helpers in .text.wf_eh so hot/warm/cold
// text keeps its layout.
#define BUSTER_WF_EH_CIE_SIZE 24u
#define BUSTER_WF_EH_FDE_SLACK 64u

static const char wf_eh_bad_prologue[] __attribute__((section(".rodata.wf_eh"))) =
    "function prologue does not match .eh_frame CFI";
static const char wf_eh_bad_count[] __attribute__((section(".rodata.wf_eh"))) = ".eh_frame record count changed";

static const uint8_t wf_eh_cie[BUSTER_WF_EH_CIE_SIZE] __attribute__((section(".rodata.wf_eh"), aligned(8))) = {
    0x14u, 0x00u, 0x00u, 0x00u,                                 // length 20
    0x00u, 0x00u, 0x00u, 0x00u,                                 // CIE id 0
    0x01u,                                                      // version 1
    0x7au, 0x52u, 0x00u,                                        // augmentation "zR"
    0x01u,                                                      // code alignment 1
    0x78u,                                                      // data alignment -8 (SLEB128)
    BUSTER_WF_TARGET_DWARF_RA,                                  // return address register 16 (rip)
    0x01u,                                                      // augmentation data length 1
    0x1bu,                                                      // FDE encoding: DW_EH_PE_pcrel | DW_EH_PE_sdata4
    0x0cu, BUSTER_WF_TARGET_DWARF_RSP, 0x08u,                   // DW_CFA_def_cfa rsp, 8
    (uint8_t)(0x80u | BUSTER_WF_TARGET_DWARF_RA), 0x01u,        // DW_CFA_offset rip, 1 (CFA-8)
    0x00u, 0x00u,                                               // DW_CFA_nop padding
};

// push rbp, mov rbp,rsp, and the first five callee-saved pushes' expected prologue bytes.
static const uint8_t wf_eh_prologue_pattern[16] __attribute__((section(".rodata.wf_eh"), aligned(16))) = {
    0x40u, 0x55u, 0x48u, 0x89u, 0xe5u, 0x40u, 0x53u, 0x41u,
    0x55u, 0x41u, 0x56u, 0x41u, 0x57u, 0x41u, 0x54u, 0x00u,
};

// 64-byte prologue FDE templates by callee-saved push count. Byte 16 is the zero augmentation-data length; the CFI
// bytes start at byte 17: advance 2, def_cfa_offset 16, offset rbp CFA-16, advance 3, def_cfa_register rbp, then (when
// pushes exist) advance 2*push_count and each pushed register's CFA offset (rbx -24, r13 -32, r14 -40, r15 -48,
// r12 -56). Bytes past the prologue CFI are zero so an ordinary FDE appends advance + ret-CFI in place without
// zeroing padding bytes.
static const uint8_t wf_eh_fde_template[6][64] __attribute__((section(".rodata.wf_eh"), aligned(64))) = {
    { // 0 pushes, 8 prologue CFI bytes
        0x18u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
        0x00u, 0x42u, 0x0eu, 0x10u, (uint8_t)(0x80u | BUSTER_WF_TARGET_DWARF_RBP), 0x02u, 0x43u, 0x0du,
        BUSTER_WF_TARGET_DWARF_RBP, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
        0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
        0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    },
    { // 1 push, 11 prologue CFI bytes
        0x18u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
        0x00u, 0x42u, 0x0eu, 0x10u, (uint8_t)(0x80u | BUSTER_WF_TARGET_DWARF_RBP), 0x02u, 0x43u, 0x0du,
        BUSTER_WF_TARGET_DWARF_RBP, 0x42u, (uint8_t)(0x80u | BUSTER_WF_TARGET_DWARF_RBX), 0x03u, 0x00u, 0x00u, 0x00u, 0x00u,
        0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
        0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    },
    { // 2 pushes, 13 prologue CFI bytes
        0x1cu, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
        0x00u, 0x42u, 0x0eu, 0x10u, (uint8_t)(0x80u | BUSTER_WF_TARGET_DWARF_RBP), 0x02u, 0x43u, 0x0du,
        BUSTER_WF_TARGET_DWARF_RBP, 0x44u, (uint8_t)(0x80u | BUSTER_WF_TARGET_DWARF_RBX), 0x03u,
        (uint8_t)(0x80u | BUSTER_WF_TARGET_DWARF_R13), 0x04u, 0x00u, 0x00u,
        0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
        0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    },
    { // 3 pushes, 15 prologue CFI bytes
        0x1cu, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
        0x00u, 0x42u, 0x0eu, 0x10u, (uint8_t)(0x80u | BUSTER_WF_TARGET_DWARF_RBP), 0x02u, 0x43u, 0x0du,
        BUSTER_WF_TARGET_DWARF_RBP, 0x46u, (uint8_t)(0x80u | BUSTER_WF_TARGET_DWARF_RBX), 0x03u,
        (uint8_t)(0x80u | BUSTER_WF_TARGET_DWARF_R13), 0x04u, (uint8_t)(0x80u | BUSTER_WF_TARGET_DWARF_R14), 0x05u,
        0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
        0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    },
    { // 4 pushes, 17 prologue CFI bytes
        0x20u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
        0x00u, 0x42u, 0x0eu, 0x10u, (uint8_t)(0x80u | BUSTER_WF_TARGET_DWARF_RBP), 0x02u, 0x43u, 0x0du,
        BUSTER_WF_TARGET_DWARF_RBP, 0x48u, (uint8_t)(0x80u | BUSTER_WF_TARGET_DWARF_RBX), 0x03u,
        (uint8_t)(0x80u | BUSTER_WF_TARGET_DWARF_R13), 0x04u, (uint8_t)(0x80u | BUSTER_WF_TARGET_DWARF_R14), 0x05u,
        (uint8_t)(0x80u | BUSTER_WF_TARGET_DWARF_R15), 0x06u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
        0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
        0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    },
    { // 5 pushes, 19 prologue CFI bytes
        0x20u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
        0x00u, 0x42u, 0x0eu, 0x10u, (uint8_t)(0x80u | BUSTER_WF_TARGET_DWARF_RBP), 0x02u, 0x43u, 0x0du,
        BUSTER_WF_TARGET_DWARF_RBP, 0x4au, (uint8_t)(0x80u | BUSTER_WF_TARGET_DWARF_RBX), 0x03u,
        (uint8_t)(0x80u | BUSTER_WF_TARGET_DWARF_R13), 0x04u, (uint8_t)(0x80u | BUSTER_WF_TARGET_DWARF_R14), 0x05u,
        (uint8_t)(0x80u | BUSTER_WF_TARGET_DWARF_R15), 0x06u, (uint8_t)(0x80u | BUSTER_WF_TARGET_DWARF_R12), 0x07u,
        0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
        0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    },
};

static const uint8_t wf_eh_fde_cfi_len[6] __attribute__((section(".rodata.wf_eh"))) = {
    8u, 11u, 13u, 15u, 17u, 19u,
};

// CFI emitted at `ret` (immediately after `leave`): DW_CFA_def_cfa rsp, 8; DW_CFA_restore rbp; DW_CFA_restore
// for each callee-saved register pushed in the prologue. Length is 4 + assigned (4..9 bytes); zero-padded to 16
// bytes so callers copy it with one 16-byte SIMD store inside BUSTER_WF_EH_FDE_SLACK.
static const uint8_t wf_eh_ret_cfi[6][16] __attribute__((section(".rodata.wf_eh"), aligned(16))) = {
    { 0x0cu, BUSTER_WF_TARGET_DWARF_RSP, 0x08u, (uint8_t)(0xc0u | BUSTER_WF_TARGET_DWARF_RBP) },
    { 0x0cu, BUSTER_WF_TARGET_DWARF_RSP, 0x08u, (uint8_t)(0xc0u | BUSTER_WF_TARGET_DWARF_RBP), (uint8_t)(0xc0u | BUSTER_WF_TARGET_DWARF_RBX) },
    { 0x0cu, BUSTER_WF_TARGET_DWARF_RSP, 0x08u, (uint8_t)(0xc0u | BUSTER_WF_TARGET_DWARF_RBP), (uint8_t)(0xc0u | BUSTER_WF_TARGET_DWARF_RBX),
      (uint8_t)(0xc0u | BUSTER_WF_TARGET_DWARF_R13) },
    { 0x0cu, BUSTER_WF_TARGET_DWARF_RSP, 0x08u, (uint8_t)(0xc0u | BUSTER_WF_TARGET_DWARF_RBP), (uint8_t)(0xc0u | BUSTER_WF_TARGET_DWARF_RBX),
      (uint8_t)(0xc0u | BUSTER_WF_TARGET_DWARF_R13), (uint8_t)(0xc0u | BUSTER_WF_TARGET_DWARF_R14) },
    { 0x0cu, BUSTER_WF_TARGET_DWARF_RSP, 0x08u, (uint8_t)(0xc0u | BUSTER_WF_TARGET_DWARF_RBP), (uint8_t)(0xc0u | BUSTER_WF_TARGET_DWARF_RBX),
      (uint8_t)(0xc0u | BUSTER_WF_TARGET_DWARF_R13), (uint8_t)(0xc0u | BUSTER_WF_TARGET_DWARF_R14), (uint8_t)(0xc0u | BUSTER_WF_TARGET_DWARF_R15) },
    { 0x0cu, BUSTER_WF_TARGET_DWARF_RSP, 0x08u, (uint8_t)(0xc0u | BUSTER_WF_TARGET_DWARF_RBP), (uint8_t)(0xc0u | BUSTER_WF_TARGET_DWARF_RBX),
      (uint8_t)(0xc0u | BUSTER_WF_TARGET_DWARF_R13), (uint8_t)(0xc0u | BUSTER_WF_TARGET_DWARF_R14), (uint8_t)(0xc0u | BUSTER_WF_TARGET_DWARF_R15),
      (uint8_t)(0xc0u | BUSTER_WF_TARGET_DWARF_R12) },
};

// CFI emitted for an interior `ret`: DW_CFA_remember_state, wf_eh_ret_cfi[assigned], DW_CFA_advance_loc 1,
// DW_CFA_restore_state. Length is 7 + assigned (7..12 bytes); zero-padded to 16 bytes for one SIMD store.
static const uint8_t wf_eh_mid_ret_cfi[6][16] __attribute__((section(".rodata.wf_eh"), aligned(16))) = {
    { 0x0au, 0x0cu, BUSTER_WF_TARGET_DWARF_RSP, 0x08u, (uint8_t)(0xc0u | BUSTER_WF_TARGET_DWARF_RBP), 0x41u, 0x0bu },
    { 0x0au, 0x0cu, BUSTER_WF_TARGET_DWARF_RSP, 0x08u, (uint8_t)(0xc0u | BUSTER_WF_TARGET_DWARF_RBP),
      (uint8_t)(0xc0u | BUSTER_WF_TARGET_DWARF_RBX), 0x41u, 0x0bu },
    { 0x0au, 0x0cu, BUSTER_WF_TARGET_DWARF_RSP, 0x08u, (uint8_t)(0xc0u | BUSTER_WF_TARGET_DWARF_RBP),
      (uint8_t)(0xc0u | BUSTER_WF_TARGET_DWARF_RBX), (uint8_t)(0xc0u | BUSTER_WF_TARGET_DWARF_R13), 0x41u, 0x0bu },
    { 0x0au, 0x0cu, BUSTER_WF_TARGET_DWARF_RSP, 0x08u, (uint8_t)(0xc0u | BUSTER_WF_TARGET_DWARF_RBP),
      (uint8_t)(0xc0u | BUSTER_WF_TARGET_DWARF_RBX), (uint8_t)(0xc0u | BUSTER_WF_TARGET_DWARF_R13),
      (uint8_t)(0xc0u | BUSTER_WF_TARGET_DWARF_R14), 0x41u, 0x0bu },
    { 0x0au, 0x0cu, BUSTER_WF_TARGET_DWARF_RSP, 0x08u, (uint8_t)(0xc0u | BUSTER_WF_TARGET_DWARF_RBP),
      (uint8_t)(0xc0u | BUSTER_WF_TARGET_DWARF_RBX), (uint8_t)(0xc0u | BUSTER_WF_TARGET_DWARF_R13),
      (uint8_t)(0xc0u | BUSTER_WF_TARGET_DWARF_R14), (uint8_t)(0xc0u | BUSTER_WF_TARGET_DWARF_R15), 0x41u, 0x0bu },
    { 0x0au, 0x0cu, BUSTER_WF_TARGET_DWARF_RSP, 0x08u, (uint8_t)(0xc0u | BUSTER_WF_TARGET_DWARF_RBP),
      (uint8_t)(0xc0u | BUSTER_WF_TARGET_DWARF_RBX), (uint8_t)(0xc0u | BUSTER_WF_TARGET_DWARF_R13),
      (uint8_t)(0xc0u | BUSTER_WF_TARGET_DWARF_R14), (uint8_t)(0xc0u | BUSTER_WF_TARGET_DWARF_R15),
      (uint8_t)(0xc0u | BUSTER_WF_TARGET_DWARF_R12), 0x41u, 0x0bu },
};

// DW_CFA_def_cfa_expression [DW_OP_breg6 0; DW_OP_deref; DW_OP_plus_uconst 16]: CFA = [rbp] + 16 for realigned frames.
static const uint8_t wf_eh_realign_expr[7] __attribute__((section(".rodata.wf_eh"))) = {
    0x0fu, 0x05u, (uint8_t)(0x70u + BUSTER_WF_TARGET_DWARF_RBP), 0x00u, 0x06u, 0x23u, 0x10u,
};

// Bitmask of DWARF register numbers already saved by the prologue's `assigned` pushes.
static const uint32_t wf_eh_saved_masks[6] __attribute__((section(".rodata.wf_eh"))) = {
    0u,
    UINT32_C(1) << BUSTER_WF_TARGET_DWARF_RBX,
    (UINT32_C(1) << BUSTER_WF_TARGET_DWARF_RBX) | (UINT32_C(1) << BUSTER_WF_TARGET_DWARF_R13),
    (UINT32_C(1) << BUSTER_WF_TARGET_DWARF_RBX) | (UINT32_C(1) << BUSTER_WF_TARGET_DWARF_R13) | (UINT32_C(1) << BUSTER_WF_TARGET_DWARF_R14),
    (UINT32_C(1) << BUSTER_WF_TARGET_DWARF_RBX) | (UINT32_C(1) << BUSTER_WF_TARGET_DWARF_R13) | (UINT32_C(1) << BUSTER_WF_TARGET_DWARF_R14) |
        (UINT32_C(1) << BUSTER_WF_TARGET_DWARF_R15),
    (UINT32_C(1) << BUSTER_WF_TARGET_DWARF_RBX) | (UINT32_C(1) << BUSTER_WF_TARGET_DWARF_R13) | (UINT32_C(1) << BUSTER_WF_TARGET_DWARF_R14) |
        (UINT32_C(1) << BUSTER_WF_TARGET_DWARF_R15) | (UINT32_C(1) << BUSTER_WF_TARGET_DWARF_R12),
};

// Whether the function's prologue jumps to a frame realignment stub where its `sub rsp` would be: E9 rel32 66 90,
// which no other function has there (it is 48 81 EC or 48 83 EC). The text buffer keeps 64 bytes of headroom past
// text_used.
static inline __attribute__((always_inline)) uint32_t wf_eh_realigned(const uint8_t* fn, uint32_t size, uint32_t assigned)
{
    const uint32_t joff = 5u + 2u * assigned;
    const uint8_t* const sub = fn + joff;
    return (uint32_t)(joff + 7u <= size) & (uint32_t)(sub[0] == 0xE9u) & (uint32_t)(sub[5] == 0x66u) & (uint32_t)(sub[6] == 0x90u);
}

static inline __attribute__((always_inline)) uint32_t wf_eh_adv_len(uint32_t delta)
{
    return (uint32_t)(delta != 0u) + (uint32_t)(delta >= 64u) + (uint32_t)(delta >= 256u) + 2u * (uint32_t)(delta >= 65536u);
}

static inline __attribute__((always_inline)) uint32_t wf_eh_ord_rec(uint32_t assigned, uint32_t size)
{
    const uint32_t prol = 5u + 2u * assigned;
    const uint32_t base = 17u + (uint32_t)wf_eh_fde_cfi_len[assigned];
    const uint32_t tail = size > prol + 1u ? wf_eh_adv_len((size - 1u) - prol) + 4u + assigned : 0u;
    return (base + tail + 3u) & ~3u;
}

// Branchless DW_CFA_advance_loc{,1,2,4}: writes 8 bytes within BUSTER_WF_EH_FDE_SLACK and returns the next offset.
static inline __attribute__((always_inline)) uint32_t wf_eh_emit_adv(uint8_t* dst, uint32_t n, uint32_t delta)
{
    const uint32_t ge64 = (uint32_t)(delta >= 64u);
    const uint32_t ge256 = (uint32_t)(delta >= 256u);
    const uint32_t ge64k = (uint32_t)(delta >= 65536u);
    const uint64_t big = (uint64_t)(2u + ge256 + ge64k) | ((uint64_t)delta << 8);
    const uint64_t word = ge64 != 0u ? big : (uint64_t)(0x40u | delta);
    memcpy(dst + n, &word, sizeof(word));
    return n + (uint32_t)(delta != 0u) + ge64 + ge256 + 2u * ge64k;
}

static inline __attribute__((always_inline)) uint32_t wf_eh_emit_vec16(uint8_t* dst, uint32_t n, const uint8_t src[16], uint32_t len)
{
    _mm_storeu_si128((__m128i*)(dst + n), _mm_load_si128((const __m128i*)src));
    return n + len;
}

static inline __attribute__((always_inline)) uint32_t wf_eh_emit_bytes(uint8_t* dst, uint32_t n, const uint8_t* src, uint32_t len)
{
    if (len != 0u)
    {
        memcpy(dst + n, src, len);
    }
    return n + len;
}

#if BUSTER_WF_CHECK_LABELS
// Where the unit's functions from the optimizer's code generator start in .text, in order (#6396). The others are -O0's, in buster-opt too,
// and the check holds them to all of that code's rules.
static uint32_t wf_eh_optimized[BUSTER_WF_MAX_SYMS];
static uint32_t wf_eh_optimized_count;

BUSTER_WF_COLD
__attribute__((unused)) static void wf_eh_note_optimized(uint32_t start)
{
    if (wf_eh_optimized_count < BUSTER_WF_MAX_SYMS)
    {
        wf_eh_optimized[wf_eh_optimized_count] = start;
        wf_eh_optimized_count += 1u;
    }
}
#endif

// 1 for a function that starts at VALUE in .text and is the optimizer's. Only the check asks.
static inline __attribute__((always_inline)) uint32_t wf_eh_is_optimized(uint32_t value)
{
    uint32_t found = 0u;
#if BUSTER_WF_CHECK_LABELS
    uint32_t lo = 0u;
    uint32_t hi = wf_eh_optimized_count;
    while (lo < hi)
    {
        const uint32_t mid = lo + (hi - lo) / 2u;
        lo = wf_eh_optimized[mid] < value ? mid + 1u : lo;
        hi = wf_eh_optimized[mid] < value ? hi : mid;
    }
    found = lo < wf_eh_optimized_count && wf_eh_optimized[lo] == value ? 1u : 0u;
#else
    BUSTER_UNUSED(value);
#endif
    return found;
}

// Returns the number of callee-saved pushes from the function's prologue bytes, and ANDs whether the prologue and
// epilogue bytes match the encoder's ordinary frame contract into `valid_io`. The caller guarantees 16 readable bytes
// at `fn` (the text buffer keeps 64 bytes of headroom past text_used); the validation stays branchless so one unit only
// fails once after the scan.
static inline __attribute__((always_inline)) uint32_t wf_eh_prologue_assigned(const uint8_t* fn, uint32_t size, uint32_t* valid_io,
                                                                              __m128i pattern, uint32_t optimized)
{
    const __m128i bytes = _mm_loadu_si128((const __m128i*)fn);
    const uint32_t match = (uint32_t)_mm_cmpeq_epi8_mask(bytes, pattern);
    const uint32_t first_mismatch = ((~match) & 0x7fe0u) | 0x8000u;
    const uint32_t assigned = (_tzcnt_u32(first_mismatch) - 5u) >> 1;
#if BUSTER_WF_CHECK_LABELS
    const uint8_t* const sub = fn + 5u + 2u * assigned;
    uint32_t subword = 0u;
    memcpy(&subword, sub, sizeof(subword));
    const uint32_t ending = size >= 2u ? size - 2u : 0u;
    uint16_t endword = 0u;
    memcpy(&endword, fn + ending, sizeof(endword));
    const uint32_t ok_prefix = (uint32_t)((match & 0x1fu) == 0x1fu);
    const uint32_t ok_len = (uint32_t)(5u + 2u * assigned + 4u <= size);
    // A realigned frame's prologue jumps to its stub there, and the stub, which ends the function, jumps back (#5571).
    const uint32_t realigned = (uint32_t)((subword & 0xffu) == 0xe9u);
    const uint32_t ok_sub = (uint32_t)((subword & 0x00ffffffu) == 0x00ec8148u) |
                            (uint32_t)((subword & 0x00ffffffu) == 0x00ec8348u) | realigned;
    const uint32_t ok_end = (uint32_t)(size >= 2u) & ((uint32_t)(endword == 0xc3c9u) | realigned);
    // K-Emit's functions have the same pushes, which is all that .eh_frame says of them, but no `sub` where the frame is empty, and blocks behind
    // the `leave; ret`, or no end at all.
    *valid_io &= ok_prefix & (optimized | (ok_len & ok_sub & ok_end));
#else
    BUSTER_UNUSED(optimized);
    BUSTER_UNUSED(size);
    BUSTER_UNUSED(valid_io);
#endif
    return assigned;
}

// Marks the symbols FIRST to LAST that the COUNT relocations name, in MARKS. All others mark the one before FIRST, which nobody reads:
// which relocations name one of them is as good as random, so a branch on that would be mispredicted.
static inline __attribute__((always_inline)) void wf_mark_named_syms(const WfObjReloc* relocs, uint32_t count, uint32_t first, uint32_t last, uint32_t* marks)
{
    const uint32_t* const words = (const uint32_t*)relocs;
    const __m512i v_last = _mm512_set1_epi32((int)last);
    const __m512i v_over = _mm512_set1_epi32((int)(last - first + 1u));
    const __m512i v_pick = _mm512_setr_epi32(1, 5, 9, 13, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
    for (uint32_t i = 0u; i < count; i += 4u)
    {
        const uint32_t left = count - i;
        const __mmask16 lanes = (__mmask16)_bzhi_u32(0x2222u, left < 4u ? left * 4u : 16u);
        const __m512i r = _mm512_maskz_loadu_epi32(lanes, words + (size_t)i * 4u);
        const __m512i below = _mm512_min_epu32(_mm512_sub_epi32(v_last, r), v_over);
        const __m128i named = _mm512_castsi512_si128(_mm512_permutexvar_epi32(v_pick, _mm512_sub_epi32(v_last, below)));
        const uint64_t low = (uint64_t)_mm_cvtsi128_si64(named);
        const uint64_t high = (uint64_t)_mm_extract_epi64(named, 1);
        marks[(uint32_t)low] = 1u;
        marks[low >> 32u] = 1u;
        marks[(uint32_t)high] = 1u;
        marks[high >> 32u] = 1u;
    }
}

// Finds the undefined functions and objects that no relocation names, which the object leaves out, as clang's and gcc's do: a linker
// takes a member out of a static library for each name that is open. An `extern` object gets its symbol where it is declared (#6318), and
// a function where it is mentioned, which may need no address, as in `!f` or `_Bool b = f` (#6423). Sets a bit in LEFT_OUT for each such
// symbol, and returns how many there are. The symbols themselves stay as they are.
// sym_remap is free here. This runs once for a unit, so it is in .text.wf_cold_end, where it moves no hot code.
BUSTER_WF_COLD_END
static uint32_t wf_find_unnamed_symbols(WfEngine* eng, uint64_t left_out[BUSTER_WF_MAX_SYMS / 64u],
                                        const WfObjReloc* extra_relocs, uint32_t extra_reloc_count)
{
    _Static_assert(offsetof(WfObjSym, shndx) == 12u && offsetof(WfObjSym, type) == 15u, "the last word of a symbol");
    _Static_assert(offsetof(WfObjReloc, sym_idx) == 4u && sizeof(WfObjReloc) == 16u, "the second word of a relocation");
    const uint32_t sym_end = eng->sym_count;
    const __m512i v_what = _mm512_set1_epi32((int)((uint32_t)BUSTER_WF_SYM_TYPE_MASK << 24 | UINT32_C(0xffff)));
    uint32_t first = UINT32_MAX;
    uint32_t last = 0u;
    for (uint32_t i = 0u; i < sym_end; i += 64u)
    {
        uint64_t open = 0u;
        for (uint32_t k = 0u; k < 64u && i + k < sym_end; k += 4u)
        {
            const uint32_t left = sym_end - i - k;
            const __mmask16 lanes = (__mmask16)_bzhi_u32(0x8888u, left < 4u ? left * 4u : 16u);
            const __m512i what = _mm512_and_si512(_mm512_maskz_loadu_epi32(lanes, eng->syms + i + k), v_what);
            _Static_assert(SHN_UNDEF == 0 && STT_NOTYPE == 0, "an undefined function has zeros there");
            const uint32_t m = _mm512_mask_testn_epi32_mask(lanes, what, what) |
                               _mm512_mask_cmpeq_epi32_mask(lanes, what, _mm512_set1_epi32(STT_OBJECT << 24)) |
                               _mm512_mask_cmpeq_epi32_mask(lanes, what, _mm512_set1_epi32(STT_TLS << 24));
            open |= (uint64_t)_pext_u32(m, 0x8888u) << k;
        }
        open &= i == 0u ? ~UINT64_C(1) : ~UINT64_C(0); // symbol 0 is none
        left_out[i / 64u] = open;
        first = open != 0u && first == UINT32_MAX ? i + (uint32_t)_tzcnt_u64(open) : first;
        last = open != 0u ? i + 63u - (uint32_t)_lzcnt_u64(open) : last;
    }
    uint32_t count = 0u;
    if (first <= last)
    {
        uint32_t* const marks = eng->sym_remap;
        memset(marks + first, 0, (size_t)(last - first + 1u) * sizeof(marks[0]));
        wf_mark_named_syms(eng->relocs, eng->reloc_count, first, last, marks);
        wf_mark_named_syms(eng->data_relocs, eng->data_reloc_count, first, last, marks);
        wf_mark_named_syms(eng->init_other.relocs, eng->init_other.reloc_count, first, last, marks);
        if (BUSTER_UNLIKELY(extra_reloc_count != 0u))
        {
            wf_mark_named_syms(extra_relocs, extra_reloc_count, first, last, marks);
        }
        if (BUSTER_UNLIKELY(eng->init_fn_count != 0u))
        {
            for (uint32_t i = 0u; i < eng->init_fn_count; i += 1u)
            {
                const uint32_t si = eng->ident_sym_idx[eng->init_fns[i].name_id];
                if (si >= first && si <= last)
                {
                    marks[si] = 1u;
                }
            }
        }
        for (uint32_t w = first / 64u; w <= last / 64u; w += 1u)
        {
            // The marks before FIRST and after LAST are old ones, but no symbol there is open.
            uint64_t unnamed = 0u;
            for (uint32_t k = 0u; k < 64u; k += 16u)
            {
                const __m512i m = _mm512_loadu_si512(marks + (size_t)w * 64u + k);
                unnamed |= (uint64_t)_mm512_testn_epi32_mask(m, m) << k;
            }
            left_out[w] &= unnamed;
            count += (uint32_t)_mm_popcnt_u64(left_out[w]);
        }
    }
    return count;
}

__attribute__((noinline, cold BUSTER_WF_PLACED(".text.wf_eh")))
static void wf_eh_mark_aliases(WfEngine* eng)
{
    memset(eng->sym_remap, 0, (size_t)eng->sym_count * sizeof(eng->sym_remap[0]));
    for (uint32_t ai = 0u; ai < eng->sym_alias_count; ai += 1u)
    {
        const uint32_t asym = eng->ident_sym_idx[eng->sym_aliases[ai].alias_id];
        if (asym != 0u && asym < eng->sym_count)
        {
            eng->sym_remap[asym] = 1u;
        }
    }
}

static const uint8_t wf_eh_ev_prio[8] __attribute__((section(".rodata.wf_eh"))) = {
    0u, 2u, 2u, 1u, 3u, 3u, 0u, 4u,
};

static inline __attribute__((always_inline)) bool wf_eh_ev_less(WfEhEvent a, WfEhEvent b)
{
    bool less = a.text_off < b.text_off;
    if (a.text_off == b.text_off)
    {
        const uint8_t pa = wf_eh_ev_prio[a.kind & 7u];
        const uint8_t pb = wf_eh_ev_prio[b.kind & 7u];
        less = pa != pb ? pa < pb : a.reg < b.reg;
    }
    return less;
}

// Iterative heapsort so buster-cc never pulls glibc's qsort (cc_glibc.allow) or recurses (check-call-graph).
__attribute__((noinline, cold BUSTER_WF_PLACED(".text.wf_eh")))
static void wf_eh_sort_events(WfEhEvent* ev, uint32_t count)
{
    uint32_t start = count / 2u;
    uint32_t end = count;
    while (end > 1u)
    {
        if (start > 0u)
        {
            start -= 1u;
        }
        else
        {
            end -= 1u;
            const WfEhEvent tmp = ev[end];
            ev[end] = ev[0];
            ev[0] = tmp;
        }
        uint32_t root = start;
        bool sifting = true;
        while (sifting && root * 2u + 1u < end)
        {
            uint32_t child = root * 2u + 1u;
            if (child + 1u < end && wf_eh_ev_less(ev[child], ev[child + 1u]))
            {
                child += 1u;
            }
            if (wf_eh_ev_less(ev[root], ev[child]))
            {
                const WfEhEvent tmp = ev[root];
                ev[root] = ev[child];
                ev[child] = tmp;
                root = child;
            }
            else
            {
                sifting = false;
            }
        }
    }
}

// Branchless lower-bound search for the first event with text_off >= start, then scans the short [start, end) run.
// Symbol-table order jumps backwards across .text for forward-declared functions, so a linear cursor scan degrades
// to O(fns * events); this fixed-trip cmov search stays O(log events) with zero data-dependent loop branches.
static inline __attribute__((always_inline)) void wf_eh_ev_range(const WfEhEvent* events, uint32_t count,
                                                                 uint32_t start, uint32_t end,
                                                                 uint32_t* lo_out, uint32_t* hi_out)
{
    uint32_t lo = 0u;
    uint32_t len = count;
    while (len > 1u)
    {
        const uint32_t half = len >> 1u;
        lo = events[lo + half].text_off < start ? lo + half : lo;
        len -= half;
    }
    lo += (uint32_t)(lo < count && events[lo].text_off < start);
    uint32_t hi = lo;
    while (hi < count && events[hi].text_off < end)
    {
        hi += 1u;
    }
    *lo_out = lo;
    *hi_out = hi;
}

static inline __attribute__((always_inline)) uint32_t wf_eh_step_adv(uint8_t* dst, uint32_t n, uint32_t delta, bool write)
{
    return write ? wf_eh_emit_adv(dst, n, delta) : n + wf_eh_adv_len(delta);
}

static inline __attribute__((always_inline)) uint32_t wf_eh_step_vec16(uint8_t* dst, uint32_t n, const uint8_t src[16], uint32_t len, bool write)
{
    return write ? wf_eh_emit_vec16(dst, n, src, len) : n + len;
}

static inline __attribute__((always_inline)) uint32_t wf_eh_step_bytes(uint8_t* dst, uint32_t n, const uint8_t* src, uint32_t len, bool write)
{
    return write ? wf_eh_emit_bytes(dst, n, src, len) : n + len;
}

// Measures (write == false) or writes (write == true) one special FDE: realigned frames (body + epilogue + stub),
// -O0 rbx borrows, and -O2 mid/multi/no-ret or borrowed-register functions. One inline builder drives both passes so
// sizes always match while constant-folding all write checks away.
static inline __attribute__((always_inline)) uint32_t wf_eh_build_special_impl(const WfEngine* eng, const uint8_t* fn_code, uint32_t value,
                                                                               uint32_t size, uint32_t assigned, bool is_realign,
                                                                               uint32_t ev_lo, uint32_t ev_hi, uint32_t off,
                                                                               uint8_t* dst, bool write)
{
    const uint32_t prol = 5u + 2u * assigned;
    const uint32_t cfi_len = wf_eh_fde_cfi_len[assigned];
    const uint32_t saved_mask = wf_eh_saved_masks[assigned];
    if (write)
    {
        _mm512_storeu_si512((void*)dst, _mm512_load_si512((const void*)wf_eh_fde_template[assigned]));
        const uint32_t cie = off + 4u;
        memcpy(dst + 4u, &cie, sizeof(cie));
        memcpy(dst + 12u, &size, sizeof(size));
    }
    uint32_t n = 17u + cfi_len;
    uint32_t pc = prol;
    uint32_t stub = 0u;
    uint32_t after_mov_rbp = 0u;
    if (BUSTER_UNLIKELY(is_realign))
    {
        int32_t rel32 = 0;
        memcpy(&rel32, fn_code + prol + 1u, sizeof(rel32));
        stub = prol + 5u + (uint32_t)rel32;
        after_mov_rbp = stub - 2u - 4u * assigned;
        n = wf_eh_step_adv(dst, n, 7u, write);
        n = wf_eh_step_bytes(dst, n, wf_eh_realign_expr, sizeof(wf_eh_realign_expr), write);
        pc = prol + 7u;
    }
    bool has_no_end_ret = false;
    bool has_explicit_ret = false;
    for (uint32_t i = ev_lo; i < ev_hi; i += 1u)
    {
        const WfEhEvent ev = eng->eh_events[i];
        const uint32_t ev_off = ev.text_off - value;
        if (ev.kind == WF_EH_EV_RET_MID && ev_off >= pc && ev_off + 1u < size)
        {
            has_explicit_ret = true;
            n = wf_eh_step_adv(dst, n, ev_off - pc, write);
            n = wf_eh_step_vec16(dst, n, wf_eh_mid_ret_cfi[assigned], 7u + assigned, write);
            pc = ev_off + 1u;
        }
        else if (ev.kind == WF_EH_EV_RET_END && ev_off >= pc && ev_off < size)
        {
            has_explicit_ret = true;
            n = wf_eh_step_adv(dst, n, ev_off - pc, write);
            n = wf_eh_step_vec16(dst, n, wf_eh_ret_cfi[assigned], 4u + assigned, write);
            pc = ev_off;
        }
        else if (ev.kind == WF_EH_EV_NO_END_RET)
        {
            has_no_end_ret = true;
        }
        else if (ev.kind == WF_EH_EV_REG_AT_RSP || ev.kind == WF_EH_EV_REG_IN_REG || ev.kind == WF_EH_EV_REG_RESTORE)
        {
            if (((saved_mask >> ev.reg) & 1u) == 0u && ev_off >= pc && ev_off < size)
            {
                n = wf_eh_step_adv(dst, n, ev_off - pc, write);
                pc = ev_off;
                if (ev.kind == WF_EH_EV_REG_AT_RSP)
                {
                    const uint8_t op[5] = { 0x10u, ev.reg, 0x02u, (uint8_t)(0x70u + BUSTER_WF_TARGET_DWARF_RSP), 0x00u };
                    n = wf_eh_step_bytes(dst, n, op, sizeof(op), write);
                }
                else if (ev.kind == WF_EH_EV_REG_IN_REG)
                {
                    const uint8_t op[3] = { 0x09u, ev.reg, ev.src_reg };
                    n = wf_eh_step_bytes(dst, n, op, sizeof(op), write);
                }
                else
                {
                    const uint8_t op[1] = { (uint8_t)(0xc0u | ev.reg) };
                    n = wf_eh_step_bytes(dst, n, op, sizeof(op), write);
                }
            }
        }
    }
    if (BUSTER_UNLIKELY(is_realign && stub > pc && stub + 8u <= size && after_mov_rbp >= pc))
    {
        const uint8_t def_rbp[3] = { 0x0cu, BUSTER_WF_TARGET_DWARF_RBP, 0x10u };
        n = wf_eh_step_adv(dst, n, after_mov_rbp - pc, write);
        n = wf_eh_step_bytes(dst, n, def_rbp, sizeof(def_rbp), write);
        pc = after_mov_rbp;
        n = wf_eh_step_adv(dst, n, (stub - 1u) - pc, write);
        n = wf_eh_step_vec16(dst, n, wf_eh_mid_ret_cfi[assigned], 7u + assigned, write);
        pc = stub;
        n = wf_eh_step_adv(dst, n, (size - 5u) - pc, write);
        n = wf_eh_step_bytes(dst, n, wf_eh_realign_expr, sizeof(wf_eh_realign_expr), write);
    }
    else if (!is_realign && !has_no_end_ret && !has_explicit_ret && size > pc + 1u)
    {
        n = wf_eh_step_adv(dst, n, (size - 1u) - pc, write);
        n = wf_eh_step_vec16(dst, n, wf_eh_ret_cfi[assigned], 4u + assigned, write);
    }
    const uint32_t rec = (n + 3u) & ~3u;
    if (write)
    {
        const uint32_t zero = 0u;
        memcpy(dst + n, &zero, sizeof(zero));
        const uint32_t len = rec - 4u;
        memcpy(dst, &len, sizeof(len));
    }
    return rec;
}

__attribute__((noinline BUSTER_WF_PLACED(".text.wf_eh")))
static uint32_t wf_eh_measure_special(const WfEngine* eng, const uint8_t* fn_code, uint32_t value, uint32_t size, uint32_t assigned,
                                      bool is_realign, uint32_t ev_lo, uint32_t ev_hi)
{
    return wf_eh_build_special_impl(eng, fn_code, value, size, assigned, is_realign, ev_lo, ev_hi, 0u, NULL, false);
}

__attribute__((noinline BUSTER_WF_PLACED(".text.wf_eh")))
static uint32_t wf_eh_write_special(const WfEngine* eng, const uint8_t* fn_code, uint32_t value, uint32_t size, uint32_t assigned,
                                    bool is_realign, uint32_t ev_lo, uint32_t ev_hi, uint32_t off, uint8_t* dst)
{
    return wf_eh_build_special_impl(eng, fn_code, value, size, assigned, is_realign, ev_lo, ev_hi, off, dst, true);
}

// Marks each special function of the compacted list (bit 23) and adjusts total size in a pass of its own so that a
// unit with only ordinary functions pays nothing in the scan above (#5571, #6568).
__attribute__((noinline BUSTER_WF_PLACED(".text.wf_eh")))
static uint32_t wf_eh_mark_special(WfEngine* eng, uint32_t* list, uint32_t count, uint32_t total)
{
    const uint32_t ev_count = eng->eh_event_count;
    if (ev_count > 1u)
    {
        bool sorted = true;
        for (uint32_t i = 1u; i < ev_count && sorted; i += 1u)
        {
            sorted = !wf_eh_ev_less(eng->eh_events[i], eng->eh_events[i - 1u]);
        }
        if (BUSTER_UNLIKELY(!sorted))
        {
            wf_eh_sort_events(eng->eh_events, ev_count);
        }
    }
    const uint8_t* const syms = (const uint8_t*)eng->syms;
    const bool has_realign = eng->realign_fn_count != 0u;
    for (uint32_t fi = 0u; fi < count; fi += 1u)
    {
        const uint32_t entry = list[fi];
        const uint32_t assigned = entry >> 20u;
        uint32_t value = 0u;
        uint32_t size = 0u;
        memcpy(&value, syms + (entry & 0xfffffu) + 4u, sizeof(value));
        memcpy(&size, syms + (entry & 0xfffffu) + 8u, sizeof(size));
        const bool is_realign = has_realign && wf_eh_realigned(eng->text + value, size, assigned) != 0u;
        uint32_t ev_lo = 0u;
        uint32_t ev_hi = 0u;
        if (ev_count != 0u)
        {
            wf_eh_ev_range(eng->eh_events, ev_count, value, value + size, &ev_lo, &ev_hi);
        }
        if (is_realign || ev_lo < ev_hi)
        {
            const uint32_t ord = wf_eh_ord_rec(assigned, size);
            const uint32_t spec = wf_eh_measure_special(eng, eng->text + value, value, size, assigned, is_realign, ev_lo, ev_hi);
            list[fi] = entry | (1u << 23u);
            total = total - ord + spec;
        }
    }
    return total;
}

typedef struct WfExtraLayout WfExtraLayout;
static uint32_t wf_eh_measure_extra_cold(WfEngine* eng, WfExtraLayout* xl, uint32_t* total_io, uint32_t* valid_io, __m128i pattern);
static void wf_eh_write_extra_cold(const WfEngine* eng, const WfExtraLayout* xl, uint8_t* dst, Elf64_Rela* relas, uint32_t* off_io);

__attribute__((noinline BUSTER_WF_PLACED(".text.wf_eh")))
static bool wf_eh_frame_measure(WfEngine* eng, WfExtraLayout* xl, uint32_t* total_out, uint32_t* count_out)
{
    bool ok = true;
    uint32_t total = BUSTER_WF_EH_CIE_SIZE;
    uint32_t all_valid = 1u;
    const uint32_t sym_count = eng->sym_count;
    const bool alias_marked = eng->sym_alias_count != 0u;
    const uint8_t* const syms = (const uint8_t*)eng->syms;
    const uint32_t sym_bytes = sym_count * (uint32_t)sizeof(WfObjSym);
    uint32_t* const remap = eng->sym_remap;
    uint32_t* out = remap;
    const uint8_t* const text = eng->text;
    const __m128i pattern = *(const volatile __m128i*)wf_eh_prologue_pattern;
    // Compact the function list into the front of sym_remap: offset | (assigned << 20). Offsets are 16-byte
    // aligned and below 2^20 (BUSTER_WF_MAX_SYMS is 65536). Each write lands at count <= i - 1, behind the current
    // alias marker read, so alias markers for unvisited symbols stay intact.
    if (BUSTER_LIKELY(!alias_marked))
    {
        for (uint32_t so = (uint32_t)sizeof(WfObjSym); so < sym_bytes; so += (uint32_t)sizeof(WfObjSym))
        {
            uint64_t meta = 0u;
            memcpy(&meta, syms + so + 8u, sizeof(meta));
            const uint64_t frame_bits = meta & UINT64_C(0x0f00ffffffffffff);
            const uint64_t nonempty = frame_bits - UINT64_C(0x0200000100000001);
            if (nonempty < UINT64_C(0xffffffff))
            {
                const uint32_t size = (uint32_t)meta;
                uint32_t value = 0u;
                memcpy(&value, syms + so + 4u, sizeof(value));
                const uint32_t assigned = wf_eh_prologue_assigned(text + value, size, &all_valid, pattern, wf_eh_is_optimized(value));
                total += wf_eh_ord_rec(assigned, size);
                *out = so | (assigned << 20u);
                out += 1;
            }
        }
    }
    else
    {
        for (uint32_t so = (uint32_t)sizeof(WfObjSym); so < sym_bytes; so += (uint32_t)sizeof(WfObjSym))
        {
            uint64_t meta = 0u;
            memcpy(&meta, syms + so + 8u, sizeof(meta));
            const uint64_t frame_bits = meta & UINT64_C(0x0f00ffffffffffff);
            const uint64_t nonempty = frame_bits - UINT64_C(0x0200000100000001);
            if (nonempty < UINT64_C(0xffffffff) && remap[so >> 4u] == 0u)
            {
                const uint32_t size = (uint32_t)meta;
                uint32_t value = 0u;
                memcpy(&value, syms + so + 4u, sizeof(value));
                const uint32_t assigned = wf_eh_prologue_assigned(text + value, size, &all_valid, pattern, wf_eh_is_optimized(value));
                total += wf_eh_ord_rec(assigned, size);
                *out = so | (assigned << 20u);
                out += 1;
            }
        }
    }
    uint32_t count = (uint32_t)(out - remap);
    if (BUSTER_UNLIKELY((eng->realign_fn_count | eng->eh_event_count) != 0u))
    {
        total = wf_eh_mark_special(eng, remap, count, total);
    }
    if (BUSTER_UNLIKELY(xl != NULL))
    {
        count += wf_eh_measure_extra_cold(eng, xl, &total, &all_valid, pattern);
    }
    if (BUSTER_UNLIKELY(all_valid == 0u))
    {
        wf_fail_cold(eng, wf_eh_bad_prologue);
        ok = false;
    }
    *total_out = count != 0u ? total : 0u;
    *count_out = count;
    return ok;
}

__attribute__((noinline BUSTER_WF_PLACED(".text.wf_eh")))
static bool wf_eh_frame_write(WfEngine* eng, const WfExtraLayout* xl, uint8_t* dst, Elf64_Rela* relas, uint32_t total, uint32_t count,
                              uint32_t text_fdes)
{
    bool ok = true;
    memcpy(dst, wf_eh_cie, BUSTER_WF_EH_CIE_SIZE);
    uint32_t off = BUSTER_WF_EH_CIE_SIZE;
    uint8_t* p = dst + BUSTER_WF_EH_CIE_SIZE;
    Elf64_Rela* rela = relas;
    const uint32_t* const remap = eng->sym_remap;
    const uint8_t* const syms = (const uint8_t*)eng->syms;
    const bool has_realign = eng->realign_fn_count != 0u;
    const uint32_t ev_count = eng->eh_event_count;
    for (uint32_t fi = 0u; fi < text_fdes; fi += 1u)
    {
        const uint32_t entry = remap[fi];
        const uint32_t so = entry & 0xfffffu;
        const uint32_t assigned = (entry >> 20u) & 7u;
        const uint32_t special = entry >> 23u;
        uint32_t size = 0u;
        uint32_t value = 0u;
        memcpy(&size, syms + so + 8u, sizeof(size));
        memcpy(&value, syms + so + 4u, sizeof(value));
        *rela = (Elf64_Rela){
            .r_offset = off + 8u,
            .r_info = ELF64_R_INFO(1u, R_X86_64_PC32),
            .r_addend = (int64_t)value,
        };
        rela += 1;
        uint32_t rec = 0u;
        if (BUSTER_LIKELY(special == 0u))
        {
            _mm512_storeu_si512((void*)p, _mm512_load_si512((const void*)wf_eh_fde_template[assigned]));
            const uint32_t cie = off + 4u;
            const uint32_t prol = 5u + 2u * assigned;
            uint32_t n = 17u + (uint32_t)wf_eh_fde_cfi_len[assigned];
            if (size > prol + 1u)
            {
                n = wf_eh_emit_adv(p, n, (size - 1u) - prol);
                n = wf_eh_emit_vec16(p, n, wf_eh_ret_cfi[assigned], 4u + assigned);
            }
            rec = (n + 3u) & ~3u;
            const uint32_t len = rec - 4u;
            memcpy(p, &len, sizeof(len));
            memcpy(p + 4u, &cie, sizeof(cie));
            memcpy(p + 12u, &size, sizeof(size));
        }
        else
        {
            const bool is_realign = has_realign && wf_eh_realigned(eng->text + value, size, assigned) != 0u;
            uint32_t ev_lo = 0u;
            uint32_t ev_hi = 0u;
            if (ev_count != 0u)
            {
                wf_eh_ev_range(eng->eh_events, ev_count, value, value + size, &ev_lo, &ev_hi);
            }
            rec = wf_eh_write_special(eng, eng->text + value, value, size, assigned, is_realign, ev_lo, ev_hi, off, p);
        }
        off += rec;
        p += rec;
    }
    if (BUSTER_UNLIKELY(xl != NULL && text_fdes < count))
    {
        wf_eh_write_extra_cold(eng, xl, dst, rela, &off);
        rela += count - text_fdes;
    }
    if (off != total || (uint32_t)(rela - relas) != count)
    {
        wf_fail_cold(eng, wf_eh_bad_count);
        ok = false;
    }
    return ok;
}

// Where the optional unwind sections stand.
typedef struct WfEhLayout WfEhLayout;
struct WfEhLayout
{
    uint32_t frame_off;
    uint32_t frame_size;
    uint32_t fdes;
    uint32_t rela_off;
    uint32_t rela_size;
    uint32_t sh_frame;
    uint32_t sh_rela;
};

// Sections that attributes add to an object (#5572): one per `section("name")` that places a data, read-only or zero
// object, and one per constructor or destructor priority, each with its .rela section when it needs one. The objects
// are copied out of .data/.rodata/.bss into their section, in declaration order, each at its own alignment: the
// `aligned` attribute's, else the largest power of two up to 16 that divides its size, which is at least its type's
// alignment and packs consecutive objects of one type with no padding, as `__start_NAME` arrays need. Their symbols
// move with them (a pseudo section index BUSTER_WF_SH_EXTRA | n that the symbol table writer maps) and so do the
// .rela.data entries inside them; the bytes left behind in .data are not referenced.
#define BUSTER_WF_MAX_EXTRA_SECS 32u
#define BUSTER_WF_SH_EXTRA 0x8000u
#define BUSTER_WF_EXTRA_NAMED 0u
#define BUSTER_WF_EXTRA_NOBITS 1u
#define BUSTER_WF_EXTRA_TEXT 2u
#define BUSTER_WF_EXTRA_INIT 3u
#define BUSTER_WF_EXTRA_FINI 4u

typedef struct WfExtraSec WfExtraSec;
struct WfExtraSec
{
    uint32_t name_id;
    uint32_t prio;
    uint32_t kind;
    uint32_t write;
    uint32_t align;
    uint32_t size;
    uint32_t nrel;
    uint32_t rel_w;
    uint32_t off;
    uint32_t rel_off;
    uint32_t sh;
    uint32_t sh_rel;
    uint32_t sec_sym;
    uint32_t name_off;
    uint32_t rel_name_off;
};

typedef struct WfExtraObj WfExtraObj;
struct WfExtraObj
{
    uint32_t src_off;
    uint32_t size;
    uint32_t dst_off;
    uint16_t src_sh;
    uint16_t sec;
};

typedef struct WfExtraFn WfExtraFn;
struct WfExtraFn
{
    uint32_t src_off;
    uint32_t size;
    uint32_t dst_off;
    uint32_t buf_off;
    uint16_t sec;
    uint8_t eh_assigned;
    uint8_t eh_special;
};

typedef struct WfExtraHole WfExtraHole;
struct WfExtraHole
{
    uint32_t start;
    uint32_t end;
    uint32_t cut;
    uint32_t cum_shift;
};

struct WfExtraLayout
{
    uint32_t sec_count;
    uint32_t obj_count;
    uint32_t fn_count;
    uint32_t text_sec_count;
    uint32_t text_fdes;
    uint32_t text_reloc_count;
    uint32_t fn_bytes_size;
    uint32_t data_obj_count;
    uint32_t data_min_off;
    uint32_t data_max_end;
    uint32_t moved_drel;
    uint32_t names_size;
    uint32_t region_size;
    uint32_t sh_count;
    uint32_t max_align;
    uint32_t old_used[3]; // 0 = .rodata, 1 = .data, 2 = .bss
    uint32_t new_used[3];
    uint32_t hole_off[3];
    uint32_t hole_cnt[3];
    WfObjReloc* text_relocs;
    uint8_t* text_reloc_sec;
    uint8_t* fn_bytes;
    WfExtraSec secs[BUSTER_WF_MAX_EXTRA_SECS];
    WfExtraObj objs[BUSTER_WF_MAX_SEC_OBJS];
    WfExtraFn fns[BUSTER_WF_MAX_SEC_OBJS];
    uint16_t data_order[BUSTER_WF_MAX_SEC_OBJS];
    uint16_t fn_order[BUSTER_WF_MAX_SEC_OBJS];
    WfExtraHole holes[BUSTER_WF_MAX_SEC_OBJS];
};

static inline bool wf_name_has_prefix(const uint8_t* name, uint32_t len, const char* prefix)
{
    const size_t pl = strlen(prefix);
    return (size_t)len >= pl && memcmp(name, prefix, pl) == 0 && ((size_t)len == pl || name[pl] == '.');
}

// Insertion sort of moved object indices by src_off (count <= BUSTER_WF_MAX_SEC_OBJS, usually already sorted).
BUSTER_WF_COLD
static void wf_extra_sort_objs(const WfExtraObj* objs, uint16_t* order, uint32_t count)
{
    for (uint32_t i = 1u; i < count; i += 1u)
    {
        const uint16_t key = order[i];
        const uint32_t key_off = objs[key].src_off;
        uint32_t j = i;
        while (j > 0u && objs[order[j - 1u]].src_off > key_off)
        {
            order[j] = order[j - 1u];
            j -= 1u;
        }
        order[j] = key;
    }
}

// The moved .data object holding offset `off` via binary search over sorted .data objects, or obj_count.
BUSTER_WF_COLD
static uint32_t wf_extra_obj_at(const WfExtraLayout* xl, uint32_t off)
{
    uint32_t result = xl->obj_count;
    if (xl->data_obj_count != 0u && off >= xl->data_min_off && off < xl->data_max_end)
    {
        uint32_t lo = 0u;
        uint32_t len = xl->data_obj_count;
        while (len > 1u)
        {
            const uint32_t half = len >> 1u;
            const uint32_t mid = lo + half;
            lo = xl->objs[xl->data_order[mid]].src_off <= off ? mid : lo;
            len -= half;
        }
        const uint32_t cand = xl->data_order[lo];
        const WfExtraObj* const o = &xl->objs[cand];
        if (off >= o->src_off && off - o->src_off < o->size)
        {
            result = cand;
        }
    }
    return result;
}

// Cumulative compaction shift for an offset `off` in a section whose removed holes are sorted by `end`.
BUSTER_WF_COLD
static uint32_t wf_extra_shift_at(const WfExtraHole* holes, uint32_t count, uint32_t off)
{
    uint32_t shift = 0u;
    if (count != 0u && off >= holes[0].end)
    {
        uint32_t lo = 0u;
        uint32_t len = count;
        while (len > 1u)
        {
            const uint32_t half = len >> 1u;
            const uint32_t mid = lo + half;
            lo = holes[mid].end <= off ? mid : lo;
            len -= half;
        }
        shift = holes[lo].cum_shift;
    }
    return shift;
}

// Adjusts section-symbol relocations (0x80000000 | SH_RODATA/SH_DATA/SH_BSS) after standard-section compaction.
BUSTER_WF_COLD
static void wf_extra_shift_sec_relocs_cold(const WfExtraLayout* xl, WfObjReloc* relocs, uint32_t count, bool pc32_bias)
{
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        WfObjReloc* const r = &relocs[i];
        if ((r->sym_idx & UINT32_C(0x80000000)) != 0u)
        {
            const uint32_t sh = r->sym_idx & UINT32_C(0x7fffffff);
            if (sh >= BUSTER_WF_SH_RODATA && sh <= BUSTER_WF_SH_BSS)
            {
                const uint32_t si = sh - BUSTER_WF_SH_RODATA;
                const uint32_t hcnt = xl->hole_cnt[si];
                if (hcnt != 0u)
                {
                    const int64_t bias = (pc32_bias && (r->type & 0xffffu) == R_X86_64_PC32) ? 4 : 0;
                    const int64_t off = (int64_t)r->addend + bias;
                    if (off > 0)
                    {
                        const uint32_t s = wf_extra_shift_at(xl->holes + xl->hole_off[si], hcnt, (uint32_t)off);
                        r->addend -= (int32_t)s;
                    }
                }
            }
        }
    }
}

// Reclaims moved object ranges from .rodata, .data and .bss so named sections do not duplicate payload (#6590).
BUSTER_WF_COLD
static void wf_extra_plan_compact_cold(WfEngine* eng, WfExtraLayout* xl, const uint16_t* sec_order,
                                       const uint32_t sec_off[3], const uint32_t sec_cnt[3])
{
    const uint32_t old_used[3] = { eng->rodata_used, eng->data_used, eng->bss_used };
    const uint32_t sec_align[3] = { wf_sec_align(eng->rodata_align), wf_sec_align(eng->data_align), wf_sec_align(eng->bss_align) };
    uint32_t max_ref[3] = { 0u, 0u, 0u };
    bool any_ref[3] = { false, false, false };
    const bool need_scan = (sec_cnt[0] != 0u && old_used[0] != 0u) || (sec_cnt[1] != 0u && old_used[1] != 0u) ||
                           (sec_cnt[2] != 0u && old_used[2] != 0u);
    if (need_scan)
    {
        for (uint32_t i = 1u; i < eng->sym_count; i += 1u)
        {
            const uint16_t sh = eng->syms[i].shndx;
            if (sh >= BUSTER_WF_SH_RODATA && sh <= BUSTER_WF_SH_BSS)
            {
                const uint32_t si = sh - BUSTER_WF_SH_RODATA;
                any_ref[si] = true;
                const uint32_t end = eng->syms[i].value + eng->syms[i].size;
                max_ref[si] = end > max_ref[si] ? end : max_ref[si];
            }
        }
        const WfObjReloc* const rtabs[3] = { eng->relocs, eng->data_relocs, eng->init_other.relocs };
        const uint32_t rcnts[3] = { eng->reloc_count, eng->data_reloc_count, eng->init_other.reloc_count };
        for (uint32_t ti = 0u; ti < 3u; ti += 1u)
        {
            const WfObjReloc* const rtab = rtabs[ti];
            const uint32_t rcnt = rcnts[ti];
            for (uint32_t i = 0u; i < rcnt; i += 1u)
            {
                const WfObjReloc* const r = &rtab[i];
                if (ti == 1u && (r->type >> 16u) == 0u)
                {
                    any_ref[1] = true;
                    const uint32_t rend = r->offset + 8u;
                    max_ref[1] = rend > max_ref[1] ? rend : max_ref[1];
                }
                if ((r->sym_idx & UINT32_C(0x80000000)) != 0u)
                {
                    const uint32_t sh = r->sym_idx & UINT32_C(0x7fffffff);
                    if (sh >= BUSTER_WF_SH_RODATA && sh <= BUSTER_WF_SH_BSS)
                    {
                        const uint32_t si = sh - BUSTER_WF_SH_RODATA;
                        any_ref[si] = true;
                        const int64_t bias = (ti == 0u && (r->type & 0xffffu) == R_X86_64_PC32) ? 4 : 0;
                        const int64_t off = (int64_t)r->addend + bias;
                        if (off >= 0 && (uint64_t)off + 1u > (uint64_t)max_ref[si])
                        {
                            max_ref[si] = (uint32_t)off + 1u;
                        }
                    }
                }
            }
        }
    }

    uint32_t hwrite = 0u;
    bool any_shifted = false;
    for (uint32_t si = 0u; si < 3u; si += 1u)
    {
        xl->old_used[si] = old_used[si];
        xl->new_used[si] = old_used[si];
        xl->hole_off[si] = hwrite;
        xl->hole_cnt[si] = 0u;
        if (sec_cnt[si] == 0u || old_used[si] == 0u)
        {
            continue;
        }
        if (!any_ref[si])
        {
            xl->new_used[si] = 0u;
            continue;
        }
        const uint32_t align = sec_align[si];
        uint32_t cum = 0u;
        uint32_t prev_end = 0u;
        const uint32_t cnt = sec_cnt[si];
        for (uint32_t j = 0u; j < cnt; j += 1u)
        {
            const WfExtraObj* const o = &xl->objs[sec_order[sec_off[si] + j]];
            const uint32_t start = o->src_off;
            const uint32_t end = start + o->size;
            if (o->size == 0u || start < prev_end || end > old_used[si])
            {
                continue;
            }
            prev_end = end;
            const bool tail = (j + 1u == cnt && end == old_used[si] && max_ref[si] <= start);
            const uint32_t shift = tail ? o->size : (o->size & ~(align - 1u));
            if (shift != 0u)
            {
                cum += shift;
                xl->holes[hwrite++] = (WfExtraHole){
                    .start = start,
                    .end = end,
                    .cut = start + shift,
                    .cum_shift = cum,
                };
            }
        }
        xl->hole_cnt[si] = hwrite - xl->hole_off[si];
        xl->new_used[si] = old_used[si] - cum;
        any_shifted = any_shifted || xl->hole_cnt[si] != 0u;
    }

    eng->rodata_used = xl->new_used[0];
    eng->data_used = xl->new_used[1];
    eng->bss_used = xl->new_used[2];

    if (any_shifted)
    {
        for (uint32_t i = 1u; i < eng->sym_count; i += 1u)
        {
            const uint16_t sh = eng->syms[i].shndx;
            if (sh >= BUSTER_WF_SH_RODATA && sh <= BUSTER_WF_SH_BSS)
            {
                const uint32_t si = sh - BUSTER_WF_SH_RODATA;
                const uint32_t hcnt = xl->hole_cnt[si];
                if (hcnt != 0u)
                {
                    eng->syms[i].value -= wf_extra_shift_at(xl->holes + xl->hole_off[si], hcnt, eng->syms[i].value);
                }
            }
        }
        if (xl->hole_cnt[1] != 0u)
        {
            const WfExtraHole* const dholes = xl->holes + xl->hole_off[1];
            const uint32_t dhcnt = xl->hole_cnt[1];
            for (uint32_t i = 0u; i < eng->data_reloc_count; i += 1u)
            {
                if ((eng->data_relocs[i].type >> 16u) == 0u)
                {
                    eng->data_relocs[i].offset -= wf_extra_shift_at(dholes, dhcnt, eng->data_relocs[i].offset);
                }
            }
        }
        wf_extra_shift_sec_relocs_cold(xl, eng->relocs, eng->reloc_count, true);
        wf_extra_shift_sec_relocs_cold(xl, eng->data_relocs, eng->data_reloc_count, false);
        wf_extra_shift_sec_relocs_cold(xl, eng->init_other.relocs, eng->init_other.reloc_count, false);
    }
}

// Compacts one standard section buffer in place using its planned holes and zeroes the reclaimed tail for batch reuse.
BUSTER_WF_COLD
static void wf_extra_compact_buf_cold(uint8_t* buf, const WfExtraHole* holes, uint32_t hcnt, uint32_t old_used, uint32_t new_used)
{
    if (new_used < old_used)
    {
        if (new_used != 0u && hcnt != 0u)
        {
            uint32_t src = holes[0].cut;
            uint32_t dst = holes[0].start;
            for (uint32_t i = 1u; i < hcnt; i += 1u)
            {
                const uint32_t span = holes[i].start - src;
                if (span != 0u)
                {
                    memmove(buf + dst, buf + src, span);
                    dst += span;
                }
                src = holes[i].cut;
            }
            if (old_used > src)
            {
                memmove(buf + dst, buf + src, old_used - src);
            }
        }
        memset(buf + new_used, 0, old_used - new_used);
    }
}

// Copies moved objects and functions into `out + region_off` BEFORE compacting eng->rodata and eng->data_sec in place (#6590, #5792).
BUSTER_WF_COLD
static void wf_extra_stage_and_compact_cold(WfEngine* eng, const WfExtraLayout* xl, uint8_t* out, uint32_t region_off)
{
    uint8_t* const region = out + region_off;
    memset(region, 0, xl->region_size);
    for (uint32_t i = 0u; i < xl->sec_count; i += 1u)
    {
        const WfExtraSec* const s = &xl->secs[i];
        if (s->kind == BUSTER_WF_EXTRA_TEXT && s->size != 0u)
        {
            memset(region + s->off, 0xCC, s->size);
        }
    }
    for (uint32_t i = 0u; i < xl->fn_count; i += 1u)
    {
        const WfExtraFn* const f = &xl->fns[i];
        const WfExtraSec* const s = &xl->secs[f->sec];
        memcpy(region + s->off + f->dst_off, xl->fn_bytes + f->buf_off, f->size);
    }
    for (uint32_t i = 0u; i < xl->obj_count; i += 1u)
    {
        const WfExtraObj* const o = &xl->objs[i];
        const WfExtraSec* const s = &xl->secs[o->sec];
        if (s->kind == BUSTER_WF_EXTRA_NAMED && o->src_sh != BUSTER_WF_SH_BSS)
        {
            uint8_t* const src = o->src_sh == BUSTER_WF_SH_DATA ? eng->data_sec : eng->rodata;
            memcpy(region + s->off + o->dst_off, src + o->src_off, o->size);
            memset(src + o->src_off, 0, o->size);
        }
    }
    wf_extra_compact_buf_cold(eng->rodata, xl->holes + xl->hole_off[0], xl->hole_cnt[0], xl->old_used[0], xl->new_used[0]);
    wf_extra_compact_buf_cold(eng->data_sec, xl->holes + xl->hole_off[1], xl->hole_cnt[1], xl->old_used[1], xl->new_used[1]);
}

BUSTER_WF_COLD
static void wf_extra_free_cold(WfExtraLayout* xl)
{
    free(xl->text_relocs);
    free(xl->text_reloc_sec);
    free(xl->fn_bytes);
    xl->text_relocs = NULL;
    xl->text_reloc_sec = NULL;
    xl->fn_bytes = NULL;
}

BUSTER_WF_COLD
static uint32_t wf_fn_section_kind_cold(const uint8_t* name, uint32_t len)
{
    uint32_t kind = 1u;
    if (len == 5u && memcmp(name, ".text", 5u) == 0)
    {
        kind = 0u;
    }
    else if ((len == 7u && memcmp(name, ".rodata", 7u) == 0) || (len == 5u && memcmp(name, ".data", 5u) == 0) ||
             (len == 4u && memcmp(name, ".bss", 4u) == 0) || (len == 6u && memcmp(name, ".tdata", 6u) == 0) ||
             (len == 5u && memcmp(name, ".tbss", 5u) == 0) || (len == 9u && memcmp(name, ".eh_frame", 9u) == 0) ||
             (len == 7u && memcmp(name, ".symtab", 7u) == 0) || (len == 7u && memcmp(name, ".strtab", 7u) == 0) ||
             (len == 9u && memcmp(name, ".shstrtab", 9u) == 0) || (len == 8u && memcmp(name, ".comment", 8u) == 0) ||
             (len == 15u && memcmp(name, ".note.GNU-stack", 15u) == 0) ||
             (len >= 5u && memcmp(name, ".rela", 5u) == 0) ||
             wf_name_has_prefix(name, len, ".init_array") || wf_name_has_prefix(name, len, ".fini_array"))
    {
        kind = 2u;
    }
    return kind;
}

BUSTER_WF_COLD
static uint32_t wf_extra_sec_get(WfEngine* eng, WfExtraLayout* xl, uint32_t name_id, uint32_t prio, uint32_t kind)
{
    uint32_t at = xl->sec_count;
    for (uint32_t i = 0u; i < xl->sec_count; i += 1u)
    {
        const WfExtraSec* const s = &xl->secs[i];
        const bool same = (kind >= BUSTER_WF_EXTRA_INIT) ? (s->kind == kind && s->prio == prio)
                                                         : (s->kind < BUSTER_WF_EXTRA_INIT && s->name_id == name_id);
        at = same ? i : at;
    }
    if (at == xl->sec_count)
    {
        if (at < BUSTER_WF_MAX_EXTRA_SECS)
        {
            xl->secs[at] = (WfExtraSec){ .name_id = name_id, .prio = prio, .kind = kind, .align = 1u };
            xl->sec_count = at + 1u;
        }
        else
        {
            wf_fail_cold(eng, "more than 32 sections added by attributes in one unit");
            at = 0u;
        }
    }
    else if (kind < BUSTER_WF_EXTRA_INIT && (xl->secs[at].kind == BUSTER_WF_EXTRA_TEXT) != (kind == BUSTER_WF_EXTRA_TEXT))
    {
        wf_fail_cold(eng, "section attribute conflicts with an earlier declaration in the same section");
    }
    return at;
}

// The bytes of `.PRIO` in the name wf_extra_name_cold writes: a dot and the digits of prio - 1, which is at most 65534.
static inline uint32_t wf_extra_prio_len(uint32_t prio)
{
    const uint32_t v = prio - 1u;
    const uint32_t digits = 1u + (v >= 10u) + (v >= 100u) + (v >= 1000u) + (v >= 10000u);
    return prio != BUSTER_WF_INIT_PRIO_NONE ? digits + 1u : 0u;
}

BUSTER_WF_COLD
static void wf_extra_finalize_layout_cold(const WfEngine* eng, WfExtraLayout* xl)
{
    uint32_t region = 0u;
    uint32_t names = 0u;
    uint32_t shn = 0u;
    uint32_t max_align = 8u;
    for (uint32_t i = 0u; i < xl->sec_count; i += 1u)
    {
        WfExtraSec* const s = &xl->secs[i];
        s->sh = shn++;
        s->sh_rel = s->nrel != 0u ? shn++ : 0u;
        max_align = s->align > max_align ? s->align : max_align;
        const uint32_t base_len = s->kind >= BUSTER_WF_EXTRA_INIT ? 11u + wf_extra_prio_len(s->prio) : eng->ident_str_len[s->name_id];
        region = (region + s->align - 1u) & ~(s->align - 1u);
        s->off = region;
        region += s->kind == BUSTER_WF_EXTRA_NOBITS ? 0u : s->size;
        region = (region + 7u) & ~7u;
        s->rel_off = region;
        region += s->nrel * (uint32_t)sizeof(Elf64_Rela);
        names += (base_len + 1u) + (s->nrel != 0u ? base_len + 6u : 0u);
    }
    xl->region_size = region;
    xl->names_size = names;
    xl->sh_count = shn;
    xl->max_align = max_align;
}

// The moved function holding .text offset `off` via binary search over sorted moved functions, or fn_count.
BUSTER_WF_COLD
static uint32_t wf_extra_fn_at(const WfExtraLayout* xl, uint32_t off)
{
    uint32_t result = xl->fn_count;
    if (xl->fn_count != 0u)
    {
        uint32_t lo = 0u;
        uint32_t len = xl->fn_count;
        while (len > 1u)
        {
            const uint32_t half = len >> 1u;
            const uint32_t mid = lo + half;
            lo = xl->fns[xl->fn_order[mid]].src_off <= off ? mid : lo;
            len -= half;
        }
        const uint32_t cand = xl->fn_order[lo];
        const WfExtraFn* const f = &xl->fns[cand];
        if (off >= f->src_off && off - f->src_off < f->size)
        {
            result = cand;
        }
    }
    return result;
}

// Remaps .text section-symbol relocations targeting an address inside a moved function (e.g. &&lbl tables) to the
// function's extra section pseudo-index (#5792).
BUSTER_WF_COLD
static void wf_extra_remap_text_sym_relocs_cold(const WfExtraLayout* xl, WfObjReloc* relocs, uint32_t count, bool code_relocs)
{
    const uint32_t text_sec_sym = UINT32_C(0x80000000) | BUSTER_WF_SH_TEXT;
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        WfObjReloc* const r = &relocs[i];
        if (r->sym_idx == text_sec_sym)
        {
            const int64_t bias = (code_relocs && (r->type & 0xffffu) == R_X86_64_PC32) ? 4 : 0;
            const int64_t off = (int64_t)r->addend + bias;
            if (off >= 0 && (uint64_t)off < UINT32_MAX)
            {
                const uint32_t fi = wf_extra_fn_at(xl, (uint32_t)off);
                if (fi < xl->fn_count)
                {
                    const WfExtraFn* const f = &xl->fns[fi];
                    r->sym_idx = UINT32_C(0x80000000) | BUSTER_WF_SH_EXTRA | f->sec;
                    r->addend = (int32_t)((int64_t)f->dst_off + (off - (int64_t)f->src_off) - bias);
                }
            }
        }
    }
}

// Replaces extra section pseudo-symbols (0x80000000 | BUSTER_WF_SH_EXTRA | sec) with their assigned ELF STT_SECTION
// symbol index so hot wf_write_relas and wf_extra_rela need no extra branches (#5792).
BUSTER_WF_COLD
static void wf_extra_resolve_sec_syms_in_cold(const WfExtraLayout* xl, WfObjReloc* relocs, uint32_t count)
{
    const uint32_t mask = UINT32_C(0x80000000) | BUSTER_WF_SH_EXTRA;
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        const uint32_t sym = relocs[i].sym_idx;
        if ((sym & mask) == mask)
        {
            const uint32_t sec = sym & ~mask;
            relocs[i].sym_idx = UINT32_C(0x80000000) | xl->secs[sec].sec_sym;
        }
    }
}

BUSTER_WF_COLD
static void wf_extra_assign_sec_syms_cold(WfEngine* eng, WfExtraLayout* xl, uint32_t base_sym)
{
    uint32_t next_sym = base_sym;
    for (uint32_t i = 0u; i < xl->sec_count; i += 1u)
    {
        if (xl->secs[i].kind == BUSTER_WF_EXTRA_TEXT)
        {
            xl->secs[i].sec_sym = next_sym++;
        }
    }
    wf_extra_resolve_sec_syms_in_cold(xl, eng->relocs, eng->reloc_count);
    wf_extra_resolve_sec_syms_in_cold(xl, xl->text_relocs, xl->text_reloc_count);
    wf_extra_resolve_sec_syms_in_cold(xl, eng->data_relocs, eng->data_reloc_count);
    wf_extra_resolve_sec_syms_in_cold(xl, eng->init_other.relocs, eng->init_other.reloc_count);
}

// Stages moved functions' bytes, partitions their relocations out of eng->relocs before wf_fold_local_text_relocs,
// remaps label-address relocations, trims trailing moved bytes from .text, and finalizes extra section offsets (#5792).
BUSTER_WF_COLD
static void wf_extra_finish_text_cold(WfEngine* eng, WfExtraLayout* xl)
{
    xl->fn_bytes = (uint8_t*)malloc((size_t)xl->fn_bytes_size + 64u);
    if (xl->fn_bytes == NULL)
    {
        wf_fail_cold(eng, "out of memory staging functions for section attribute");
    }
    else
    {
        for (uint32_t i = 0u; i < xl->fn_count; i += 1u)
        {
            const WfExtraFn* const f = &xl->fns[i];
            memcpy(xl->fn_bytes + f->buf_off, eng->text + f->src_off, f->size);
            xl->fn_order[i] = (uint16_t)i;
        }
        memset(xl->fn_bytes + xl->fn_bytes_size, 0, 64u);
        for (uint32_t i = 1u; i < xl->fn_count; i += 1u)
        {
            const uint16_t key = xl->fn_order[i];
            const uint32_t key_off = xl->fns[key].src_off;
            uint32_t j = i;
            while (j > 0u && xl->fns[xl->fn_order[j - 1u]].src_off > key_off)
            {
                xl->fn_order[j] = xl->fn_order[j - 1u];
                j -= 1u;
            }
            xl->fn_order[j] = key;
        }
        uint32_t moved = 0u;
        for (uint32_t i = 0u; i < eng->reloc_count; i += 1u)
        {
            moved += wf_extra_fn_at(xl, eng->relocs[i].offset) < xl->fn_count ? 1u : 0u;
        }
        if (moved != 0u)
        {
            xl->text_relocs = (WfObjReloc*)malloc((size_t)moved * sizeof(WfObjReloc));
            xl->text_reloc_sec = (uint8_t*)malloc((size_t)moved);
            if (xl->text_relocs == NULL || xl->text_reloc_sec == NULL)
            {
                wf_fail_cold(eng, "out of memory staging relocations for section attribute");
            }
            else
            {
                uint32_t kept = 0u;
                uint32_t w = 0u;
                for (uint32_t i = 0u; i < eng->reloc_count; i += 1u)
                {
                    WfObjReloc r = eng->relocs[i];
                    const uint32_t fi = wf_extra_fn_at(xl, r.offset);
                    if (fi < xl->fn_count)
                    {
                        const WfExtraFn* const f = &xl->fns[fi];
                        r.offset = f->dst_off + (r.offset - f->src_off);
                        xl->text_relocs[w] = r;
                        xl->text_reloc_sec[w] = (uint8_t)f->sec;
                        xl->secs[f->sec].nrel += 1u;
                        w += 1u;
                    }
                    else
                    {
                        eng->relocs[kept++] = r;
                    }
                }
                eng->reloc_count = kept;
                xl->text_reloc_count = w;
            }
        }
        if (!eng->failed)
        {
            wf_extra_remap_text_sym_relocs_cold(xl, eng->relocs, eng->reloc_count, true);
            wf_extra_remap_text_sym_relocs_cold(xl, xl->text_relocs, xl->text_reloc_count, true);
            wf_extra_remap_text_sym_relocs_cold(xl, eng->data_relocs, eng->data_reloc_count, false);
            wf_extra_remap_text_sym_relocs_cold(xl, eng->init_other.relocs, eng->init_other.reloc_count, false);

            bool any_text = false;
            uint32_t max_end = 0u;
            for (uint32_t si = 1u; si < eng->sym_count; si += 1u)
            {
                if (eng->syms[si].shndx == BUSTER_WF_SH_TEXT)
                {
                    any_text = true;
                    const uint32_t end = eng->syms[si].value + eng->syms[si].size;
                    max_end = end > max_end ? end : max_end;
                }
            }
            eng->text_used = any_text ? (max_end < eng->text_used ? max_end : eng->text_used) : 0u;
            wf_extra_finalize_layout_cold(eng, xl);
        }
    }
}

__attribute__((noinline, cold, section(".text.wf_eh")))
static uint32_t wf_eh_measure_extra_cold(WfEngine* eng, WfExtraLayout* xl, uint32_t* total_io, uint32_t* valid_io, __m128i pattern)
{
    uint32_t added = 0u;
    if (xl->fn_count != 0u)
    {
        const uint32_t ev_count = eng->eh_event_count;
        const bool has_realign = eng->realign_fn_count != 0u;
        uint32_t total = *total_io;
        for (uint32_t fi = 0u; fi < xl->fn_count; fi += 1u)
        {
            WfExtraFn* const f = &xl->fns[fi];
            const uint8_t* const fn_code = xl->fn_bytes + f->buf_off;
            const uint32_t assigned = wf_eh_prologue_assigned(fn_code, f->size, valid_io, pattern, wf_eh_is_optimized(f->src_off));
            const bool is_realign = has_realign && wf_eh_realigned(fn_code, f->size, assigned) != 0u;
            uint32_t ev_lo = 0u;
            uint32_t ev_hi = 0u;
            if (ev_count != 0u)
            {
                wf_eh_ev_range(eng->eh_events, ev_count, f->src_off, f->src_off + f->size, &ev_lo, &ev_hi);
            }
            f->eh_assigned = (uint8_t)assigned;
            if (is_realign || ev_lo < ev_hi)
            {
                f->eh_special = 1u;
                total += wf_eh_measure_special(eng, fn_code, f->src_off, f->size, assigned, is_realign, ev_lo, ev_hi);
            }
            else
            {
                f->eh_special = 0u;
                total += wf_eh_ord_rec(assigned, f->size);
            }
        }
        *total_io = total;
        added = xl->fn_count;
    }
    return added;
}

__attribute__((noinline, cold, section(".text.wf_eh")))
static void wf_eh_write_extra_cold(const WfEngine* eng, const WfExtraLayout* xl, uint8_t* dst, Elf64_Rela* relas, uint32_t* off_io)
{
    uint32_t off = *off_io;
    uint8_t* p = dst + off;
    Elf64_Rela* rela = relas;
    const bool has_realign = eng->realign_fn_count != 0u;
    const uint32_t ev_count = eng->eh_event_count;
    for (uint32_t fi = 0u; fi < xl->fn_count; fi += 1u)
    {
        const WfExtraFn* const f = &xl->fns[fi];
        const uint32_t assigned = f->eh_assigned;
        const uint32_t size = f->size;
        *rela = (Elf64_Rela){
            .r_offset = off + 8u,
            .r_info = ELF64_R_INFO(xl->secs[f->sec].sec_sym, R_X86_64_PC32),
            .r_addend = (int64_t)f->dst_off,
        };
        rela += 1;
        uint32_t rec = 0u;
        if (f->eh_special == 0u)
        {
            _mm512_storeu_si512((void*)p, _mm512_load_si512((const void*)wf_eh_fde_template[assigned]));
            const uint32_t cie = off + 4u;
            const uint32_t prol = 5u + 2u * assigned;
            uint32_t n = 17u + (uint32_t)wf_eh_fde_cfi_len[assigned];
            if (size > prol + 1u)
            {
                n = wf_eh_emit_adv(p, n, (size - 1u) - prol);
                n = wf_eh_emit_vec16(p, n, wf_eh_ret_cfi[assigned], 4u + assigned);
            }
            rec = (n + 3u) & ~3u;
            const uint32_t len = rec - 4u;
            memcpy(p, &len, sizeof(len));
            memcpy(p + 4u, &cie, sizeof(cie));
            memcpy(p + 12u, &size, sizeof(size));
        }
        else
        {
            const uint8_t* const fn_code = xl->fn_bytes + f->buf_off;
            const bool is_realign = has_realign && wf_eh_realigned(fn_code, size, assigned) != 0u;
            uint32_t ev_lo = 0u;
            uint32_t ev_hi = 0u;
            if (ev_count != 0u)
            {
                wf_eh_ev_range(eng->eh_events, ev_count, f->src_off, f->src_off + size, &ev_lo, &ev_hi);
            }
            rec = wf_eh_write_special(eng, fn_code, f->src_off, size, assigned, is_realign, ev_lo, ev_hi, off, p);
        }
        off += rec;
        p += rec;
    }
    *off_io = off;
}

// Lays out the sections and moves the placed objects' and functions' symbols; returns false when there are none.
BUSTER_WF_COLD
static bool wf_extra_layout_cold(WfEngine* eng, WfExtraLayout* xl)
{
    memset(xl, 0, sizeof(*xl));
    xl->data_min_off = UINT32_MAX;
    for (uint32_t i = 0u; i < eng->sec_obj_count && !eng->failed; i += 1u)
    {
        const WfSecObj so = eng->sec_objs[i];
        const uint32_t si = so.by_sym != 0u ? so.id : eng->ident_sym_idx[so.id];
        const uint8_t* const sname = wf_ident_ptr(eng, so.sec_id);
        const uint32_t slen = eng->ident_str_len[so.sec_id];
        if (si != 0u && si < eng->sym_count && eng->syms[si].shndx != SHN_UNDEF)
        {
            WfObjSym* const sym = &eng->syms[si];
            const uint16_t sh = sym->shndx;
            if (sh == BUSTER_WF_SH_TEXT)
            {
                const uint32_t fk = wf_fn_section_kind_cold(sname, slen);
                if (fk == 2u)
                {
                    wf_fail_cold(eng, "section attribute on a function names a reserved non-executable section");
                }
                else if (fk == 1u && sym->size != 0u)
                {
                    const uint32_t prev_secs = xl->sec_count;
                    const uint32_t sec = wf_extra_sec_get(eng, xl, so.sec_id, 0u, BUSTER_WF_EXTRA_TEXT);
                    if (!eng->failed)
                    {
                        WfExtraSec* const s = &xl->secs[sec];
                        if (xl->sec_count != prev_secs)
                        {
                            xl->text_sec_count += 1u;
                            s->align = 16u;
                        }
                        uint32_t align = so.align > 16u ? so.align : 16u;
                        if (so.by_sym == 0u)
                        {
                            for (uint32_t ai = 0u; ai < eng->fn_align_count; ai += 1u)
                            {
                                if (eng->fn_align_ids[ai] == so.id && eng->fn_align_vals[ai] > align)
                                {
                                    align = eng->fn_align_vals[ai];
                                }
                            }
                        }
                        const uint32_t dst = (s->size + align - 1u) & ~(align - 1u);
                        s->align = align > s->align ? align : s->align;
                        s->size = dst + sym->size;
                        xl->fns[xl->fn_count++] = (WfExtraFn){
                            .src_off = sym->value,
                            .size = sym->size,
                            .dst_off = dst,
                            .buf_off = xl->fn_bytes_size,
                            .sec = (uint16_t)sec,
                            .eh_assigned = 0u,
                            .eh_special = 0u,
                        };
                        xl->fn_bytes_size += sym->size;
                        sym->shndx = (uint16_t)(BUSTER_WF_SH_EXTRA | sec);
                        sym->value = dst;
                    }
                }
            }
            else if (sh == BUSTER_WF_SH_DATA || sh == BUSTER_WF_SH_RODATA || sh == BUSTER_WF_SH_BSS)
            {
                const bool nobits = sh == BUSTER_WF_SH_BSS && wf_name_has_prefix(sname, slen, ".bss");
                const uint32_t sec = wf_extra_sec_get(eng, xl, so.sec_id, 0u, nobits ? BUSTER_WF_EXTRA_NOBITS : BUSTER_WF_EXTRA_NAMED);
                if (!eng->failed)
                {
                    WfExtraSec* const s = &xl->secs[sec];
                    if (s->kind == BUSTER_WF_EXTRA_NOBITS && !nobits)
                    {
                        s->kind = BUSTER_WF_EXTRA_NAMED;
                    }
                    const uint32_t size = sym->size;
                    const uint32_t natural = (size | 16u) & (0u - (size | 16u));
                    const uint32_t align = so.align > natural ? so.align : natural;
                    const uint32_t dst = (s->size + align - 1u) & ~(align - 1u);
                    const bool is_const = so.by_sym == 0u && (wf_type_own_quals(eng, wf_ident_code(eng, so.id)) & BUSTER_WF_TYPE_CONST) != 0u;
                    s->write |= (is_const && !wf_name_has_prefix(sname, slen, ".bss") && !wf_name_has_prefix(sname, slen, ".data")) ? 0u : 1u;
                    s->align = align > s->align ? align : s->align;
                    s->size = dst + size;
                    xl->objs[xl->obj_count++] = (WfExtraObj){ .src_off = sym->value, .size = size, .dst_off = dst, .src_sh = sh, .sec = (uint16_t)sec };
                    sym->shndx = (uint16_t)(BUSTER_WF_SH_EXTRA | sec);
                    sym->value = dst;
                }
            }
            else if ((sh & BUSTER_WF_SH_EXTRA) == 0u)
            {
                wf_fail_cold(eng, "the section attribute on a thread-local object is not supported");
            }
        }
    }
    // Constructors and destructors: an 8-byte pointer each, in declaration order, with an R_X86_64_64 to the function.
    for (uint32_t i = 0u; i < eng->init_fn_count && !eng->failed; i += 1u)
    {
        const WfInitFn f = eng->init_fns[i];
        uint32_t si = eng->ident_sym_idx[f.name_id];
        if (si == 0u)
        {
            si = wf_add_sym_id(eng, f.name_id, SHN_UNDEF, 0u, 0u, STB_GLOBAL, STT_NOTYPE);
            wf_set_ident_sym_idx(eng, f.name_id, si);
        }
        const uint32_t sec = wf_extra_sec_get(eng, xl, 0u, f.prio, f.is_fini != 0u ? BUSTER_WF_EXTRA_FINI : BUSTER_WF_EXTRA_INIT);
        WfExtraSec* const s = &xl->secs[sec];
        s->align = 8u;
        s->write = 1u;
        s->size += 8u;
        s->nrel += 1u;
    }
    // Sort moved objects by source section and source offset, then assign .data relocations in a single O(log M) pass
    // (skipping the scan completely when no .data object moved) and compact reclaimed ranges (#6590).
    if (xl->obj_count != 0u && !eng->failed)
    {
        uint32_t sec_cnt[3] = { 0u, 0u, 0u };
        for (uint32_t i = 0u; i < xl->obj_count; i += 1u)
        {
            const uint16_t sh = xl->objs[i].src_sh;
            sec_cnt[sh - BUSTER_WF_SH_RODATA] += 1u;
        }
        const uint32_t sec_off[3] = { 0u, sec_cnt[0], sec_cnt[0] + sec_cnt[1] };
        uint32_t sec_w[3] = { sec_off[0], sec_off[1], sec_off[2] };
        uint16_t sec_order[BUSTER_WF_MAX_SEC_OBJS];
        for (uint32_t i = 0u; i < xl->obj_count; i += 1u)
        {
            const uint32_t si = xl->objs[i].src_sh - BUSTER_WF_SH_RODATA;
            sec_order[sec_w[si]++] = (uint16_t)i;
        }
        for (uint32_t si = 0u; si < 3u; si += 1u)
        {
            if (sec_cnt[si] > 1u)
            {
                wf_extra_sort_objs(xl->objs, sec_order + sec_off[si], sec_cnt[si]);
            }
        }
        xl->data_obj_count = sec_cnt[1];
        if (sec_cnt[1] != 0u)
        {
            memcpy(xl->data_order, sec_order + sec_off[1], (size_t)sec_cnt[1] * sizeof(uint16_t));
            xl->data_min_off = xl->objs[xl->data_order[0]].src_off;
            uint32_t max_end = 0u;
            for (uint32_t i = 0u; i < sec_cnt[1]; i += 1u)
            {
                const WfExtraObj* const o = &xl->objs[xl->data_order[i]];
                const uint32_t end = o->src_off + o->size;
                max_end = end > max_end ? end : max_end;
            }
            xl->data_max_end = max_end;
            for (uint32_t i = 0u; i < eng->data_reloc_count; i += 1u)
            {
                const uint32_t oi = wf_extra_obj_at(xl, eng->data_relocs[i].offset);
                if (oi < xl->obj_count)
                {
                    const WfExtraObj* const o = &xl->objs[oi];
                    WfExtraSec* const s = &xl->secs[o->sec];
                    s->nrel += 1u;
                    s->write = 1u;
                    xl->moved_drel += 1u;
                    eng->data_relocs[i].offset = o->dst_off + (eng->data_relocs[i].offset - o->src_off);
                    eng->data_relocs[i].type |= (uint32_t)(o->sec + 1u) << 16u;
                }
            }
        }
        wf_extra_plan_compact_cold(eng, xl, sec_order, sec_off, sec_cnt);
    }
    if (xl->fn_count == 0u && !eng->failed)
    {
        wf_extra_finalize_layout_cold(eng, xl);
    }
    return xl->sec_count != 0u;
}

// Writes a section's name: NAME, or .init_array/.fini_array with `.PRIO` for a priority, as clang names them.
BUSTER_WF_COLD
static uint32_t wf_extra_name_cold(const WfEngine* eng, const WfExtraSec* s, char* dst)
{
    uint32_t n = 0u;
    if (s->kind >= BUSTER_WF_EXTRA_INIT)
    {
        memcpy(dst, s->kind == BUSTER_WF_EXTRA_INIT ? ".init_array" : ".fini_array", 11u);
        n = 11u;
        if (s->prio != BUSTER_WF_INIT_PRIO_NONE)
        {
            char digits[8];
            uint32_t nd = 0u;
            uint32_t v = s->prio - 1u;
            do
            {
                digits[nd++] = (char)('0' + v % 10u);
                v /= 10u;
            } while (v != 0u);
            dst[n++] = '.';
            while (nd != 0u)
            {
                dst[n++] = digits[--nd];
            }
        }
    }
    else
    {
        n = eng->ident_str_len[s->name_id];
        memcpy(dst, wf_ident_ptr(eng, s->name_id), n);
    }
    return n;
}

static inline Elf64_Rela wf_extra_rela(const WfEngine* eng, const WfObjReloc* r, uint32_t offset)
{
    const uint32_t esym = (r->sym_idx & UINT32_C(0x80000000)) != 0u ? (r->sym_idx & UINT32_C(0x7fffffff))
                                                                     : (r->sym_idx < eng->sym_count ? eng->sym_remap[r->sym_idx] : 0u);
    return (Elf64_Rela){ .r_offset = offset, .r_info = ELF64_R_INFO(esym, r->type), .r_addend = r->addend };
}

// Writes the sections' contents and relocations at `region` (file offset region_off), their names at shstr (offset
// shstr_base in .shstrtab), their headers from sh_first and the section index of the symbols in them; the symbol
// table and its remap must be complete.
BUSTER_WF_COLD
static void wf_extra_write_cold(WfEngine* eng, WfExtraLayout* xl, uint8_t* out, uint32_t region_off, uint8_t* shstr,
                                uint32_t shstr_base, Elf64_Shdr* sh, uint32_t sh_first, Elf64_Sym* esyms)
{
    // The symbol table writer left the moved objects' symbols (and their aliases') pseudo index; give them theirs.
    for (uint32_t si = 1u; si < eng->sym_count; si += 1u)
    {
        const uint16_t shndx = eng->syms[si].shndx;
        if ((shndx & BUSTER_WF_SH_EXTRA) != 0u && shndx != SHN_UNDEF && shndx < SHN_LORESERVE)
        {
            esyms[eng->sym_remap[si]].st_shndx = (uint16_t)(sh_first + xl->secs[shndx & ~BUSTER_WF_SH_EXTRA].sh);
        }
    }
    uint8_t* const region = out + region_off;
    // Init and fini sections hold no moved objects, so their entries and wf_extra_write_drel_cold's never share a
    // section; size counts the entries written again here.
    for (uint32_t i = 0u; i < xl->sec_count; i += 1u)
    {
        xl->secs[i].size = xl->secs[i].kind >= BUSTER_WF_EXTRA_INIT ? 0u : xl->secs[i].size;
    }
    for (uint32_t i = 0u; i < eng->init_fn_count; i += 1u)
    {
        const WfInitFn f = eng->init_fns[i];
        const uint32_t sec = wf_extra_sec_get(eng, xl, 0u, f.prio, f.is_fini != 0u ? BUSTER_WF_EXTRA_FINI : BUSTER_WF_EXTRA_INIT);
        WfExtraSec* const s = &xl->secs[sec];
        const uint32_t si = eng->ident_sym_idx[f.name_id];
        Elf64_Rela* const rel = (Elf64_Rela*)(region + s->rel_off) + s->rel_w;
        *rel = (Elf64_Rela){ .r_offset = s->size, .r_info = ELF64_R_INFO(eng->sym_remap[si], R_X86_64_64), .r_addend = 0 };
        s->rel_w += 1u;
        s->size += 8u;
    }
    for (uint32_t i = 0u; i < xl->text_reloc_count; i += 1u)
    {
        WfExtraSec* const s = &xl->secs[xl->text_reloc_sec[i]];
        Elf64_Rela* const rel = (Elf64_Rela*)(region + s->rel_off) + s->rel_w;
        *rel = wf_extra_rela(eng, &xl->text_relocs[i], xl->text_relocs[i].offset);
        s->rel_w += 1u;
    }
    uint32_t nw = 0u;
    for (uint32_t i = 0u; i < xl->sec_count; i += 1u)
    {
        WfExtraSec* const s = &xl->secs[i];
        // The name goes straight into .shstrtab, whose room wf_extra_layout counted from the name's own length: a
        // `section("...")` name has no fixed bound, and an 80-byte buffer here overflowed on a long one.
        uint8_t* const name = shstr + nw;
        const uint32_t n = wf_extra_name_cold(eng, s, (char*)name);
        s->name_off = shstr_base + nw;
        shstr[nw + n] = 0u;
        nw += n + 1u;
        const uint32_t shi = sh_first + s->sh;
        if (s->kind == BUSTER_WF_EXTRA_TEXT)
        {
            esyms[s->sec_sym] = (Elf64_Sym){
                .st_info = ELF64_ST_INFO(STB_LOCAL, STT_SECTION),
                .st_shndx = (uint16_t)shi,
            };
        }
        const uint32_t type = s->kind == BUSTER_WF_EXTRA_INIT ? SHT_INIT_ARRAY
                              : s->kind == BUSTER_WF_EXTRA_FINI ? SHT_FINI_ARRAY
                              : s->kind == BUSTER_WF_EXTRA_NOBITS ? SHT_NOBITS
                                                                  : SHT_PROGBITS;
        const uint64_t flags = SHF_ALLOC | (s->kind == BUSTER_WF_EXTRA_TEXT ? SHF_EXECINSTR : (s->write != 0u ? SHF_WRITE : 0u));
        sh[shi] = (Elf64_Shdr){
            .sh_name = s->name_off,
            .sh_type = type,
            .sh_flags = flags,
            .sh_offset = region_off + s->off,
            .sh_size = s->size,
            .sh_addralign = s->align,
        };
        if (s->nrel != 0u)
        {
            s->rel_name_off = shstr_base + nw;
            memcpy(shstr + nw, ".rela", 5u);
            memcpy(shstr + nw + 5u, name, n);
            shstr[nw + 5u + n] = 0u;
            nw += n + 6u;
            sh[sh_first + s->sh_rel] = (Elf64_Shdr){
                .sh_name = s->rel_name_off,
                .sh_type = SHT_RELA,
                .sh_flags = SHF_INFO_LINK,
                .sh_offset = region_off + s->rel_off,
                .sh_size = s->nrel * (uint64_t)sizeof(Elf64_Rela),
                .sh_link = BUSTER_WF_SH_SYMTAB,
                .sh_info = shi,
                .sh_addralign = 8u,
                .sh_entsize = sizeof(Elf64_Rela),
            };
        }
    }
}

// .rela.data when objects moved: reuses the section tag stored in r->type >> 16 by wf_extra_layout_cold (#6590).
BUSTER_WF_COLD
static void wf_extra_write_drel_cold(WfEngine* eng, WfExtraLayout* xl, uint8_t* out, uint32_t region_off, Elf64_Rela* drelas)
{
    uint32_t w = 0u;
    for (uint32_t i = 0u; i < eng->data_reloc_count; i += 1u)
    {
        WfObjReloc* const r = &eng->data_relocs[i];
        const uint32_t tag = r->type >> 16u;
        r->type &= 0xffffu;
        if (tag != 0u)
        {
            WfExtraSec* const s = &xl->secs[tag - 1u];
            Elf64_Rela* const rel = (Elf64_Rela*)(out + region_off + s->rel_off) + s->rel_w;
            *rel = wf_extra_rela(eng, r, r->offset);
            s->rel_w += 1u;
        }
        else
        {
            drelas[w++] = wf_extra_rela(eng, r, r->offset);
        }
    }
}

// Eight Rela records occupy three vectors. In 32-bit words each record is
// [offset, 0, type, ELF symbol, addend, sign]. Each permute gets four input records
// (0..3, 2..5 or 4..7) and the same [8 ELF symbols, 8 addend signs] in lanes 16..31.
// The masks zero the upper words of the offsets at positions 1, 7, 13, ... in the stream.
static inline void wf_store_relas_8(uint8_t* dst, __m512i a, __m512i b, __m512i sym_sign, uint32_t left)
{
    const __m512i mid = _mm512_shuffle_i32x4(a, b, 0x4e);
    const __m512i x = _mm512_setr_epi32(0, 0, 3, 16, 2, 24, 4, 0, 7, 17, 6, 25, 8, 0, 11, 18);
    const __m512i y = _mm512_setr_epi32(2, 26, 4, 0, 7, 19, 6, 27, 8, 0, 11, 20, 10, 28, 12, 0);
    const __m512i z = _mm512_setr_epi32(7, 21, 6, 29, 8, 0, 11, 22, 10, 30, 12, 0, 15, 23, 14, 31);
    const __m512i p = _mm512_maskz_mov_epi32(0xdf7du, _mm512_permutex2var_epi32(a, x, sym_sign));
    const __m512i q = _mm512_maskz_mov_epi32(0x7df7u, _mm512_permutex2var_epi32(mid, y, sym_sign));
    const __m512i r = _mm512_maskz_mov_epi32(0xf7dfu, _mm512_permutex2var_epi32(b, z, sym_sign));
    if (BUSTER_LIKELY(left >= 8u))
    {
        _mm512_storeu_si512(dst, p);
        _mm512_storeu_si512(dst + 64u, q);
        _mm512_storeu_si512(dst + 128u, r);
    }
    else
    {
        // The tail has three 64-bit lanes per record. Form pointers only into live output.
        const uint32_t words = (1u << (left * 3u)) - 1u;
        _mm512_mask_storeu_epi64(dst, (__mmask8)words, p);
        if (left >= 3u)
        {
            _mm512_mask_storeu_epi64(dst + 64u, (__mmask8)(words >> 8), q);
        }
        if (left >= 6u)
        {
            _mm512_mask_storeu_epi64(dst + 128u, (__mmask8)(words >> 16), r);
        }
    }
}

// The text, data and TLS relocation tables share the same 16-byte input and 24-byte output formats.
// Remap 16 symbols at once. A tagged index already names a section symbol. Other out-of-range
// indices resolve to zero. The unsigned bound excludes both from the gather.
__attribute__((noinline))
static void wf_write_relas(const WfEngine* eng, const WfObjReloc* in, uint32_t count, Elf64_Rela* relas)
{
    _Static_assert(sizeof(Elf64_Rela) == 24u && offsetof(Elf64_Rela, r_info) == 8u && offsetof(Elf64_Rela, r_addend) == 16u, "ELF64 Rela layout");
    _Static_assert(BUSTER_WF_MAX_SYMS <= INT32_MAX, "symbol indices fit below the section tag");
    const __m512i idx = _mm512_setr_epi32(1, 5, 9, 13, 17, 21, 25, 29, 2, 6, 10, 14, 18, 22, 26, 30);
    const __m512i end = _mm512_set1_epi32((int)eng->sym_count);
    for (uint32_t i = 0u; i < count; i += 16u)
    {
        const uint32_t left = count - i;
        __m512i r0;
        __m512i r1;
        __m512i r2;
        __m512i r3;
        wf_load_relocs_16(in + i, left, &r0, &r1, &r2, &r3);

        // Keep the addends in the upper halves for sign extension after the symbol lookup.
        const __m512i lo = _mm512_permutex2var_epi32(r0, idx, r1);
        const __m512i hi = _mm512_permutex2var_epi32(r2, idx, r3);
        const __m512i sym = _mm512_shuffle_i32x4(lo, hi, 0x44);
        // Unused tail lanes read remap[0], the null symbol.
        const __mmask16 named = _mm512_cmplt_epu32_mask(sym, end);
        const __m512i direct = _mm512_maskz_and_epi32(_mm512_movepi32_mask(sym), sym, _mm512_set1_epi32(INT32_MAX));
        const __m512i ids = _mm512_mask_i32gather_epi32(direct, named, sym, eng->sym_remap, 4);
        uint8_t* const out = (uint8_t*)(relas + i);
        wf_store_relas_8(out, r0, r1, _mm512_shuffle_i32x4(ids, _mm512_srai_epi32(lo, 31), 0xe4), left);
        if (BUSTER_LIKELY(left > 8u))
        {
            wf_store_relas_8(out + 8u * sizeof(Elf64_Rela), r2, r3, _mm512_shuffle_i32x4(ids, _mm512_srai_epi32(hi, 31), 0xee), left - 8u);
        }
    }
}

// Attribute `weak` on any declaration of a name (#5572): its global symbols are bound STB_WEAK, defined or not, as
// clang binds a name one of whose declarations is weak; on a static one it fails, as in clang.
BUSTER_WF_COLD
static void wf_apply_attr_weak_cold(WfEngine* eng)
{
    for (uint32_t si = 1u; si < eng->sym_count; si += 1u)
    {
        WfObjSym* const sym = &eng->syms[si];
        if ((sym->name_off & BUSTER_WF_IDENT_SRC_BIT) != 0u)
        {
            const uint32_t id = sym->name_off & ~BUSTER_WF_IDENT_SRC_BIT;
            if ((wf_ident_link(eng, id) & BUSTER_WF_LINK_LOG_WEAK) != 0u)
            {
                if (sym->bind == STB_GLOBAL)
                {
                    sym->bind = STB_WEAK;
                }
                else if (sym->bind == STB_LOCAL && eng->ident_sym_idx[id] == si)
                {
                    wf_fail_cold(eng, "weak declaration of a static function or object");
                }
            }
        }
    }
    wf_bind_weak_labels(eng);
}

// The name of symbol SI and its length, or NULL for one without.
BUSTER_WF_COLD_END
static const char* wf_sym_name_cold(const WfEngine* eng, uint32_t si, uint32_t* out_len)
{
    const uint32_t off = eng->syms[si].name_off;
    const uint32_t id = off & ~BUSTER_WF_IDENT_SRC_BIT;
    const bool is_ident = (off & BUSTER_WF_IDENT_SRC_BIT) != 0u;
    const char* const name = off == 0u ? NULL : is_ident ? (const char*)wf_ident_ptr(eng, id) : (const char*)eng->str_pool + off;
    *out_len = name == NULL ? 0u : is_ident ? (uint32_t)eng->ident_str_len[id] : (uint32_t)strlen(name);
    return name;
}

// The ELF linker name of identifier ID (its asm label if renamed, else its source spelling).
BUSTER_WF_COLD_END
static const char* wf_ident_elf_name_cold(const WfEngine* eng, uint32_t id, uint32_t* out_len)
{
    const uint32_t aoff = id != 0u && id < BUSTER_WF_MAX_IDENTS ? eng->ident_asm_off[id] : 0u;
    const char* const name = id == 0u || id >= BUSTER_WF_MAX_IDENTS ? NULL
                             : aoff != 0u                           ? (const char*)eng->str_pool + aoff
                                                                    : (const char*)wf_ident_ptr(eng, id);
    *out_len = name == NULL ? 0u : aoff != 0u ? (uint32_t)strlen(name) : (uint32_t)eng->ident_str_len[id];
    return name;
}

// Whether local defined symbol SI has unit-visible linker name (a file-scope static or an explicit __asm__ label),
// as opposed to an unlabelled block-scope static local that only shares a C identifier spelling.
BUSTER_WF_COLD_END
static bool wf_sym_is_named_local_cold(const WfEngine* eng, uint32_t si)
{
    const uint32_t noff = eng->syms[si].name_off;
    const uint32_t id = noff & ~BUSTER_WF_IDENT_SRC_BIT;
    return (noff & BUSTER_WF_IDENT_SRC_BIT) == 0u || (id < BUSTER_WF_MAX_IDENTS && eng->ident_sym_idx[id] == si);
}

// Whether defined symbol S is a tentative file-scope object definition (as opposed to a zero-initialized object,
// which carries BUSTER_WF_SYM_HAS_VALUE after #6827, or a function/alias/placed object).
static inline bool wf_sym_is_tentative(const WfObjSym* s)
{
    const uint8_t stype = wf_sym_type(s);
    return (s->shndx == BUSTER_WF_SH_BSS || s->shndx == BUSTER_WF_SH_TBSS) &&
           (stype == STT_OBJECT || stype == STT_TLS) && (s->type & BUSTER_WF_SYM_HAS_VALUE) == 0u;
}

// The defined symbol in eng->syms whose ELF linker name matches the spelling of TARGET_ID, or 0 if none (#6659).
// Prefers a completed definition over a tentative one when both share the name.
BUSTER_WF_COLD
static uint32_t wf_find_alias_target_sym_cold(const WfEngine* eng, uint32_t target_id)
{
    uint32_t found = 0u;
    if (target_id != 0u && target_id < BUSTER_WF_MAX_IDENTS)
    {
        const uint32_t tlen = (uint32_t)eng->ident_str_len[target_id];
        const char* const tname = (const char*)wf_ident_ptr(eng, target_id);
        const uint32_t si = eng->ident_sym_idx[target_id];
        if (si != 0u && si < eng->sym_count && eng->syms[si].shndx != SHN_UNDEF)
        {
            uint32_t slen = 0u;
            const char* const sname = wf_sym_name_cold(eng, si, &slen);
            if (sname != NULL && slen == tlen && memcmp(sname, tname, tlen) == 0)
            {
                found = si;
            }
        }
        if ((found == 0u || wf_sym_is_tentative(&eng->syms[found])) && eng->has_asm_renames && tlen != 0u)
        {
            for (uint32_t i = 1u; i < eng->sym_count; i += 1u)
            {
                const WfObjSym* const s = &eng->syms[i];
                if (i != found && s->shndx != SHN_UNDEF && (s->name_off & BUSTER_WF_IDENT_SRC_BIT) == 0u &&
                    (s->bind != STB_LOCAL || wf_sym_is_named_local_cold(eng, i)))
                {
                    uint32_t slen = 0u;
                    const char* const sname = wf_sym_name_cold(eng, i, &slen);
                    if (sname != NULL && slen == tlen && memcmp(sname, tname, tlen) == 0)
                    {
                        if (found == 0u || !wf_sym_is_tentative(s))
                        {
                            found = i;
                            if (!wf_sym_is_tentative(s))
                            {
                                break;
                            }
                        }
                    }
                }
            }
        }
    }
    return found;
}

// The symbol an `alias` object names (#5855), through other aliases if its target is one. 0, with the compile failed,
// where clang refuses the alias or an access through it would address the wrong thing: a target this unit does not
// define, a cycle, a function, a thread-local target of an ordinary object or the reverse, a target renamed by an asm
// label (the attribute gives the assembler name), and a name that has a definition of its own.
BUSTER_WF_COLD
static uint32_t wf_object_alias_target_cold(WfEngine* eng, const WfSymAlias* al)
{
    const uint32_t asym = eng->ident_sym_idx[al->alias_id];
    uint32_t target_id = al->target_id;
    uint32_t tsym = 0u;
    // Each step follows one alias, so a chain longer than the table is a cycle.
    for (uint32_t step = 0u; step <= eng->sym_alias_count && tsym == 0u && target_id != 0u; step += 1u)
    {
        tsym = wf_find_alias_target_sym_cold(eng, target_id);
        if (tsym == 0u)
        {
            const uint32_t tlen = (uint32_t)eng->ident_str_len[target_id];
            const char* const tname = (const char*)wf_ident_ptr(eng, target_id);
            uint32_t next_id = 0u;
            for (uint32_t i = 0u; i < eng->sym_alias_count; i += 1u)
            {
                const uint32_t aid = eng->sym_aliases[i].alias_id;
                uint32_t alen = 0u;
                const char* const aname = wf_ident_elf_name_cold(eng, aid, &alen);
                if (aname != NULL && alen == tlen && memcmp(aname, tname, tlen) == 0)
                {
                    next_id = eng->sym_aliases[i].target_id;
                }
            }
            target_id = next_id;
        }
    }
    const uint8_t type = tsym != 0u ? wf_sym_type(&eng->syms[tsym]) : (uint8_t)STT_NOTYPE;
    const char* why = NULL;
    if (asym != 0u && asym < eng->sym_count && eng->syms[asym].shndx != SHN_UNDEF)
    {
        why = " has the alias attribute and a definition";
    }
    else if (tsym == 0u)
    {
        why = " has the alias attribute, whose target is not defined in this unit under that name";
    }
    else if (type != STT_OBJECT && type != STT_TLS)
    {
        why = " is an object whose alias attribute names a function";
    }
    else if ((type == STT_TLS) != (al->kind == BUSTER_WF_ALIAS_TLS))
    {
        why = " and the target of its alias attribute are not both thread-local";
    }
    if (why != NULL)
    {
        wf_fail_ident_cold(eng, al->alias_id, why);
        tsym = 0u;
    }
    return tsym;
}

// The section alignment that the unit's `aligned` functions need, and the check that each of them which has an address
// got what it asked for (#5861); in a section of its own, that section's alignment (#5792). One that did not fails the unit: an alias of a function with a smaller
// alignment, or a function whose declaration with the attribute came after its definition was lowered.
BUSTER_WF_COLD
static void wf_check_fn_aligns_cold(WfEngine* eng, WfExtraLayout* xl)
{
    for (uint32_t i = 0u; i < eng->fn_align_count && !eng->failed; i += 1u)
    {
        const uint32_t id = eng->fn_align_ids[i];
        const uint32_t align = eng->fn_align_vals[i];
        const uint32_t si = eng->ident_sym_idx[id];
        if (si != 0u && si < eng->sym_count)
        {
            const uint16_t sh = eng->syms[si].shndx;
            const bool in_extra = (sh & BUSTER_WF_SH_EXTRA) != 0u && sh != SHN_UNDEF && sh < SHN_LORESERVE;
            if (sh == BUSTER_WF_SH_TEXT || in_extra)
            {
                if ((eng->syms[si].value & (align - 1u)) != 0u)
                {
                    wf_fail_ident_cold(eng, id, ": the aligned attribute on an alias or after the function's definition is not supported");
                }
                if (sh == BUSTER_WF_SH_TEXT)
                {
                    eng->text_align = align > eng->text_align ? align : eng->text_align;
                }
                else if (xl != NULL)
                {
                    // An alias may ask for more than the function it names. wf_extra_finalize_layout_cold comes later.
                    WfExtraSec* const sec = &xl->secs[sh & ~BUSTER_WF_SH_EXTRA];
                    sec->align = align > sec->align ? align : sec->align;
                }
            }
        }
    }
}

// ELF visibility combination (gABI Table 4-8): STV_DEFAULT yields to any non-default, and smaller non-zero wins
// (STV_INTERNAL=1 < STV_HIDDEN=2 < STV_PROTECTED=3).
static inline uint8_t wf_merge_vis(uint8_t a, uint8_t b)
{
    return a == STV_DEFAULT ? b : b == STV_DEFAULT ? a : a < b ? a : b;
}

// Whether S is an object, which no call of a function with its name may lead to. A static one keeps its name to itself. One with external linkage
// and the function's identifier redeclares it, which fails the unit. One that only a label names is joined in wf_join_asm_symbols_cold (#6659).
BUSTER_WF_COLD_END
static bool wf_sym_is_object_cold(WfEngine* eng, const WfObjSym* s)
{
    const uint8_t type = wf_sym_type(s);
    const bool is_object = type == STT_OBJECT || type == STT_TLS;
    if (is_object && s->bind != STB_LOCAL && (s->name_off & BUSTER_WF_IDENT_SRC_BIT) != 0u)
    {
        wf_fail_cold(eng, "an object has the name of a library function that the unit calls by its builtin");
    }
    return is_object;
}

// Whether S is a library function's as its builtin (wf_library_builtin_bind_cold). Its name is the end of the builtin's in the pool. Any other
// string there, such as a label of the source, has a zero before it.
BUSTER_WF_COLD_END
static bool wf_sym_is_builtin_use_cold(const WfEngine* eng, const WfObjSym* s)
{
    return s->shndx == SHN_UNDEF && (s->name_off & BUSTER_WF_IDENT_SRC_BIT) == 0u && s->name_off > 10u &&
           memcmp(eng->str_pool + s->name_off - 10u, "__builtin_", 10u) == 0;
}

// Gives the relocations that name symbol i symbol sym_remap[i] instead.
BUSTER_WF_COLD_END
static void wf_move_relocs_cold(const WfEngine* eng, WfObjReloc* relocs, uint32_t count)
{
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        const uint32_t sym = relocs[i].sym_idx;
        relocs[i].sym_idx = sym < eng->sym_count ? eng->sym_remap[sym] : sym;
    }
}

// Hash of a symbol name for wf_join_asm_symbols_cold's open-addressed table.
BUSTER_WF_COLD_END
static uint32_t wf_sym_name_hash_cold(const char* name, uint32_t len)
{
    uint32_t h = 2166136261u;
    for (uint32_t i = 0u; i < len; i += 1u)
    {
        h = (h ^ (uint8_t)name[i]) * 16777619u;
    }
    return h;
}

// Marks symbols referenced by COUNT relocations in REF_BITS, and PLT32 targets in CALL_BITS when non-NULL.
BUSTER_WF_COLD_END
static void wf_mark_sym_refs_cold(const WfObjReloc* relocs, uint32_t count, uint32_t sym_count, uint64_t* ref_bits, uint64_t* call_bits)
{
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        const uint32_t si = relocs[i].sym_idx;
        if (si > 0u && si < sym_count)
        {
            ref_bits[si >> 6] |= UINT64_C(1) << (si & 63u);
            if (call_bits != NULL && relocs[i].type == R_X86_64_PLT32)
            {
                call_bits[si >> 6] |= UINT64_C(1) << (si & 63u);
            }
        }
    }
}

// Fails with a NUL-terminated copy of NAME[0..len) and SUFFIX.
BUSTER_WF_COLD_END
static void wf_fail_sym_name_cold(WfEngine* eng, const char* name, uint32_t len, const char* suffix)
{
    char buf[97];
    const uint32_t n = len < 96u ? len : 96u;
    memcpy(buf, name, n);
    buf[n] = '\0';
    wf_fail_named_cold(eng, buf, suffix);
}

// Remaps symbol FROM to TO in eng->sym_remap, initializing the identity map on the first remap, and clears FROM
// so wf_find_unnamed_symbols omits it (adjusting local_sym_count if FROM was a local tentative definition).
BUSTER_WF_COLD_END
static void wf_remap_sym_cold(WfEngine* eng, bool* joined, uint32_t from, uint32_t to)
{
    if (!*joined)
    {
        for (uint32_t i = 0u; i < eng->sym_count; i += 1u)
        {
            eng->sym_remap[i] = i;
        }
        *joined = true;
    }
    eng->sym_remap[from] = to;
    WfObjSym* const s = &eng->syms[from];
    if (s->bind == STB_LOCAL)
    {
        eng->local_sym_count -= 1u;
        s->bind = STB_GLOBAL;
    }
    if (s->shndx == BUSTER_WF_SH_BSS || s->shndx == BUSTER_WF_SH_TBSS)
    {
        eng->bss_has_gaps = true;
    }
    s->shndx = SHN_UNDEF;
    s->value = 0u;
    s->size = 0u;
    wf_sym_set_type(s, STT_NOTYPE);
}

// Whether symbol S is thread-local.
static inline bool wf_sym_is_tls(const WfObjSym* s)
{
    return wf_sym_type(s) == STT_TLS || s->shndx == BUSTER_WF_SH_TDATA || s->shndx == BUSTER_WF_SH_TBSS;
}

// Joins tentative definitions in BUCKET onto canonical defined symbol DEF (same linkage, same TLS, size <= DEF),
// failing on incompatible kinds, TLS mismatch, or oversized tentative definitions (#6659, #6827).
BUSTER_WF_COLD_END
static void wf_join_tentatives_to_def_cold(WfEngine* eng, const uint32_t* next, uint32_t head, uint32_t def,
                                           bool want_local, const char* name, uint32_t len, bool* joined)
{
    const WfObjSym* const d = &eng->syms[def];
    const uint8_t dtype = wf_sym_type(d);
    const bool d_obj = dtype == STT_OBJECT || dtype == STT_TLS;
    const bool d_tls = wf_sym_is_tls(d);
    const uint32_t d_size = d->size;
    for (uint32_t si = head; si != 0u && !eng->failed; si = next[si])
    {
        const WfObjSym* const s = &eng->syms[si];
        const bool match_bind = want_local ? (s->bind == STB_LOCAL && wf_sym_is_named_local_cold(eng, si)) : (s->bind != STB_LOCAL);
        if (si != def && s->shndx != SHN_UNDEF && match_bind && wf_sym_is_tentative(s))
        {
            if (!d_obj || s->size > d_size)
            {
                wf_fail_sym_name_cold(eng, name, len, ": two definitions share this assembler name");
            }
            else if (d_tls != wf_sym_is_tls(s))
            {
                wf_fail_sym_name_cold(eng, name, len, ": declared both thread-local and not thread-local");
            }
            else
            {
                wf_remap_sym_cold(eng, joined, si, def);
            }
        }
    }
}

// Resolves one bucket of active symbols that all share the ELF linker name NAME[0..len) (#6555, #6659, #6827).
BUSTER_WF_COLD_END
static void wf_join_sym_bucket_cold(WfEngine* eng, const uint32_t* next, uint32_t head, const char* name, uint32_t len,
                                    const uint64_t* call_bits, bool* joined)
{
    uint32_t gval_count = 0u;
    uint32_t gval = 0u;
    uint32_t gtent_count = 0u;
    uint32_t gtent = 0u;
    uint32_t lval_count = 0u;
    uint32_t lval = 0u;
    uint32_t ltent_count = 0u;
    uint32_t ltent = 0u;
    uint32_t gundef_count = 0u;
    uint32_t regular_undef_count = 0u;
    for (uint32_t si = head; si != 0u; si = next[si])
    {
        const WfObjSym* const s = &eng->syms[si];
        if (s->shndx != SHN_UNDEF)
        {
            const bool tent = wf_sym_is_tentative(s);
            if (s->bind != STB_LOCAL)
            {
                if (tent)
                {
                    gtent_count += 1u;
                    if (gtent == 0u || s->size > eng->syms[gtent].size)
                    {
                        gtent = si;
                    }
                }
                else
                {
                    gval_count += 1u;
                    gval = gval == 0u ? si : gval;
                }
            }
            else if (wf_sym_is_named_local_cold(eng, si))
            {
                if (tent)
                {
                    ltent_count += 1u;
                    if (ltent == 0u || s->size > eng->syms[ltent].size)
                    {
                        ltent = si;
                    }
                }
                else
                {
                    lval_count += 1u;
                    lval = lval == 0u ? si : lval;
                }
            }
        }
        else if (s->bind != STB_LOCAL)
        {
            gundef_count += 1u;
            regular_undef_count += wf_sym_is_builtin_use_cold(eng, s) ? 0u : 1u;
        }
    }

    const bool has_gdef = (gval_count | gtent_count) != 0u;
    const bool has_ldef = (lval_count | ltent_count) != 0u;
    if (gval_count + lval_count >= 2u || (has_gdef && has_ldef))
    {
        wf_fail_sym_name_cold(eng, name, len, ": two definitions share this assembler name");
    }
    else
    {
        const uint32_t gdef = gval != 0u ? gval : gtent;
        const uint32_t ldef = lval != 0u ? lval : ltent;
        if (has_gdef && (gtent_count >= 2u || (gval_count == 1u && gtent_count != 0u)))
        {
            wf_join_tentatives_to_def_cold(eng, next, head, gdef, false, name, len, joined);
            if (!eng->failed && gval_count == 0u)
            {
                // Among pure tentative globals, keep GLOBAL over WEAK and combine visibility symmetrically.
                WfObjSym* const d = &eng->syms[gdef];
                for (uint32_t si = head; si != 0u; si = next[si])
                {
                    if (si != gdef && eng->sym_remap[si] == gdef)
                    {
                        if (d->bind == STB_WEAK && eng->syms[si].bind == STB_GLOBAL)
                        {
                            d->bind = STB_GLOBAL;
                        }
                        wf_sym_set_vis(d, wf_merge_vis(wf_sym_vis(d), wf_sym_vis(&eng->syms[si])));
                    }
                }
            }
        }
        else if (has_ldef && (ltent_count >= 2u || (lval_count == 1u && ltent_count != 0u)))
        {
            wf_join_tentatives_to_def_cold(eng, next, head, ldef, true, name, len, joined);
        }

        if (!eng->failed && has_gdef && gundef_count != 0u)
        {
            WfObjSym* const d = &eng->syms[gdef];
            const uint8_t dtype = wf_sym_type(d);
            const bool d_obj = dtype == STT_OBJECT || dtype == STT_TLS;
            const bool d_tls = wf_sym_is_tls(d);
            for (uint32_t si = head; si != 0u && !eng->failed; si = next[si])
            {
                const WfObjSym* const u = &eng->syms[si];
                if (u->shndx == SHN_UNDEF && u->bind != STB_LOCAL && (!*joined || eng->sym_remap[si] == si))
                {
                    const bool is_builtin = wf_sym_is_builtin_use_cold(eng, u);
                    const bool is_called = ((call_bits[si >> 6] >> (si & 63u)) & 1u) != 0u;
                    if (is_builtin && d_obj)
                    {
                        wf_fail_cold(eng, "an object has the name of a library function that the unit calls by its builtin");
                    }
                    else if (d_tls != wf_sym_is_tls(u))
                    {
                        wf_fail_sym_name_cold(eng, name, len, ": declared both thread-local and not thread-local");
                    }
                    else if (d_obj && is_called)
                    {
                        wf_fail_sym_name_cold(eng, name, len, ": a call names an object in this unit");
                    }
                    else
                    {
                        // A defined global keeps its own binding and visibility, as in Clang, regardless of declaration order.
                        wf_remap_sym_cold(eng, joined, si, gdef);
                    }
                }
            }
        }
        else if (!eng->failed && !has_gdef && gundef_count != 0u)
        {
            bool join_regular_to_local = false;
            bool join_builtin_to_local = false;
            if (has_ldef)
            {
                const uint8_t ltype = wf_sym_type(&eng->syms[ldef]);
                const bool l_obj = ltype == STT_OBJECT || ltype == STT_TLS;
                join_regular_to_local = regular_undef_count != 0u;
                join_builtin_to_local = !l_obj;
            }
            if (!eng->failed && (join_regular_to_local || join_builtin_to_local))
            {
                const WfObjSym* const l = &eng->syms[ldef];
                const uint8_t ltype = wf_sym_type(l);
                const bool l_obj = ltype == STT_OBJECT || ltype == STT_TLS;
                const bool l_tls = wf_sym_is_tls(l);
                for (uint32_t si = head; si != 0u && !eng->failed; si = next[si])
                {
                    const WfObjSym* const u = &eng->syms[si];
                    const bool is_builtin = wf_sym_is_builtin_use_cold(eng, u);
                    const bool take = u->shndx == SHN_UNDEF && u->bind != STB_LOCAL && (!*joined || eng->sym_remap[si] == si) &&
                                      (is_builtin ? join_builtin_to_local : join_regular_to_local);
                    if (take)
                    {
                        const bool is_called = ((call_bits[si >> 6] >> (si & 63u)) & 1u) != 0u;
                        if (l_tls != wf_sym_is_tls(u))
                        {
                            wf_fail_sym_name_cold(eng, name, len, ": declared both thread-local and not thread-local");
                        }
                        else if (l_obj && is_called)
                        {
                            wf_fail_sym_name_cold(eng, name, len, ": a call names an object in this unit");
                        }
                        else
                        {
                            wf_remap_sym_cold(eng, joined, si, ldef);
                        }
                    }
                }
            }
            uint32_t canon = 0u;
            uint32_t remain = 0u;
            for (uint32_t si = head; si != 0u && !eng->failed; si = next[si])
            {
                const WfObjSym* const u = &eng->syms[si];
                const bool is_builtin = wf_sym_is_builtin_use_cold(eng, u);
                const bool moved = is_builtin ? join_builtin_to_local : join_regular_to_local;
                if (u->shndx == SHN_UNDEF && u->bind != STB_LOCAL && !moved && (!*joined || eng->sym_remap[si] == si))
                {
                    remain += 1u;
                    if (canon == 0u || (!is_builtin && wf_sym_is_builtin_use_cold(eng, &eng->syms[canon])))
                    {
                        canon = si;
                    }
                }
            }
            if (!eng->failed && remain >= 2u)
            {
                bool has_tls = false;
                bool has_nontls = false;
                bool has_non_obj = false;
                uint8_t merged_bind = STB_GLOBAL;
                uint8_t merged_vis = STV_DEFAULT;
                for (uint32_t si = head; si != 0u; si = next[si])
                {
                    const WfObjSym* const u = &eng->syms[si];
                    const bool is_builtin = wf_sym_is_builtin_use_cold(eng, u);
                    const bool moved = is_builtin ? join_builtin_to_local : join_regular_to_local;
                    if (u->shndx == SHN_UNDEF && u->bind != STB_LOCAL && !moved && (!*joined || eng->sym_remap[si] == si))
                    {
                        const uint8_t utype = wf_sym_type(u);
                        const bool is_called = ((call_bits[si >> 6] >> (si & 63u)) & 1u) != 0u;
                        has_tls = has_tls || utype == STT_TLS;
                        has_nontls = has_nontls || utype != STT_TLS;
                        has_non_obj = has_non_obj || utype != STT_OBJECT || is_called;
                        merged_bind = u->bind == STB_WEAK ? STB_WEAK : merged_bind;
                        merged_vis = wf_merge_vis(merged_vis, wf_sym_vis(u));
                    }
                }
                if (has_tls && has_nontls)
                {
                    wf_fail_sym_name_cold(eng, name, len, ": declared both thread-local and not thread-local");
                }
                else
                {
                    const uint8_t merged_type = has_tls ? STT_TLS : (has_non_obj ? STT_NOTYPE : STT_OBJECT);
                    WfObjSym* const c = &eng->syms[canon];
                    if (merged_bind == STB_WEAK || merged_type == STT_NOTYPE)
                    {
                        eng->outside_fns += 1u;
                    }
                    c->bind = merged_bind;
                    c->type = wf_sym_type_vis(merged_type, merged_vis);
                    for (uint32_t si = head; si != 0u; si = next[si])
                    {
                        const WfObjSym* const u = &eng->syms[si];
                        const bool is_builtin = wf_sym_is_builtin_use_cold(eng, u);
                        const bool moved = is_builtin ? join_builtin_to_local : join_regular_to_local;
                        if (si != canon && u->shndx == SHN_UNDEF && u->bind != STB_LOCAL && !moved && (!*joined || eng->sym_remap[si] == si))
                        {
                            wf_remap_sym_cold(eng, joined, si, canon);
                        }
                    }
                }
            }
        }
    }
}

// Joins symbols that share an ELF linker name (#6555, #6659) — from __asm__ labels, library builtins, or aliases —
// into one symbol per global name, keeping a definition's binding and visibility while merging weak binding and
// visibility across undefined externs, rejecting conflicting definitions or TLS mismatches, and redirecting all
// relocations and .init_array/.fini_array entries. Runs only when eng->has_asm_renames is true.
BUSTER_WF_COLD_END
static void wf_join_asm_symbols_cold(WfEngine* eng)
{
    const uint32_t sym_count = eng->sym_count;
    bool need_full = false;
    if (sym_count > 1u)
    {
        const WfObjSym* const syms = eng->syms;
        const char* asm_names[64];
        uint32_t asm_lens[64];
        uint32_t asm_count = 0u;
        uint64_t len_mask = 0u;
        uint64_t b0_mask = 0u;
        for (uint32_t si = 1u; si < sym_count && !need_full; si += 1u)
        {
            const uint32_t noff = syms[si].name_off;
            if (noff != 0u && (noff & BUSTER_WF_IDENT_SRC_BIT) == 0u)
            {
                uint32_t alen = 0u;
                const char* const aname = wf_sym_name_cold(eng, si, &alen);
                if (aname != NULL && alen != 0u)
                {
                    for (uint32_t j = 0u; j < asm_count && !need_full; j += 1u)
                    {
                        need_full = asm_lens[j] == alen && memcmp(asm_names[j], aname, alen) == 0;
                    }
                    if (!need_full)
                    {
                        if (asm_count < 64u)
                        {
                            asm_names[asm_count] = aname;
                            asm_lens[asm_count] = alen;
                            asm_count += 1u;
                            len_mask |= UINT64_C(1) << (alen & 63u);
                            b0_mask |= UINT64_C(1) << ((uint8_t)aname[0] & 63u);
                        }
                        else
                        {
                            need_full = true;
                        }
                    }
                }
            }
        }
        if (!need_full && asm_count != 0u)
        {
            for (uint32_t si = 1u; si < sym_count && !need_full; si += 1u)
            {
                const uint32_t noff = syms[si].name_off;
                if ((noff & BUSTER_WF_IDENT_SRC_BIT) != 0u)
                {
                    const uint32_t id = noff & ~BUSTER_WF_IDENT_SRC_BIT;
                    const uint32_t slen = (uint32_t)eng->ident_str_len[id];
                    if (slen != 0u && ((len_mask >> (slen & 63u)) & 1u) != 0u)
                    {
                        const char* const sname = (const char*)wf_ident_ptr(eng, id);
                        if (((b0_mask >> ((uint8_t)sname[0] & 63u)) & 1u) != 0u)
                        {
                            for (uint32_t j = 0u; j < asm_count && !need_full; j += 1u)
                            {
                                need_full = asm_lens[j] == slen && memcmp(asm_names[j], sname, slen) == 0;
                            }
                        }
                    }
                }
            }
        }
    }
    if (need_full)
    {
        uint64_t ref_bits[BUSTER_WF_MAX_SYMS / 64u];
        uint64_t call_bits[BUSTER_WF_MAX_SYMS / 64u];
        const uint32_t nwords = (sym_count + 63u) >> 6;
        memset(ref_bits, 0, (size_t)nwords * sizeof(uint64_t));
        memset(call_bits, 0, (size_t)nwords * sizeof(uint64_t));
        wf_mark_sym_refs_cold(eng->relocs, eng->reloc_count, sym_count, ref_bits, call_bits);
        wf_mark_sym_refs_cold(eng->data_relocs, eng->data_reloc_count, sym_count, ref_bits, NULL);
        wf_mark_sym_refs_cold(eng->tls_relocs, eng->tls_reloc_count, sym_count, ref_bits, NULL);
        wf_mark_sym_refs_cold(eng->init_other.relocs, eng->init_other.reloc_count, sym_count, ref_bits, NULL);
        for (uint32_t i = 0u; i < eng->init_fn_count; i += 1u)
        {
            const uint32_t si = eng->ident_sym_idx[eng->init_fns[i].name_id];
            if (si > 0u && si < sym_count)
            {
                ref_bits[si >> 6] |= UINT64_C(1) << (si & 63u);
            }
        }

        uint32_t ht_cap = 64u;
        while (ht_cap < sym_count * 2u && ht_cap < (BUSTER_WF_MAX_SYMS * 2u))
        {
            ht_cap <<= 1;
        }
        uint32_t ht_stack[4096];
        uint32_t next_stack[2048];
        uint32_t* ht = ht_stack;
        uint32_t* next = next_stack;
        void* mapped = NULL;
        size_t map_bytes = 0u;
        bool mem_ok = true;
        if (sym_count > 2048u || ht_cap > 4096u)
        {
            map_bytes = ((size_t)ht_cap + (size_t)sym_count) * sizeof(uint32_t);
            mapped = mmap(NULL, map_bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
            mem_ok = mapped != MAP_FAILED;
            if (mem_ok)
            {
                ht = (uint32_t*)mapped;
                next = ht + ht_cap;
            }
            else
            {
                mapped = NULL;
                wf_fail_cold(eng, "out of memory while joining symbols");
            }
        }
        else
        {
            memset(ht, 0, (size_t)ht_cap * sizeof(uint32_t));
            memset(next, 0, (size_t)sym_count * sizeof(uint32_t));
        }

        if (mem_ok)
        {
            const uint32_t ht_mask = ht_cap - 1u;
            uint32_t dup_slots[256];
            uint32_t dup_count = 0u;
            bool overflow_dups = false;
            for (uint32_t si = 1u; si < sym_count; si += 1u)
            {
                const bool active = eng->syms[si].shndx != SHN_UNDEF || ((ref_bits[si >> 6] >> (si & 63u)) & 1u) != 0u;
                uint32_t len = 0u;
                const char* const name = active ? wf_sym_name_cold(eng, si, &len) : NULL;
                if (name != NULL && len != 0u)
                {
                    uint32_t slot = wf_sym_name_hash_cold(name, len) & ht_mask;
                    while (ht[slot] != 0u)
                    {
                        uint32_t hlen = 0u;
                        const char* const hname = wf_sym_name_cold(eng, ht[slot], &hlen);
                        if (hname != NULL && hlen == len && memcmp(hname, name, len) == 0)
                        {
                            break;
                        }
                        slot = (slot + 1u) & ht_mask;
                    }
                    if (ht[slot] == 0u)
                    {
                        ht[slot] = si;
                    }
                    else
                    {
                        if (next[ht[slot]] == 0u)
                        {
                            if (dup_count < 256u)
                            {
                                dup_slots[dup_count++] = slot;
                            }
                            else
                            {
                                overflow_dups = true;
                            }
                        }
                        next[si] = next[ht[slot]];
                        next[ht[slot]] = si;
                    }
                }
            }

            bool joined = false;
            if (!overflow_dups)
            {
                for (uint32_t di = 0u; di < dup_count && !eng->failed; di += 1u)
                {
                    const uint32_t head = ht[dup_slots[di]];
                    uint32_t len = 0u;
                    const char* const name = wf_sym_name_cold(eng, head, &len);
                    wf_join_sym_bucket_cold(eng, next, head, name, len, call_bits, &joined);
                }
            }
            else
            {
                for (uint32_t slot = 0u; slot < ht_cap && !eng->failed; slot += 1u)
                {
                    const uint32_t head = ht[slot];
                    if (head != 0u && next[head] != 0u)
                    {
                        uint32_t len = 0u;
                        const char* const name = wf_sym_name_cold(eng, head, &len);
                        wf_join_sym_bucket_cold(eng, next, head, name, len, call_bits, &joined);
                    }
                }
            }

            if (joined && !eng->failed)
            {
                wf_move_relocs_cold(eng, eng->relocs, eng->reloc_count);
                wf_move_relocs_cold(eng, eng->data_relocs, eng->data_reloc_count);
                wf_move_relocs_cold(eng, eng->tls_relocs, eng->tls_reloc_count);
                wf_move_relocs_cold(eng, eng->init_other.relocs, eng->init_other.reloc_count);
                for (uint32_t i = 0u; i < eng->init_fn_count; i += 1u)
                {
                    const uint32_t id = eng->init_fns[i].name_id;
                    const uint32_t si = eng->ident_sym_idx[id];
                    if (si != 0u && si < sym_count && eng->sym_remap[si] != si)
                    {
                        wf_set_ident_sym_idx(eng, id, eng->sym_remap[si]);
                    }
                }
                for (uint32_t i = 0u; i < eng->fn_align_count; i += 1u)
                {
                    const uint32_t id = eng->fn_align_ids[i];
                    const uint32_t si = eng->ident_sym_idx[id];
                    if (si != 0u && si < sym_count && eng->sym_remap[si] != si)
                    {
                        wf_set_ident_sym_idx(eng, id, eng->sym_remap[si]);
                    }
                }
            }
        }
        if (mapped != NULL)
        {
            munmap(mapped, map_bytes);
        }
    }
}

// How long .strtab can get, for an object that has little room.
static uint64_t wf_symbol_names_bytes(const WfEngine* eng)
{
    uint64_t bytes = 0u;
    for (uint32_t i = 1u; i < eng->sym_count; i += 1u)
    {
        const uint32_t name = eng->syms[i].name_off;
        const bool ident = (name & BUSTER_WF_IDENT_SRC_BIT) != 0u;
        bytes += 1u + (ident ? eng->ident_str_len[name & ~BUSTER_WF_IDENT_SRC_BIT] : strlen((const char*)eng->str_pool + name));
    }
    return bytes;
}

// What wf_build_elf needs for few objects: the symbols that the object doesn't have, and the sections that attributes add.
typedef struct WfElfScratch WfElfScratch;
struct WfElfScratch
{
    uint64_t left_out[BUSTER_WF_MAX_SYMS / 64u];
    WfExtraLayout extra;
};

// The names of the sections. An object without the last ones has a shorter table: it ends where the first of those starts.
#define BUSTER_WF_ELF_NAMES "\0.text\0.rodata\0.data\0.bss\0.rela.text\0.symtab\0.strtab\0.shstrtab\0.comment\0.note.GNU-stack\0.rela.data\0.tdata\0.tbss\0.eh_frame\0.rela.eh_frame"
#define BUSTER_WF_ELF_NAMES_PLAIN 88u // without .rela.data and all behind it
#define BUSTER_WF_ELF_NAMES_DREL 99u  // without .tdata and all behind it
#define BUSTER_WF_ELF_NAMES_TLS 112u  // without .eh_frame and .rela.eh_frame
#define BUSTER_WF_ELF_NAMES_ALL 137u
_Static_assert(sizeof(BUSTER_WF_ELF_NAMES) == BUSTER_WF_ELF_NAMES_ALL, "with the zero at the end");

// The first BUSTER_WF_SH_COUNT sections are in every object; these follow them where an object has them.
enum WfElfSection
{
    WF_ELF_DREL = BUSTER_WF_SH_COUNT,
    WF_ELF_TDATA,
    WF_ELF_TBSS,
    WF_ELF_EH_FRAME,
    WF_ELF_EH_RELA,
    WF_ELF_TREL,
    WF_ELF_SECTIONS,
};

// The words of a section's header, a byte each: what is the same in all objects. Its place and size are not, nor the
// alignment that objects ask for.
#define BUSTER_WF_ELF_SECTION(name, type, flags, link, info, align, entry) { (name), (type), (flags), 0, 0, 0, 0, 0, 0, 0, (link), (info), (align), 0, (entry), 0 }
#define BUSTER_WF_ELF_RELA(name, of) BUSTER_WF_ELF_SECTION((name), SHT_RELA, SHF_INFO_LINK, BUSTER_WF_SH_SYMTAB, (of), 8, sizeof(Elf64_Rela))

// The parts of an object that are the same in all of them. wf_build_elf widens them into the object and then stores the
// few fields that differ: a small unit runs that code once and so pays it by the cache line, as it does these tables.
typedef struct WfElfParts WfElfParts;
struct WfElfParts
{
    Elf64_Ehdr header;
    uint8_t sections[WF_ELF_SECTIONS][16];
    char comment[32];
    uint8_t first_syms[2][32]; // the null symbol and the four sections', a byte for each half word, and the unit's first one's place
    char names[192];
};

static const WfElfParts wf_elf_parts __attribute__((aligned(64))) = {
    .header = {
        .e_ident = { ELFMAG0, ELFMAG1, ELFMAG2, ELFMAG3, ELFCLASS64, ELFDATA2LSB, EV_CURRENT, ELFOSABI_NONE },
        .e_type = ET_REL,
        .e_machine = EM_X86_64,
        .e_version = EV_CURRENT,
        .e_ehsize = sizeof(Elf64_Ehdr),
        .e_shentsize = sizeof(Elf64_Shdr),
        .e_shstrndx = BUSTER_WF_SH_SHSTRTAB,
    },
    .sections = {
        [BUSTER_WF_SH_TEXT] = BUSTER_WF_ELF_SECTION(1, SHT_PROGBITS, SHF_ALLOC | SHF_EXECINSTR, 0, 0, 0, 0),
        [BUSTER_WF_SH_RODATA] = BUSTER_WF_ELF_SECTION(7, SHT_PROGBITS, SHF_ALLOC, 0, 0, 0, 0),
        [BUSTER_WF_SH_DATA] = BUSTER_WF_ELF_SECTION(15, SHT_PROGBITS, SHF_WRITE | SHF_ALLOC, 0, 0, 0, 0),
        [BUSTER_WF_SH_BSS] = BUSTER_WF_ELF_SECTION(21, SHT_NOBITS, SHF_WRITE | SHF_ALLOC, 0, 0, 0, 0),
        [BUSTER_WF_SH_RELA] = BUSTER_WF_ELF_RELA(26, BUSTER_WF_SH_TEXT),
        [BUSTER_WF_SH_SYMTAB] = BUSTER_WF_ELF_SECTION(37, SHT_SYMTAB, 0, BUSTER_WF_SH_STRTAB, 0, 8, sizeof(Elf64_Sym)),
        [BUSTER_WF_SH_STRTAB] = BUSTER_WF_ELF_SECTION(45, SHT_STRTAB, 0, 0, 0, 1, 0),
        [BUSTER_WF_SH_SHSTRTAB] = BUSTER_WF_ELF_SECTION(53, SHT_STRTAB, 0, 0, 0, 1, 0),
        [BUSTER_WF_SH_COMMENT] = BUSTER_WF_ELF_SECTION(63, SHT_PROGBITS, SHF_MERGE | SHF_STRINGS, 0, 0, 1, 1),
        [BUSTER_WF_SH_GNUSTACK] = BUSTER_WF_ELF_SECTION(72, SHT_PROGBITS, 0, 0, 0, 1, 0),
        [WF_ELF_DREL] = BUSTER_WF_ELF_RELA(BUSTER_WF_ELF_NAMES_PLAIN, BUSTER_WF_SH_DATA),
        [WF_ELF_TDATA] = BUSTER_WF_ELF_SECTION(BUSTER_WF_ELF_NAMES_DREL, SHT_PROGBITS, 0, 0, 0, 0, 0),
        [WF_ELF_TBSS] = BUSTER_WF_ELF_SECTION(106, SHT_NOBITS, 0, 0, 0, 0, 0),
        [WF_ELF_EH_FRAME] = BUSTER_WF_ELF_SECTION(BUSTER_WF_ELF_NAMES_TLS, 0, SHF_ALLOC, 0, 0, 8, 0),
        [WF_ELF_EH_RELA] = BUSTER_WF_ELF_RELA(122, 0),
        [WF_ELF_TREL] = BUSTER_WF_ELF_RELA(0, 0),
    },
    .comment = "buster wavefront",
    .first_syms = {
        { [14] = ELF64_ST_INFO(STB_LOCAL, STT_SECTION), [15] = BUSTER_WF_SH_TEXT, [26] = ELF64_ST_INFO(STB_LOCAL, STT_SECTION), [27] = BUSTER_WF_SH_RODATA },
        { [6] = ELF64_ST_INFO(STB_LOCAL, STT_SECTION), [7] = BUSTER_WF_SH_DATA, [18] = ELF64_ST_INFO(STB_LOCAL, STT_SECTION), [19] = BUSTER_WF_SH_BSS },
    },
    .names = BUSTER_WF_ELF_NAMES,
};

// Writes a section's header, and returns it for the fields that only some sections have.
static inline Elf64_Shdr* wf_elf_section(Elf64_Shdr* at, uint32_t kind, uint32_t offset, uint32_t size)
{
    _Static_assert(sizeof(Elf64_Shdr) == 64u && sizeof(Elf64_Ehdr) == 64u, "a header is a vector");
    _mm512_storeu_si512((void*)at, _mm512_cvtepu8_epi32(_mm_load_si128((const __m128i*)(const void*)wf_elf_parts.sections[kind])));
    at->sh_offset = offset;
    at->sh_size = size;
    return at;
}

// Zeros between two sections, at most 15 bytes. What stands behind them may be written already.
static inline void wf_elf_zeros(uint8_t* out, uint32_t from, uint32_t to)
{
    _mm_mask_storeu_epi8(out + from, (__mmask16)_bzhi_u32(0xffffu, to - from), _mm_setzero_si128());
}

// Out of line, as it was before wf_apply_pragma_weak_cold's test made it small enough to inline into its callers.
static __attribute__((noinline)) bool wf_build_elf(WfEngine* eng)
{
    wf_flush_and_patch_tile(eng);
    if (BUSTER_UNLIKELY(eng->pragma_weak_count != 0u))
    {
        wf_apply_pragma_weak_cold(eng);
    }
    // Sections that attributes add (#5572): laid out first, so that aliases of a placed object take its new place.
    // These have the place of the micro-ops, which are all encoded by now. On the stack they reached a page that nothing else does.
    WfElfScratch* const scratch = (WfElfScratch*)eng->elf_scratch;
    WfExtraLayout* xl = NULL;
    if (BUSTER_UNLIKELY((eng->sec_obj_count | eng->init_fn_count) != 0u) && !eng->failed)
    {
        xl = wf_extra_layout_cold(eng, &scratch->extra) ? &scratch->extra : NULL;
    }
    bool ok = !eng->failed;
    if (ok)
    {
        const uint32_t prev_stg = wf_perf_push(eng, WF_STG_ELF_WRITE);
        eng->stats.total_text_bytes = eng->text_used;

        static const char tdata_rela_name[] = ".rela.tdata";

        // Materialize ELF symbol aliases (`__attribute__((weak, alias("target")))`) against final target symbol values/sizes.
        // An object with an STT_GNU_IFUNC symbol says ELFOSABI_GNU, as LLVM's does (#5572).
        uint8_t osabi = ELFOSABI_NONE;
        for (uint32_t ai = 0u; ai < eng->sym_alias_count; ai += 1u)
        {
            const WfSymAlias al = eng->sym_aliases[ai];
            osabi = al.is_ifunc != 0u ? (uint8_t)ELFOSABI_GNU : osabi;
            const uint32_t tsym = al.kind != BUSTER_WF_ALIAS_FUNC ? wf_object_alias_target_cold(eng, &al)
                                                                  : wf_find_alias_target_sym_cold(eng, al.target_id);
            if (tsym == 0u || tsym >= eng->sym_count || eng->syms[tsym].shndx == SHN_UNDEF)
            {
                if (BUSTER_UNLIKELY(al.is_ifunc != 0u))
                {
                    wf_fail_named_cold(eng, (const char*)wf_ident_ptr(eng, al.target_id), " (an ifunc resolver) is not defined in this unit");
                }
                else if (al.kind == BUSTER_WF_ALIAS_FUNC && eng->has_asm_renames &&
                         eng->ident_sym_idx[al.target_id] != 0u && eng->ident_asm_off[al.target_id] != 0u)
                {
                    wf_fail_ident_cold(eng, al.alias_id, " has the alias attribute, whose target is not defined in this unit under that name");
                }
                continue;
            }
            const WfObjSym ts = eng->syms[tsym];
            uint32_t asym = eng->ident_sym_idx[al.alias_id];
            if (asym != 0u && asym < eng->sym_count)
            {
                const bool was_local = (eng->syms[asym].bind == STB_LOCAL);
                const bool is_local = (al.bind == STB_LOCAL);
                if (was_local != is_local)
                {
                    if (is_local)
                    {
                        eng->local_sym_count += 1u;
                    }
                    else
                    {
                        eng->local_sym_count -= 1u;
                    }
                }
                eng->syms[asym].shndx = ts.shndx;
                eng->syms[asym].value = ts.value;
                eng->syms[asym].size = ts.size;
                eng->syms[asym].bind = al.bind;
                wf_sym_set_type(&eng->syms[asym], al.is_ifunc != 0u ? STT_GNU_IFUNC : wf_sym_type(&ts));
                eng->syms[asym].type |= BUSTER_WF_SYM_HAS_VALUE;
                if (wf_sym_vis(&eng->syms[asym]) == STV_DEFAULT && al.vis != STV_DEFAULT)
                {
                    wf_sym_set_vis(&eng->syms[asym], al.vis);
                }
            }
            else
            {
                asym = wf_add_sym_id(eng, al.alias_id, ts.shndx, ts.value, ts.size, al.bind,
                                     al.is_ifunc != 0u ? STT_GNU_IFUNC : wf_sym_type(&ts));
                eng->syms[asym].type |= BUSTER_WF_SYM_HAS_VALUE;
                if (al.vis != STV_DEFAULT && wf_sym_vis(&eng->syms[asym]) == STV_DEFAULT)
                {
                    wf_sym_set_vis(&eng->syms[asym], al.vis);
                }
                wf_set_ident_sym_idx(eng, al.alias_id, asym);
            }
        }
        if (BUSTER_UNLIKELY(eng->attr_weak_count != 0u))
        {
            wf_apply_attr_weak_cold(eng);
        }
        if (BUSTER_UNLIKELY(eng->has_asm_renames) && !eng->failed)
        {
            wf_join_asm_symbols_cold(eng); // behind aliases and weak marks so all bindings and definitions are final
        }
        if (BUSTER_UNLIKELY(eng->fn_align_count != 0u))
        {
            wf_check_fn_aligns_cold(eng, xl);
        }
        if (BUSTER_UNLIKELY(eng->null_tests != 0u))
        {
            wf_settle_null_tests(eng);
        }
        const bool has_extra_fns = xl != NULL && xl->fn_count != 0u;
        if (BUSTER_UNLIKELY(has_extra_fns))
        {
            if ((eng->outside_fns | eng->attr_weak_count | eng->pragma_weak_count) != 0u)
            {
                wf_outside_addresses_cold(eng);
            }
            if (eng->tls_reloc_count != 0u)
            {
                wf_append_tls_relocs_cold(eng);
            }
            wf_extra_finish_text_cold(eng, xl);
        }
        if (eng->reloc_count != 0u && eng->local_sym_count != 0u && eng->sym_count > 1u && eng->text_used >= 4u)
        {
            wf_fold_local_text_relocs(eng);
        }
        if (BUSTER_UNLIKELY(!has_extra_fns && (eng->outside_fns | eng->attr_weak_count | eng->pragma_weak_count) != 0u))
        {
            wf_outside_addresses_cold(eng);
        }
        if (BUSTER_UNLIKELY(!has_extra_fns && eng->tls_reloc_count != 0u))
        {
            wf_append_tls_relocs_cold(eng);
        }
        uint64_t* const left_out = scratch->left_out;
        const uint32_t left_out_count =
            wf_find_unnamed_symbols(eng, left_out, has_extra_fns ? xl->text_relocs : NULL, has_extra_fns ? xl->text_reloc_count : 0u);
        if (BUSTER_UNLIKELY(eng->sym_alias_count != 0u))
        {
            wf_eh_mark_aliases(eng);
        }
        WfEhLayout eh_layout;
        eh_layout.frame_off = 0u;
        eh_layout.frame_size = 0u;
        eh_layout.fdes = 0u;
        eh_layout.rela_off = 0u;
        eh_layout.rela_size = 0u;
        eh_layout.sh_frame = 0u;
        eh_layout.sh_rela = 0u;
        {
            uint32_t measured_size = 0u;
            uint32_t measured_fdes = 0u;
            // A unit that the checks above refused builds no output.
            ok = !eng->failed && wf_eh_frame_measure(eng, has_extra_fns ? xl : NULL, &measured_size, &measured_fdes);
            eh_layout.frame_size = measured_size;
            eh_layout.fdes = measured_fdes;
            if (BUSTER_UNLIKELY(has_extra_fns))
            {
                xl->text_fdes = measured_fdes >= xl->fn_count ? measured_fdes - xl->fn_count : 0u;
            }
        }

        // Sym 0 = NULL; Sym 1..4 = section symbols (.text, .rodata, .data, .bss).
        // Extra executable sections get their STT_SECTION symbols right after the user locals (#5792).
        // eng->syms[0] is reserved so valid sym_idx is always >= 1 (never colliding with ident_sym_idx == 0!).
        const uint32_t sym_end = eng->sym_count;
        const uint32_t nuser = (sym_end > 1u ? (sym_end - 1u) : 0u) - left_out_count;
        const uint32_t extra_sec_syms = has_extra_fns ? xl->text_sec_count : 0u;
        const uint32_t local_count = 5u + eng->local_sym_count + extra_sec_syms;
        const uint32_t total_syms = 5u + extra_sec_syms + nuser;
        if (BUSTER_UNLIKELY(extra_sec_syms != 0u))
        {
            wf_extra_assign_sec_syms_cold(eng, xl, 5u + eng->local_sym_count);
        }
        const uint32_t kept_drel = eng->data_reloc_count - (xl != NULL ? xl->moved_drel : 0u);
        const bool has_drel = kept_drel != 0u;
        const bool has_tdata = eng->tdata_used != 0u;
        const bool has_tbss = eng->tbss_used != 0u;
        uint32_t sh_count = BUSTER_WF_SH_COUNT;
        const uint32_t sh_drel = has_drel ? sh_count++ : 0u;
        const uint32_t sh_tdata = has_tdata ? sh_count++ : 0u;
        const uint32_t sh_tbss = has_tbss ? sh_count++ : 0u;
        if (eh_layout.fdes != 0u)
        {
            eh_layout.sh_frame = sh_count++;
            eh_layout.sh_rela = sh_count++;
        }
        const uint32_t ntrel = eng->init_other.reloc_count;
        const bool has_trel = ntrel != 0u;
        const uint32_t sh_trel = has_trel ? sh_count++ : 0u;
        const uint32_t sh_extra = sh_count;
        sh_count += xl != NULL ? xl->sh_count : 0u;

        const uint32_t text_off = 64u;
        const uint32_t rodata_off = wf_elf_rodata_offset(eng);
        const uint32_t data_off = wf_elf_data_offset(eng);
        const uint32_t tdata_off = wf_elf_tdata_offset(eng);
        const uint32_t rela_off = (tdata_off + eng->tdata_used + 7u) & ~7u;
        const uint32_t rela_size = eng->reloc_count * (uint32_t)sizeof(Elf64_Rela);
        const uint32_t data_rela_off = (rela_off + rela_size + 7u) & ~7u;
        const uint32_t data_rela_size = kept_drel * (uint32_t)sizeof(Elf64_Rela);
        const uint32_t tdata_rela_off = data_rela_off + data_rela_size;
        const uint32_t tdata_rela_size = ntrel * (uint32_t)sizeof(Elf64_Rela);
        eh_layout.frame_off = (tdata_rela_off + tdata_rela_size + 7u) & ~7u;
        const uint32_t eh_frame_slack = eh_layout.fdes != 0u ? BUSTER_WF_EH_FDE_SLACK : 0u;
        eh_layout.rela_off = (eh_layout.frame_off + eh_layout.frame_size + eh_frame_slack + 7u) & ~7u;
        eh_layout.rela_size = eh_layout.fdes * (uint32_t)sizeof(Elf64_Rela);
        const uint32_t extra_align = xl != NULL ? xl->max_align : 8u;
        const uint32_t extra_off = (eh_layout.rela_off + eh_layout.rela_size + extra_align - 1u) & ~(extra_align - 1u);
        const uint32_t extra_size = xl != NULL ? xl->region_size : 0u;
        const uint32_t symtab_off = (extra_off + extra_size + 7u) & ~7u;
        const uint32_t symtab_size = total_syms * (uint32_t)sizeof(Elf64_Sym);
        const uint32_t strtab_off = symtab_off + symtab_size;
        const uint32_t names_data = has_drel ? BUSTER_WF_ELF_NAMES_DREL : BUSTER_WF_ELF_NAMES_PLAIN;
        const uint32_t names_tls = has_tdata || has_tbss ? BUSTER_WF_ELF_NAMES_TLS : names_data;
        const uint32_t shstrtab_base_size = eh_layout.fdes != 0u ? BUSTER_WF_ELF_NAMES_ALL : names_tls;
        const uint32_t shstrtab_std_size = shstrtab_base_size + (has_trel ? (uint32_t)sizeof(tdata_rela_name) : 0u);
        const uint32_t shstrtab_size = shstrtab_std_size + (xl != NULL ? xl->names_size : 0u);
        const uint32_t comment_size = 17u;
        const uint32_t tail_reserve = shstrtab_size + comment_size + 8u + sh_count * (uint32_t)sizeof(Elf64_Shdr);

        if (wf_elf_is_small(eng))
        {
            const uint64_t need = (uint64_t)strtab_off + 1u + tail_reserve + wf_symbol_names_bytes(eng);
            if (need > eng->elf_out_cap)
            {
                wf_elf_grow_cold(eng, need, true);
            }
        }
        ok = ok && strtab_off + 1u + tail_reserve <= eng->elf_out_cap;
        const bool mapped = eng->elf_map != NULL;
        const bool direct_rodata = wf_elf_section_direct(eng, mapped, eng->rodata_used);
        const bool direct_tdata = wf_elf_section_direct(eng, mapped, eng->tdata_used);
        if (ok && mapped && (strtab_off + 1u > eng->elf_map_file_size || strtab_off + 1u > eng->elf_map_pop_end))
        {
            ok = wf_elf_map_ensure_cold(eng, strtab_off + 1u, 4096u);
        }
        if (ok)
        {
            uint8_t* const out = eng->elf_out;
            const __m512i zeros = _mm512_setzero_si512();
            _mm512_storeu_si512((void*)out, _mm512_load_si512((const void*)&wf_elf_parts.header));
            Elf64_Ehdr* const eh = (Elf64_Ehdr*)out;
            eh->e_ident[EI_OSABI] = osabi;
            eh->e_shnum = (uint16_t)sh_count;

            if (BUSTER_UNLIKELY(xl != NULL))
            {
                wf_extra_stage_and_compact_cold(eng, xl, out, extra_off);
            }
            if (eng->text_used != 0u && eng->text != out + text_off)
            {
                memcpy(out + text_off, eng->text, eng->text_used);
            }
            if (BUSTER_UNLIKELY(has_extra_fns && eng->text_used != 0u))
            {
                for (uint32_t fi = 0u; fi < xl->fn_count; fi += 1u)
                {
                    const WfExtraFn* const f = &xl->fns[fi];
                    if (f->src_off < eng->text_used)
                    {
                        const uint32_t n = f->src_off + f->size <= eng->text_used ? f->size : eng->text_used - f->src_off;
                        memset(out + text_off + f->src_off, 0xCC, n);
                    }
                }
            }
            wf_elf_zeros(out, text_off + eng->text_used, rodata_off);
            if (eng->rodata_used != 0u && !direct_rodata)
            {
                memcpy(out + rodata_off, eng->rodata, eng->rodata_used);
            }
            wf_elf_zeros(out, rodata_off + eng->rodata_used, data_off);
            eng->elf_data_off = (!mapped && eng->elf_direct_data && eng->data_used >= BUSTER_WF_DIRECT_SECTION_MIN) ? data_off : 0u;
            if (eng->elf_data_off == 0u && eng->data_used != 0u)
            {
                memcpy(out + data_off, eng->data_sec, eng->data_used);
            }
            wf_elf_zeros(out, data_off + eng->data_used, tdata_off);
            if (eng->tdata_used != 0u && !direct_tdata)
            {
                memcpy(out + tdata_off, eng->tdata, eng->tdata_used);
            }
            wf_elf_zeros(out, tdata_off + eng->tdata_used, rela_off);
            if (eh_layout.fdes != 0u)
            {
                const uint32_t text_fdes = has_extra_fns ? xl->text_fdes : eh_layout.fdes;
                ok = wf_eh_frame_write(eng, has_extra_fns ? xl : NULL, out + eh_layout.frame_off, (Elf64_Rela*)(out + eh_layout.rela_off),
                                       eh_layout.frame_size, eh_layout.fdes, text_fdes);
                // Zeros up to the relocations, which are there already: BUSTER_WF_EH_FDE_SLACK bytes and at most 7 more.
                _Static_assert(BUSTER_WF_EH_FDE_SLACK == 64u, "a vector");
                _mm512_storeu_si512((void*)(out + eh_layout.frame_off + eh_layout.frame_size), zeros);
                _mm_storel_epi64((__m128i*)(void*)(out + eh_layout.rela_off - 8u), _mm_setzero_si128());
            }

            // Single-pass .symtab scatter + compact .strtab emission + remap population (all STB_LOCAL precede STB_GLOBAL!).
            uint32_t* const remap = eng->sym_remap;
            Elf64_Sym* const esyms = (Elf64_Sym*)(out + symtab_off);
            uint8_t* const strtab_dst = out + strtab_off;
            const uint32_t strtab_max = eng->elf_out_cap - strtab_off - tail_reserve;
            _mm512_storeu_si512((void*)esyms, _mm512_cvtepu8_epi16(_mm256_loadu_si256((const __m256i*)(const void*)wf_elf_parts.first_syms[0])));
            _mm512_storeu_si512((void*)((uint8_t*)esyms + 64u), _mm512_cvtepu8_epi16(_mm256_loadu_si256((const __m256i*)(const void*)wf_elf_parts.first_syms[1])));
            strtab_dst[0] = 0;
            uint32_t strtab_w = 1u;
            remap[0] = 0u;
            uint32_t lpos = 5u;
            uint32_t gpos = local_count;
            uint32_t map_lim = UINT32_MAX;
            if (mapped)
            {
                map_lim = eng->elf_map_pop_end < eng->elf_map_file_size ? eng->elf_map_pop_end : eng->elf_map_file_size;
            }
            // Prefetch both ends of a name. Even a short source slice can cross a cache line.
            for (uint32_t i = 1u; i < sym_end; i += 1u)
            {
                if (BUSTER_LIKELY(i + 24u < sym_end))
                {
                    const uint32_t pnoff = eng->syms[i + 24u].name_off;
                    if (BUSTER_LIKELY((pnoff & BUSTER_WF_IDENT_SRC_BIT) != 0u))
                    {
                        const uint32_t pid = pnoff & ~BUSTER_WF_IDENT_SRC_BIT;
                        const uint8_t* const name = wf_ident_ptr(eng, pid);
                        const uint32_t len = eng->ident_str_len[pid];
                        __builtin_prefetch(name, 0, 3);
                        __builtin_prefetch(name + (len != 0u ? len - 1u : 0u), 0, 3);
                    }
                }
                const WfObjSym* const s = eng->syms + i;
                if (BUSTER_UNLIKELY(left_out_count != 0u && ((left_out[i / 64u] >> (i % 64u)) & 1u) != 0u))
                {
                    remap[i] = 0u;
                    continue;
                }
                const uint32_t dst_idx = (s->bind == STB_LOCAL) ? lpos++ : gpos++;
                remap[i] = dst_idx;
                uint32_t st_name = 0u;
                const uint32_t noff = s->name_off;
                if (noff != 0u)
                {
                    const uint8_t* nm = NULL;
                    uint32_t sl = 0u;
                    if (BUSTER_LIKELY((noff & BUSTER_WF_IDENT_SRC_BIT) != 0u))
                    {
                        const uint32_t id = noff & ~BUSTER_WF_IDENT_SRC_BIT;
                        nm = wf_ident_ptr(eng, id);
                        sl = (uint32_t)eng->ident_str_len[id];
                    }
                    else if (noff < eng->str_pool_used || noff >= eng->asm_str_top)
                    {
                        nm = eng->str_pool + noff;
                        sl = (uint32_t)strlen((const char*)nm);
                    }
                    if (nm != NULL)
                    {
                        const uint32_t nl = sl + 1u;
                        if (BUSTER_LIKELY(strtab_w + nl <= strtab_max))
                        {
                            // A short name is stored as a vector, the zero behind it included; what stands behind that comes later.
                            if (BUSTER_UNLIKELY(strtab_off + strtab_w + nl + 64u > map_lim))
                            {
                                if (!wf_elf_map_ensure_cold(eng, strtab_off + strtab_w + nl + 64u, 32768u))
                                {
                                    ok = false;
                                    break;
                                }
                                map_lim = eng->elf_map_pop_end < eng->elf_map_file_size ? eng->elf_map_pop_end : eng->elf_map_file_size;
                            }
                            st_name = strtab_w;
                            if (BUSTER_LIKELY(sl < 64u))
                            {
                                _mm512_storeu_si512((void*)(strtab_dst + strtab_w), _mm512_maskz_loadu_epi8(_cvtu64_mask64(_bzhi_u64(~UINT64_C(0), sl)), nm));
                            }
                            else
                            {
                                memcpy(strtab_dst + strtab_w, nm, sl);
                                strtab_dst[strtab_w + sl] = 0;
                            }
                            strtab_w += nl;
                        }
                        else
                        {
                            ok = false;
                            break;
                        }
                    }
                }
                uint16_t esh = s->shndx;
                if (BUSTER_UNLIKELY(esh >= BUSTER_WF_SH_TDATA))
                {
                    esh = (esh == BUSTER_WF_SH_TDATA) ? (uint16_t)sh_tdata : (uint16_t)sh_tbss;
                }
                esyms[dst_idx] = (Elf64_Sym){
                    .st_name = st_name,
                    .st_info = ELF64_ST_INFO(s->bind, wf_sym_type(s)),
                    .st_other = wf_sym_vis(s),
                    .st_shndx = esh,
                    .st_value = s->value,
                    .st_size = s->size,
                };
            }

            if (ok)
            {
                const uint32_t strtab_size = strtab_w;
                const uint32_t shstrtab_off = strtab_off + strtab_size;
                const uint32_t comment_off = shstrtab_off + shstrtab_size;
                const uint32_t shdr_off = (comment_off + comment_size + 7u) & ~7u;
                const uint32_t total_size = shdr_off + sh_count * (uint32_t)sizeof(Elf64_Shdr);
                if (BUSTER_UNLIKELY(total_size > map_lim))
                {
                    ok = wf_elf_map_ensure_cold(eng, total_size, 4096u);
                }
                if (ok)
                {
                    eh->e_shoff = shdr_off;

                    wf_write_relas(eng, eng->relocs, eng->reloc_count, (Elf64_Rela*)(out + rela_off));
                    if (has_drel && (xl == NULL || xl->moved_drel == 0u))
                    {
                        wf_write_relas(eng, eng->data_relocs, eng->data_reloc_count, (Elf64_Rela*)(out + data_rela_off));
                    }
                    if (BUSTER_UNLIKELY(has_trel))
                    {
                        wf_write_relas(eng, eng->init_other.relocs, ntrel, (Elf64_Rela*)(out + tdata_rela_off));
                    }

                    // The headers behind the names and the comment cover what these vectors have too much.
                    for (uint32_t i = 0u; i < sizeof(wf_elf_parts.names); i += 64u)
                    {
                        _mm512_storeu_si512((void*)(out + shstrtab_off + i), _mm512_loadu_si512((const void*)(wf_elf_parts.names + i)));
                    }
                    if (BUSTER_UNLIKELY(has_trel))
                    {
                        memcpy(out + shstrtab_off + shstrtab_base_size, tdata_rela_name, sizeof(tdata_rela_name));
                    }
                    _mm256_storeu_si256((__m256i*)(void*)(out + comment_off), _mm256_loadu_si256((const __m256i*)(const void*)wf_elf_parts.comment));

                    Elf64_Shdr* const sh = (Elf64_Shdr*)(out + shdr_off);
                    _mm512_storeu_si512((void*)sh, zeros);
                    wf_elf_section(sh + BUSTER_WF_SH_TEXT, BUSTER_WF_SH_TEXT, text_off, eng->text_used)->sh_addralign = wf_sec_align(eng->text_align);
                    wf_elf_section(sh + BUSTER_WF_SH_RODATA, BUSTER_WF_SH_RODATA, rodata_off, eng->rodata_used)->sh_addralign = wf_sec_align(eng->rodata_align);
                    wf_elf_section(sh + BUSTER_WF_SH_DATA, BUSTER_WF_SH_DATA, data_off, eng->data_used)->sh_addralign = wf_sec_align(eng->data_align);
                    wf_elf_section(sh + BUSTER_WF_SH_BSS, BUSTER_WF_SH_BSS, data_off + eng->data_used, eng->bss_used)->sh_addralign = wf_sec_align(eng->bss_align);
                    wf_elf_section(sh + BUSTER_WF_SH_RELA, BUSTER_WF_SH_RELA, rela_off, rela_size);
                    wf_elf_section(sh + BUSTER_WF_SH_SYMTAB, BUSTER_WF_SH_SYMTAB, symtab_off, symtab_size)->sh_info = local_count;
                    wf_elf_section(sh + BUSTER_WF_SH_STRTAB, BUSTER_WF_SH_STRTAB, strtab_off, strtab_size);
                    wf_elf_section(sh + BUSTER_WF_SH_SHSTRTAB, BUSTER_WF_SH_SHSTRTAB, shstrtab_off, shstrtab_size);
                    wf_elf_section(sh + BUSTER_WF_SH_COMMENT, BUSTER_WF_SH_COMMENT, comment_off, comment_size);
                    wf_elf_section(sh + BUSTER_WF_SH_GNUSTACK, BUSTER_WF_SH_GNUSTACK, shdr_off, 0u);
                    if (has_drel)
                    {
                        wf_elf_section(sh + sh_drel, WF_ELF_DREL, data_rela_off, data_rela_size);
                    }
                    if (has_tdata)
                    {
                        Elf64_Shdr* const tdata = wf_elf_section(sh + sh_tdata, WF_ELF_TDATA, tdata_off, eng->tdata_used);
                        tdata->sh_flags = SHF_WRITE | SHF_ALLOC | SHF_TLS;
                        tdata->sh_addralign = wf_sec_align(eng->tdata_align);
                    }
                    if (has_tbss)
                    {
                        Elf64_Shdr* const tbss = wf_elf_section(sh + sh_tbss, WF_ELF_TBSS, tdata_off + eng->tdata_used, eng->tbss_used);
                        tbss->sh_flags = SHF_WRITE | SHF_ALLOC | SHF_TLS;
                        tbss->sh_addralign = wf_sec_align(eng->tbss_align);
                    }
                    if (eh_layout.fdes != 0u)
                    {
                        wf_elf_section(sh + eh_layout.sh_frame, WF_ELF_EH_FRAME, eh_layout.frame_off, eh_layout.frame_size)->sh_type = SHT_X86_64_UNWIND;
                        wf_elf_section(sh + eh_layout.sh_rela, WF_ELF_EH_RELA, eh_layout.rela_off, eh_layout.rela_size)->sh_info = eh_layout.sh_frame;
                    }
                    if (BUSTER_UNLIKELY(has_trel))
                    {
                        Elf64_Shdr* const trel = wf_elf_section(sh + sh_trel, WF_ELF_TREL, tdata_rela_off, tdata_rela_size);
                        trel->sh_name = shstrtab_base_size;
                        trel->sh_info = sh_tdata;
                    }
                    if (BUSTER_UNLIKELY(xl != NULL))
                    {
                        if (extra_off > eh_layout.rela_off + eh_layout.rela_size)
                        {
                            memset(out + eh_layout.rela_off + eh_layout.rela_size, 0, extra_off - (eh_layout.rela_off + eh_layout.rela_size));
                        }
                        wf_extra_write_cold(eng, xl, out, extra_off, out + shstrtab_off + shstrtab_std_size, shstrtab_std_size, sh, sh_extra,
                                            (Elf64_Sym*)(out + symtab_off));
                        if (xl->moved_drel != 0u)
                        {
                            wf_extra_write_drel_cold(eng, xl, out, extra_off, (Elf64_Rela*)(out + data_rela_off));
                        }
                    }

                    eng->elf_out_size = total_size;
                    if (mapped)
                    {
                        if (total_size != eng->elf_map_file_size || eng->elf_map_oversized)
                        {
                            if (ftruncate(eng->elf_map_fd, (off_t)total_size) == 0)
                            {
                                eng->elf_map_file_size = total_size;
                                eng->elf_map_oversized = false;
                            }
                            else
                            {
                                ok = false;
                            }
                        }
                        else if (futimens(eng->elf_map_fd, NULL) != 0)
                        {
                            // Stores through a shared tmpfs mapping leave st_mtime alone, and with the size unchanged
                            // make, ninja and buster-ld --daemon would take the rewritten object for the old one (#5399).
                            ok = false;
                        }
                        eng->elf_map_built = ok;
                    }
                }
            }
        }
        if (!ok && !eng->failed)
        {
            wf_fail_cold(eng, eng->elf_map != NULL ? "elf output map write failed" : "elf output buffer overflow");
        }
        wf_perf_pop(eng, prev_stg);
    }
    if (BUSTER_UNLIKELY(xl != NULL))
    {
        wf_extra_free_cold(xl);
    }
    return ok && !eng->failed;
}
