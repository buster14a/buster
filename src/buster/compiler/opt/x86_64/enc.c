// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Wavefront optimizing path K-Enc: x86-64 encoder and branch relaxation for WfOptPhysMop (#5829, #5520 M2).
// compiler/opt/x86_64/enc.h has the operand rules and the contract.
//
// Layout:
//   1. Forms: one row an instruction shape (BUSTER_WF_ENC_FORM_LIST), the tables made from it, and the op -> form map.
//   2. wf_opt_enc_lanes: 64 ops at a time, each op's form and its bytes at fixed places of a 16-byte lane, with a mask
//      of the bytes that are there. Every branch is encoded short.
//   3. wf_opt_enc_vectors: the vector instructions of a job that has some (compiler/opt/x86_64/mop_vec.h), into the same
//      lanes. The ops before it see NOPs there, and a job without them runs none of it.
//   4. wf_opt_enc_relax: from all-short, widen the branches that don't reach until none is left.
//   5. wf_opt_enc_pack: put the long forms into the lanes and compress them into text.
//   6. wf_opt_enc_job: the entry point, with labels' and relocations' final offsets.
//
// An op's lane, before compression:
//   byte 0      1          2          3        4       5      6    7  8..11              12..15
//        66/F2/F3  REX / C4   0F / VEX1  VEX2     opcode  ModRM  SIB  -  disp, or the imm   imm beside a disp
//        62        EVEX1      EVEX2      EVEX3    of an EVEX instruction. A two-byte VEX prefix has bytes 2 and 3 alone.
// Bytes 0..6 are kept as columns of 64 ops until the pack; bytes 8..15 are the op's own disp and imm32.
#pragma once

#include <buster/base.h>
#include <buster/compiler/opt/state.h>
#include <buster/compiler/opt/x86_64/enc.h>
#include <buster/isa.h>

// ---------------------------------------------------------------------------
// 1. Forms
// ---------------------------------------------------------------------------

// Column A: mandatory prefix, opcode map, REX.W and the condition.
enum WfOptEncA
{
    WF_EA_66 = 1,
    WF_EA_F3 = 2,
    WF_EA_F2 = 3,
    WF_EA_0F = 0x04,
    WF_EA_VEX = 0x08,  // three-byte VEX, map 0F38
    WF_EA_0F3A = 0x0C, // legacy 0F 3A escape (WF_EA_0F | WF_EA_VEX)
    WF_EA_W = 0x10,    // REX.W
    WF_EA_W8 = 0x20,   // REX.W when the op's width is 8
    WF_EA_CC = 0x40,   // opcode |= condition
    WF_EA_FP = 0x80,   // F3 or F2 by the op's width: 4 (ss) or 8 (sd)
};

// Column S: which of an op's registers go to ModRM.reg (R), to ModRM.rm or the base (M) and to VEX.vvvv (V), and the
// classes ModRM.reg and a register ModRM.rm must have. The index follows the base: src1 after src0, idx after src1.
enum WfOptEncS
{
    WF_ES_R_D = 0x01,
    WF_ES_R_S0 = 0x02,
    WF_ES_R_X = 0x03,
    WF_ES_M_D = 0x04,
    WF_ES_M_S0 = 0x08,
    WF_ES_M_S1 = 0x0C,
    WF_ES_V_D = 0x10,
    WF_ES_V_S0 = 0x20,
    WF_ES_V_S1 = 0x30,
    WF_ES_XREG = 0x40, // ModRM.reg is an xmm register
    WF_ES_XRM = 0x80,  // a register ModRM.rm is an xmm register
    WF_ES_XX = WF_ES_XREG | WF_ES_XRM,
};

// Column D: the immediate and the operands an op may have.
enum WfOptEncD
{
    WF_ED_IB = 1,
    WF_ED_IW = 2,
    WF_ED_ID = 3,
    WF_ED_IQ = 4,
    WF_ED_TIED = 0x08,  // dst_reg must be src0_reg
    WF_ED_MEM = 0x10,   // needs a memory operand
    WF_ED_NOMEM = 0x20, // takes no memory operand
    WF_ED_COPY = 0x40,  // nothing to do when both registers are the same
    WF_ED_IMM8 = 0x80,  // opcode | 2 with a one-byte immediate when it fits
};

// Column F: ModRM and byte registers. Without a ModRM, a register is added to the opcode.
enum WfOptEncF
{
    WF_EF_RM = 0x01,   // has a ModRM
    WF_EF_BREG = 0x02, // ModRM.reg is a byte register: sil and dil need a REX
    WF_EF_BRM = 0x04,  // the same for a register ModRM.rm
    WF_EF_1 = 1 << 3,  // ModRM.reg as an opcode extension
    WF_EF_2 = 2 << 3,
    WF_EF_3 = 3 << 3,
    WF_EF_4 = 4 << 3,
    WF_EF_5 = 5 << 3,
    WF_EF_6 = 6 << 3,
    WF_EF_7 = 7 << 3,
    WF_EF_ACC = 0x40, // has a short form for al/ax/eax/rax and an immediate that doesn't fit one byte
};

#define BUSTER_WF_ENC_FORM_LIST(X) \
    X(NONE, 0, 0x00, 0, 0, 0) \
    X(RAW, 0, 0x00, 0, WF_ED_NOMEM, 0) \
    /* moves between registers, by class: gpr <- gpr, xmm <- xmm, xmm <- gpr, gpr <- xmm */ \
    X(MOV, WF_EA_W8, 0x8B, WF_ES_R_D | WF_ES_M_S0, WF_ED_COPY | WF_ED_NOMEM, WF_EF_RM) \
    X(MOVAPS, WF_EA_0F, 0x28, WF_ES_R_D | WF_ES_M_S0 | WF_ES_XX, WF_ED_COPY | WF_ED_NOMEM, WF_EF_RM) \
    X(MOVD_XG, WF_EA_66 | WF_EA_0F | WF_EA_W8, 0x6E, WF_ES_R_D | WF_ES_M_S0 | WF_ES_XREG, WF_ED_NOMEM, WF_EF_RM) \
    X(MOVD_GX, WF_EA_66 | WF_EA_0F | WF_EA_W8, 0x7E, WF_ES_R_S0 | WF_ES_M_D | WF_ES_XREG, WF_ED_NOMEM, WF_EF_RM) \
    /* constants: by the width, below 8 and 8 */ \
    X(MOVI, 0, 0xB8, WF_ES_M_D, WF_ED_ID | WF_ED_NOMEM, 0) \
    X(MOVI_SX, WF_EA_W, 0xC7, WF_ES_M_D, WF_ED_ID | WF_ED_NOMEM, WF_EF_RM) \
    X(MOVI_64, WF_EA_W, 0xB8, WF_ES_M_D, WF_ED_IQ | WF_ED_NOMEM, 0) \
    X(LEA, WF_EA_W8, 0x8D, WF_ES_R_D | WF_ES_M_S0, WF_ED_MEM, WF_EF_RM) \
    X(XCHG, WF_EA_W, 0x87, WF_ES_R_D | WF_ES_M_S0, WF_ED_NOMEM, WF_EF_RM) \
    /* loads and stores: 1 byte, 2 bytes, 4 or 8, ss or sd, 16 */ \
    X(LD8, WF_EA_0F, 0xB6, WF_ES_R_D | WF_ES_M_S0, WF_ED_MEM, WF_EF_RM) \
    X(LD16, WF_EA_0F, 0xB7, WF_ES_R_D | WF_ES_M_S0, WF_ED_MEM, WF_EF_RM) \
    X(LD, WF_EA_W8, 0x8B, WF_ES_R_D | WF_ES_M_S0, WF_ED_MEM, WF_EF_RM) \
    X(LDFP, WF_EA_FP | WF_EA_0F, 0x10, WF_ES_R_D | WF_ES_M_S0 | WF_ES_XREG, WF_ED_MEM, WF_EF_RM) \
    X(LDUPS, WF_EA_0F, 0x10, WF_ES_R_D | WF_ES_M_S0 | WF_ES_XREG, WF_ED_MEM, WF_EF_RM) \
    X(ST8, 0, 0x88, WF_ES_R_X | WF_ES_M_S0, WF_ED_MEM, WF_EF_RM | WF_EF_BREG) \
    X(ST16, WF_EA_66, 0x89, WF_ES_R_X | WF_ES_M_S0, WF_ED_MEM, WF_EF_RM) \
    X(ST, WF_EA_W8, 0x89, WF_ES_R_X | WF_ES_M_S0, WF_ED_MEM, WF_EF_RM) \
    X(STFP, WF_EA_FP | WF_EA_0F, 0x11, WF_ES_R_X | WF_ES_M_S0 | WF_ES_XREG, WF_ED_MEM, WF_EF_RM) \
    X(STUPS, WF_EA_0F, 0x11, WF_ES_R_X | WF_ES_M_S0 | WF_ES_XREG, WF_ED_MEM, WF_EF_RM) \
    X(STI8, 0, 0xC6, WF_ES_M_S0, WF_ED_IB | WF_ED_MEM, WF_EF_RM) \
    X(STI16, WF_EA_66, 0xC7, WF_ES_M_S0, WF_ED_IW | WF_ED_MEM, WF_EF_RM) \
    X(STI, WF_EA_W8, 0xC7, WF_ES_M_S0, WF_ED_ID | WF_ED_MEM, WF_EF_RM) \
    /* ALU: register or memory source, then immediate */ \
    X(ADD, WF_EA_W8, 0x03, WF_ES_R_D | WF_ES_M_S1, WF_ED_TIED, WF_EF_RM) \
    X(OR, WF_EA_W8, 0x0B, WF_ES_R_D | WF_ES_M_S1, WF_ED_TIED, WF_EF_RM) \
    X(ADC, WF_EA_W8, 0x13, WF_ES_R_D | WF_ES_M_S1, WF_ED_TIED, WF_EF_RM) \
    X(SBB, WF_EA_W8, 0x1B, WF_ES_R_D | WF_ES_M_S1, WF_ED_TIED, WF_EF_RM) \
    X(AND, WF_EA_W8, 0x23, WF_ES_R_D | WF_ES_M_S1, WF_ED_TIED, WF_EF_RM) \
    X(SUB, WF_EA_W8, 0x2B, WF_ES_R_D | WF_ES_M_S1, WF_ED_TIED, WF_EF_RM) \
    X(XOR, WF_EA_W8, 0x33, WF_ES_R_D | WF_ES_M_S1, WF_ED_TIED, WF_EF_RM) \
    X(ADDI, WF_EA_W8, 0x81, WF_ES_M_D, WF_ED_ID | WF_ED_IMM8 | WF_ED_TIED | WF_ED_NOMEM, WF_EF_RM | WF_EF_ACC) \
    X(ORI, WF_EA_W8, 0x81, WF_ES_M_D, WF_ED_ID | WF_ED_IMM8 | WF_ED_TIED | WF_ED_NOMEM, WF_EF_RM | WF_EF_1 | WF_EF_ACC) \
    X(ADCI, WF_EA_W8, 0x81, WF_ES_M_D, WF_ED_ID | WF_ED_IMM8 | WF_ED_TIED | WF_ED_NOMEM, WF_EF_RM | WF_EF_2 | WF_EF_ACC) \
    X(SBBI, WF_EA_W8, 0x81, WF_ES_M_D, WF_ED_ID | WF_ED_IMM8 | WF_ED_TIED | WF_ED_NOMEM, WF_EF_RM | WF_EF_3 | WF_EF_ACC) \
    X(ANDI, WF_EA_W8, 0x81, WF_ES_M_D, WF_ED_ID | WF_ED_IMM8 | WF_ED_TIED | WF_ED_NOMEM, WF_EF_RM | WF_EF_4 | WF_EF_ACC) \
    X(SUBI, WF_EA_W8, 0x81, WF_ES_M_D, WF_ED_ID | WF_ED_IMM8 | WF_ED_TIED | WF_ED_NOMEM, WF_EF_RM | WF_EF_5 | WF_EF_ACC) \
    X(XORI, WF_EA_W8, 0x81, WF_ES_M_D, WF_ED_ID | WF_ED_IMM8 | WF_ED_TIED | WF_ED_NOMEM, WF_EF_RM | WF_EF_6 | WF_EF_ACC) \
    X(IMUL, WF_EA_0F | WF_EA_W8, 0xAF, WF_ES_R_D | WF_ES_M_S1, WF_ED_TIED, WF_EF_RM) \
    X(IMULI, WF_EA_W8, 0x69, WF_ES_R_D | WF_ES_M_S0, WF_ED_ID | WF_ED_IMM8 | WF_ED_NOMEM, WF_EF_RM) \
    /* compares: 1 byte, 2 bytes, 4 or 8 */ \
    X(CMP8, 0, 0x3A, WF_ES_R_S0 | WF_ES_M_S1, 0, WF_EF_RM | WF_EF_BREG | WF_EF_BRM) \
    X(CMP16, WF_EA_66, 0x3B, WF_ES_R_S0 | WF_ES_M_S1, 0, WF_EF_RM) \
    X(CMP, WF_EA_W8, 0x3B, WF_ES_R_S0 | WF_ES_M_S1, 0, WF_EF_RM) \
    X(CMPI8, 0, 0x80, WF_ES_M_S0, WF_ED_IB, WF_EF_RM | WF_EF_7 | WF_EF_BRM | WF_EF_ACC) \
    X(CMPI16, WF_EA_66, 0x81, WF_ES_M_S0, WF_ED_IW | WF_ED_IMM8, WF_EF_RM | WF_EF_7 | WF_EF_ACC) \
    X(CMPI, WF_EA_W8, 0x81, WF_ES_M_S0, WF_ED_ID | WF_ED_IMM8, WF_EF_RM | WF_EF_7 | WF_EF_ACC) \
    X(TEST8, 0, 0x84, WF_ES_R_S0 | WF_ES_M_S1, 0, WF_EF_RM | WF_EF_BREG | WF_EF_BRM) \
    X(TEST16, WF_EA_66, 0x85, WF_ES_R_S0 | WF_ES_M_S1, 0, WF_EF_RM) \
    X(TEST, WF_EA_W8, 0x85, WF_ES_R_S0 | WF_ES_M_S1, 0, WF_EF_RM) \
    X(TESTI8, 0, 0xF6, WF_ES_M_S0, WF_ED_IB, WF_EF_RM | WF_EF_BRM | WF_EF_ACC) \
    X(TESTI16, WF_EA_66, 0xF7, WF_ES_M_S0, WF_ED_IW, WF_EF_RM | WF_EF_ACC) \
    X(TESTI, WF_EA_W8, 0xF7, WF_ES_M_S0, WF_ED_ID, WF_EF_RM | WF_EF_ACC) \
    /* ALU on memory: register source, then immediate */ \
    X(MADD, WF_EA_W8, 0x01, WF_ES_R_X | WF_ES_M_S0, WF_ED_MEM, WF_EF_RM) \
    X(MADDI, WF_EA_W8, 0x81, WF_ES_M_S0, WF_ED_ID | WF_ED_IMM8 | WF_ED_MEM, WF_EF_RM) \
    X(MSUB, WF_EA_W8, 0x29, WF_ES_R_X | WF_ES_M_S0, WF_ED_MEM, WF_EF_RM) \
    X(MSUBI, WF_EA_W8, 0x81, WF_ES_M_S0, WF_ED_ID | WF_ED_IMM8 | WF_ED_MEM, WF_EF_RM | WF_EF_5) \
    X(MAND, WF_EA_W8, 0x21, WF_ES_R_X | WF_ES_M_S0, WF_ED_MEM, WF_EF_RM) \
    X(MANDI, WF_EA_W8, 0x81, WF_ES_M_S0, WF_ED_ID | WF_ED_IMM8 | WF_ED_MEM, WF_EF_RM | WF_EF_4) \
    X(MOR, WF_EA_W8, 0x09, WF_ES_R_X | WF_ES_M_S0, WF_ED_MEM, WF_EF_RM) \
    X(MORI, WF_EA_W8, 0x81, WF_ES_M_S0, WF_ED_ID | WF_ED_IMM8 | WF_ED_MEM, WF_EF_RM | WF_EF_1) \
    X(MXOR, WF_EA_W8, 0x31, WF_ES_R_X | WF_ES_M_S0, WF_ED_MEM, WF_EF_RM) \
    X(MXORI, WF_EA_W8, 0x81, WF_ES_M_S0, WF_ED_ID | WF_ED_IMM8 | WF_ED_MEM, WF_EF_RM | WF_EF_6) \
    /* BMI1 and BMI2 */ \
    X(SHLX, WF_EA_66 | WF_EA_VEX | WF_EA_W8, 0xF7, WF_ES_R_D | WF_ES_M_S0 | WF_ES_V_S1, WF_ED_NOMEM, WF_EF_RM) \
    X(SHRX, WF_EA_F2 | WF_EA_VEX | WF_EA_W8, 0xF7, WF_ES_R_D | WF_ES_M_S0 | WF_ES_V_S1, WF_ED_NOMEM, WF_EF_RM) \
    X(SARX, WF_EA_F3 | WF_EA_VEX | WF_EA_W8, 0xF7, WF_ES_R_D | WF_ES_M_S0 | WF_ES_V_S1, WF_ED_NOMEM, WF_EF_RM) \
    X(ANDN, WF_EA_VEX | WF_EA_W8, 0xF2, WF_ES_R_D | WF_ES_M_S1 | WF_ES_V_S0, WF_ED_NOMEM, WF_EF_RM) \
    X(BLSR, WF_EA_VEX | WF_EA_W8, 0xF3, WF_ES_M_S0 | WF_ES_V_D, WF_ED_NOMEM, WF_EF_RM | WF_EF_1) \
    X(BLSI, WF_EA_VEX | WF_EA_W8, 0xF3, WF_ES_M_S0 | WF_ES_V_D, WF_ED_NOMEM, WF_EF_RM | WF_EF_3) \
    /* shifts by an immediate (right shifts: 1 byte, 2 bytes, 4 or 8) and by cl */ \
    X(SHLI, WF_EA_W8, 0xC1, WF_ES_M_D, WF_ED_IB | WF_ED_TIED | WF_ED_NOMEM, WF_EF_RM | WF_EF_4) \
    X(SHRI8, 0, 0xC0, WF_ES_M_D, WF_ED_IB | WF_ED_TIED | WF_ED_NOMEM, WF_EF_RM | WF_EF_5 | WF_EF_BRM) \
    X(SHRI16, WF_EA_66, 0xC1, WF_ES_M_D, WF_ED_IB | WF_ED_TIED | WF_ED_NOMEM, WF_EF_RM | WF_EF_5) \
    X(SHRI, WF_EA_W8, 0xC1, WF_ES_M_D, WF_ED_IB | WF_ED_TIED | WF_ED_NOMEM, WF_EF_RM | WF_EF_5) \
    X(SARI8, 0, 0xC0, WF_ES_M_D, WF_ED_IB | WF_ED_TIED | WF_ED_NOMEM, WF_EF_RM | WF_EF_7 | WF_EF_BRM) \
    X(SARI16, WF_EA_66, 0xC1, WF_ES_M_D, WF_ED_IB | WF_ED_TIED | WF_ED_NOMEM, WF_EF_RM | WF_EF_7) \
    X(SARI, WF_EA_W8, 0xC1, WF_ES_M_D, WF_ED_IB | WF_ED_TIED | WF_ED_NOMEM, WF_EF_RM | WF_EF_7) \
    X(SHLCL, WF_EA_W8, 0xD3, WF_ES_M_D, WF_ED_TIED | WF_ED_NOMEM, WF_EF_RM | WF_EF_4) \
    X(SHRCL, WF_EA_W8, 0xD3, WF_ES_M_D, WF_ED_TIED | WF_ED_NOMEM, WF_EF_RM | WF_EF_5) \
    X(SARCL, WF_EA_W8, 0xD3, WF_ES_M_D, WF_ED_TIED | WF_ED_NOMEM, WF_EF_RM | WF_EF_7) \
    X(NEG, WF_EA_W8, 0xF7, WF_ES_M_D, WF_ED_TIED | WF_ED_NOMEM, WF_EF_RM | WF_EF_3) \
    X(NOT, WF_EA_W8, 0xF7, WF_ES_M_D, WF_ED_TIED | WF_ED_NOMEM, WF_EF_RM | WF_EF_2) \
    X(MUL, WF_EA_W8, 0xF7, WF_ES_M_S1, 0, WF_EF_RM | WF_EF_4) \
    X(DIV, WF_EA_W8, 0xF7, WF_ES_M_S1, 0, WF_EF_RM | WF_EF_6) \
    X(IDIV, WF_EA_W8, 0xF7, WF_ES_M_S1, 0, WF_EF_RM | WF_EF_7) \
    X(CQO, WF_EA_W8, 0x99, 0, WF_ED_NOMEM, 0) \
    X(SETCC, WF_EA_0F | WF_EA_CC, 0x90, WF_ES_M_D, WF_ED_NOMEM, WF_EF_RM | WF_EF_BRM) \
    X(CMOV, WF_EA_0F | WF_EA_W8 | WF_EA_CC, 0x40, WF_ES_R_D | WF_ES_M_S1, WF_ED_TIED, WF_EF_RM) \
    /* extensions, by the source's width: 1, 2, 4 bytes */ \
    X(ZX8, WF_EA_0F, 0xB6, WF_ES_R_D | WF_ES_M_S0, 0, WF_EF_RM | WF_EF_BRM) \
    X(ZX16, WF_EA_0F, 0xB7, WF_ES_R_D | WF_ES_M_S0, 0, WF_EF_RM) \
    X(ZX32, 0, 0x8B, WF_ES_R_D | WF_ES_M_S0, 0, WF_EF_RM) \
    X(SX8, WF_EA_0F | WF_EA_W8, 0xBE, WF_ES_R_D | WF_ES_M_S0, 0, WF_EF_RM | WF_EF_BRM) \
    X(SX16, WF_EA_0F | WF_EA_W8, 0xBF, WF_ES_R_D | WF_ES_M_S0, 0, WF_EF_RM) \
    X(SX32, WF_EA_W, 0x63, WF_ES_R_D | WF_ES_M_S0, 0, WF_EF_RM) \
    /* SSE scalar; the pairs are by a width of 4 or 8 bytes, the source's for a conversion */ \
    /* cc_scale & 0x0F is 0 for ucomis* (0x2E) and 1 for comis* (0x2F; #6796). */ \
    X(UCOMISS, WF_EA_0F | WF_EA_CC, 0x2E, WF_ES_R_S0 | WF_ES_M_S1 | WF_ES_XX, 0, WF_EF_RM) \
    X(UCOMISD, WF_EA_66 | WF_EA_0F | WF_EA_CC, 0x2E, WF_ES_R_S0 | WF_ES_M_S1 | WF_ES_XX, 0, WF_EF_RM) \
    X(FADD, WF_EA_FP | WF_EA_0F, 0x58, WF_ES_R_D | WF_ES_M_S1 | WF_ES_XX, WF_ED_TIED, WF_EF_RM) \
    X(FMUL, WF_EA_FP | WF_EA_0F, 0x59, WF_ES_R_D | WF_ES_M_S1 | WF_ES_XX, WF_ED_TIED, WF_EF_RM) \
    X(FSUB, WF_EA_FP | WF_EA_0F, 0x5C, WF_ES_R_D | WF_ES_M_S1 | WF_ES_XX, WF_ED_TIED, WF_EF_RM) \
    X(FDIV, WF_EA_FP | WF_EA_0F, 0x5E, WF_ES_R_D | WF_ES_M_S1 | WF_ES_XX, WF_ED_TIED, WF_EF_RM) \
    X(CVTSS2SD, WF_EA_F3 | WF_EA_0F, 0x5A, WF_ES_R_D | WF_ES_M_S0 | WF_ES_XX, 0, WF_EF_RM) \
    X(CVTSD2SS, WF_EA_F2 | WF_EA_0F, 0x5A, WF_ES_R_D | WF_ES_M_S0 | WF_ES_XX, 0, WF_EF_RM) \
    X(CVTSI2F, WF_EA_FP | WF_EA_0F, 0x2A, WF_ES_R_D | WF_ES_M_S0 | WF_ES_XREG, 0, WF_EF_RM) \
    X(CVTSQ2F, WF_EA_FP | WF_EA_0F | WF_EA_W, 0x2A, WF_ES_R_D | WF_ES_M_S0 | WF_ES_XREG, 0, WF_EF_RM) \
    X(CVTTSS2SI, WF_EA_F3 | WF_EA_0F | WF_EA_W8, 0x2C, WF_ES_R_D | WF_ES_M_S0 | WF_ES_XRM, 0, WF_EF_RM) \
    X(CVTTSD2SI, WF_EA_F2 | WF_EA_0F | WF_EA_W8, 0x2C, WF_ES_R_D | WF_ES_M_S0 | WF_ES_XRM, 0, WF_EF_RM) \
    X(XORPS, WF_EA_0F, 0x57, WF_ES_R_D | WF_ES_M_S1 | WF_ES_XX, WF_ED_TIED, WF_EF_RM) \
    X(XORPS_ZERO, WF_EA_0F, 0x57, WF_ES_R_D | WF_ES_M_D | WF_ES_XX, WF_ED_NOMEM, WF_EF_RM) \
    X(XOR_ZERO, 0, 0x33, WF_ES_R_D | WF_ES_M_D, WF_ED_NOMEM, WF_EF_RM) \
    X(PUNPCKLQDQ, WF_EA_66 | WF_EA_0F, 0x6C, WF_ES_R_D | WF_ES_M_S1 | WF_ES_XX, WF_ED_TIED | WF_ED_NOMEM, WF_EF_RM) \
    X(PSHUFD, WF_EA_66 | WF_EA_0F, 0x70, WF_ES_R_D | WF_ES_M_S0 | WF_ES_XX, WF_ED_IB | WF_ED_NOMEM, WF_EF_RM) \
    X(PCLMULQDQ, WF_EA_66 | WF_EA_0F3A, 0x44, WF_ES_R_D | WF_ES_M_S1 | WF_ES_XX, WF_ED_IB | WF_ED_TIED, WF_EF_RM) \
    /* bit-count idioms (BMI1, LZCNT, POPCNT) */ \
    X(TZCNT, WF_EA_F3 | WF_EA_0F | WF_EA_W8, 0xBC, WF_ES_R_D | WF_ES_M_S0, 0, WF_EF_RM) \
    X(LZCNT, WF_EA_F3 | WF_EA_0F | WF_EA_W8, 0xBD, WF_ES_R_D | WF_ES_M_S0, 0, WF_EF_RM) \
    X(POPCNT, WF_EA_F3 | WF_EA_0F | WF_EA_W8, 0xB8, WF_ES_R_D | WF_ES_M_S0, 0, WF_EF_RM) \
    /* stack, calls and control flow; JMP and JCC are the short forms */ \
    X(PUSH, 0, 0x50, WF_ES_M_S0, WF_ED_NOMEM, 0) \
    X(POP, 0, 0x58, WF_ES_M_D, WF_ED_NOMEM, 0) \
    X(LEAVE, 0, 0xC9, 0, WF_ED_NOMEM, 0) \
    X(RET, 0, 0xC3, 0, WF_ED_NOMEM, 0) \
    X(UD2, WF_EA_0F, 0x0B, 0, WF_ED_NOMEM, 0) \
    X(CALL, 0, 0xE8, 0, WF_ED_ID | WF_ED_NOMEM, 0) \
    X(CALL_IND, 0, 0xFF, WF_ES_M_S0, 0, WF_EF_RM | WF_EF_2) \
    X(JMP_IND, 0, 0xFF, WF_ES_M_S0, 0, WF_EF_RM | WF_EF_4) \
    X(JMP, 0, 0xEB, 0, WF_ED_IB | WF_ED_NOMEM, 0) \
    X(JCC, WF_EA_CC, 0x70, 0, WF_ED_IB | WF_ED_NOMEM, 0)

enum WfOptEncForm
{
#define BUSTER_WF_ENC_FORM(name, a, opcode, s, d, f) WF_FORM_##name,
    BUSTER_WF_ENC_FORM_LIST(BUSTER_WF_ENC_FORM)
#undef BUSTER_WF_ENC_FORM
    WF_FORM_COUNT,
};
_Static_assert(WF_FORM_COUNT <= 128, "a form must index a 128-byte VPERMI2B table");

static const uint8_t wf_enc_form_a[128] __attribute__((aligned(64))) = {
#define BUSTER_WF_ENC_FORM(name, a, opcode, s, d, f) [WF_FORM_##name] = (uint8_t)(a),
    BUSTER_WF_ENC_FORM_LIST(BUSTER_WF_ENC_FORM)
#undef BUSTER_WF_ENC_FORM
};
static const uint8_t wf_enc_form_op[128] __attribute__((aligned(64))) = {
#define BUSTER_WF_ENC_FORM(name, a, opcode, s, d, f) [WF_FORM_##name] = (uint8_t)(opcode),
    BUSTER_WF_ENC_FORM_LIST(BUSTER_WF_ENC_FORM)
#undef BUSTER_WF_ENC_FORM
};
static const uint8_t wf_enc_form_s[128] __attribute__((aligned(64))) = {
#define BUSTER_WF_ENC_FORM(name, a, opcode, s, d, f) [WF_FORM_##name] = (uint8_t)(s),
    BUSTER_WF_ENC_FORM_LIST(BUSTER_WF_ENC_FORM)
#undef BUSTER_WF_ENC_FORM
};
static const uint8_t wf_enc_form_d[128] __attribute__((aligned(64))) = {
#define BUSTER_WF_ENC_FORM(name, a, opcode, s, d, f) [WF_FORM_##name] = (uint8_t)(d),
    BUSTER_WF_ENC_FORM_LIST(BUSTER_WF_ENC_FORM)
#undef BUSTER_WF_ENC_FORM
};
static const uint8_t wf_enc_form_f[128] __attribute__((aligned(64))) = {
#define BUSTER_WF_ENC_FORM(name, a, opcode, s, d, f) [WF_FORM_##name] = (uint8_t)(f),
    BUSTER_WF_ENC_FORM_LIST(BUSTER_WF_ENC_FORM)
#undef BUSTER_WF_ENC_FORM
};

// How an op picks among the forms after its first one. A rule is a row of wf_enc_delta, whose column is
// (dst is xmm, or there is an immediate) << 3 | (another register is xmm) << 2 | the width's class: log2 of the width
// for general registers and two less for xmm (4, 8, 16 -> 0, 1, 2). Bit 7 takes the source's width (cc_scale's
// nibble) instead, always as log2.
enum WfOptEncRule
{
    WF_ER_NONE = 0,
    WF_ER_8 = 1 << 4,           // width 8 is the second form
    WF_ER_WIDTH = 2 << 4,       // by the width: 1, 2, 4 or 8; ss, sd
    WF_ER_MEM = 3 << 4,         // the same, then ss or sd together, 16
    WF_ER_MOV = 4 << 4,         // by the two registers' classes
    WF_ER_SRC = 0x80 | 5 << 4,  // by the source's width: 1, 2, 4 for general registers, else 4, 8
    WF_ER_WIDE = 6 << 4,        // one form, for widths 4 and 8 only
    WF_ER_RMW = 7 << 4,         // register or immediate, for widths 4 and 8 only
};

// X is no form.
#define BUSTER_WF_ENC_DELTAS(X) \
    /* WF_ER_NONE */ 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, \
    /* WF_ER_8 */ 0, 0, 0, 1, X, X, X, X, 0, 0, 0, 1, X, X, X, X, \
    /* WF_ER_WIDTH */ 0, 1, 2, 2, 0, 1, X, X, 0, 1, 2, 2, X, X, X, X, \
    /* WF_ER_MEM */ 0, 1, 2, 2, 3, 3, 4, X, 3, 3, 4, X, X, X, X, X, \
    /* WF_ER_MOV */ 0, 0, 0, 0, 3, 3, X, X, 2, 2, X, X, 1, 1, 1, X, \
    /* WF_ER_SRC */ 0, 1, 2, X, X, X, 0, 1, X, X, 0, 1, X, X, 0, 1, \
    /* WF_ER_WIDE */ X, X, 0, 0, X, X, X, X, X, X, 0, 0, 0, 0, X, X, \
    /* WF_ER_RMW */ X, X, 0, 0, X, X, X, X, X, X, 1, 1, X, X, X, X
static const uint8_t wf_enc_delta[128] __attribute__((aligned(64))) = {
    BUSTER_WF_ENC_DELTAS(0x80),
};

// op -> 0x80 | its first form. An op that isn't here reads 0 and is refused.
#define BUSTER_WF_ENC_OP_LIST(X) \
    X(WF_MOP2_NOP, NONE, WF_ER_NONE) \
    X(WF_MOP2_MOV_RR, MOV, WF_ER_MOV) \
    X(WF_MOP2_MOV_RI32, MOVI, WF_ER_8) \
    X(WF_MOP2_MOV_RI64, MOVI_64, WF_ER_NONE) \
    X(WF_MOP2_LEA_RIP, LEA, WF_ER_WIDE) \
    X(WF_MOP2_LEA_FRAME, LEA, WF_ER_WIDE) \
    X(WF_MOP2_LEA_SIB, LEA, WF_ER_WIDE) \
    X(WF_MOP2_MOV_UNDEF, NONE, WF_ER_NONE) \
    X(WF_MOP2_XCHG_RR, XCHG, WF_ER_NONE) \
    X(WF_MOP2_SPILL_STORE, ST8, WF_ER_MEM) \
    X(WF_MOP2_RELOAD_LOAD, LD8, WF_ER_MEM) \
    X(WF_MOP2_ADD_RR, ADD, WF_ER_NONE) \
    X(WF_MOP2_ADD_RI, ADDI, WF_ER_NONE) \
    X(WF_MOP2_ADD_RM, ADD, WF_ER_WIDE) \
    X(WF_MOP2_SUB_RR, SUB, WF_ER_NONE) \
    X(WF_MOP2_SUB_RI, SUBI, WF_ER_NONE) \
    X(WF_MOP2_SUB_RM, SUB, WF_ER_WIDE) \
    X(WF_MOP2_MUL_RR, IMUL, WF_ER_NONE) \
    X(WF_MOP2_MUL_RI, IMULI, WF_ER_NONE) \
    X(WF_MOP2_MUL_RM, IMUL, WF_ER_WIDE) \
    X(WF_MOP2_AND_RR, AND, WF_ER_NONE) \
    X(WF_MOP2_AND_RI, ANDI, WF_ER_NONE) \
    X(WF_MOP2_AND_RM, AND, WF_ER_WIDE) \
    X(WF_MOP2_OR_RR, OR, WF_ER_NONE) \
    X(WF_MOP2_OR_RI, ORI, WF_ER_NONE) \
    X(WF_MOP2_OR_RM, OR, WF_ER_WIDE) \
    X(WF_MOP2_XOR_RR, XOR, WF_ER_NONE) \
    X(WF_MOP2_XOR_RI, XORI, WF_ER_NONE) \
    X(WF_MOP2_XOR_RM, XOR, WF_ER_WIDE) \
    X(WF_MOP2_SHLX, SHLX, WF_ER_NONE) \
    X(WF_MOP2_SHRX, SHRX, WF_ER_WIDE) \
    X(WF_MOP2_SARX, SARX, WF_ER_WIDE) \
    X(WF_MOP2_SHL_RI, SHLI, WF_ER_NONE) \
    X(WF_MOP2_SHR_RI, SHRI8, WF_ER_WIDTH) \
    X(WF_MOP2_SAR_RI, SARI8, WF_ER_WIDTH) \
    X(WF_MOP2_ANDN, ANDN, WF_ER_NONE) \
    X(WF_MOP2_BLSR, BLSR, WF_ER_NONE) \
    X(WF_MOP2_BLSI, BLSI, WF_ER_NONE) \
    X(WF_MOP2_NEG, NEG, WF_ER_NONE) \
    X(WF_MOP2_NOT, NOT, WF_ER_NONE) \
    X(WF_MOP2_RMW_ADD, MADD, WF_ER_RMW) \
    X(WF_MOP2_RMW_SUB, MSUB, WF_ER_RMW) \
    X(WF_MOP2_RMW_AND, MAND, WF_ER_RMW) \
    X(WF_MOP2_RMW_OR, MOR, WF_ER_RMW) \
    X(WF_MOP2_RMW_XOR, MXOR, WF_ER_RMW) \
    X(WF_MOP2_CMP_RR, CMP8, WF_ER_WIDTH) \
    X(WF_MOP2_CMP_RI, CMPI8, WF_ER_WIDTH) \
    X(WF_MOP2_CMP_RM, CMP8, WF_ER_WIDTH) \
    X(WF_MOP2_TEST_RR, TEST8, WF_ER_WIDTH) \
    X(WF_MOP2_TEST_RI, TESTI8, WF_ER_WIDTH) \
    X(WF_MOP2_UCOMIS_RR, UCOMISS, WF_ER_WIDTH) \
    X(WF_MOP2_UCOMIS_RM, UCOMISS, WF_ER_WIDTH) \
    X(WF_MOP2_SETCC, SETCC, WF_ER_NONE) \
    X(WF_MOP2_CMOVCC, CMOV, WF_ER_NONE) \
    X(WF_MOP2_TRUNC, MOV, WF_ER_MOV) \
    X(WF_MOP2_ZEXT_RR, ZX8, WF_ER_SRC) \
    X(WF_MOP2_ZEXT_RM, ZX8, WF_ER_SRC) \
    X(WF_MOP2_SEXT_RR, SX8, WF_ER_SRC) \
    X(WF_MOP2_SEXT_RM, SX8, WF_ER_SRC) \
    X(WF_MOP2_FPTRUNC, CVTSS2SD, WF_ER_SRC) \
    X(WF_MOP2_FPEXT_RR, CVTSS2SD, WF_ER_SRC) \
    X(WF_MOP2_FPEXT_RM, CVTSS2SD, WF_ER_SRC) \
    X(WF_MOP2_SITOFP_RR, CVTSI2F, WF_ER_SRC) \
    X(WF_MOP2_SITOFP_RM, CVTSI2F, WF_ER_SRC) \
    X(WF_MOP2_FPTOSI, CVTTSS2SI, WF_ER_SRC) \
    X(WF_MOP2_BITCAST, MOV, WF_ER_MOV) \
    X(WF_MOP2_I128_LO, MOV, WF_ER_MOV) \
    X(WF_MOP2_FADD_RR, FADD, WF_ER_WIDE) \
    X(WF_MOP2_FADD_RM, FADD, WF_ER_WIDE) \
    X(WF_MOP2_FSUB_RR, FSUB, WF_ER_WIDE) \
    X(WF_MOP2_FSUB_RM, FSUB, WF_ER_WIDE) \
    X(WF_MOP2_FMUL_RR, FMUL, WF_ER_WIDE) \
    X(WF_MOP2_FMUL_RM, FMUL, WF_ER_WIDE) \
    X(WF_MOP2_FDIV_RR, FDIV, WF_ER_WIDE) \
    X(WF_MOP2_FDIV_RM, FDIV, WF_ER_WIDE) \
    X(WF_MOP2_LOAD, LD8, WF_ER_MEM) \
    X(WF_MOP2_STORE, ST8, WF_ER_MEM) \
    X(WF_MOP2_STORE_MI, STI8, WF_ER_WIDTH) \
    X(WF_MOP2_CALL_REL, CALL, WF_ER_NONE) \
    X(WF_MOP2_CALL_IND, CALL_IND, WF_ER_NONE) \
    X(WF_MOP2_JMP, JMP, WF_ER_NONE) \
    X(WF_MOP2_JCC, JCC, WF_ER_NONE) \
    X(WF_MOP2_JMP_IND, JMP_IND, WF_ER_NONE) \
    X(WF_MOP2_RET, RET, WF_ER_NONE) \
    X(WF_MOP2_UD2, UD2, WF_ER_NONE) \
    X(WF_MACH_XOR_ZERO, XOR_ZERO, WF_ER_NONE) \
    X(WF_MACH_XORPS_ZERO, XORPS_ZERO, WF_ER_NONE) \
    X(WF_MACH_XORPS, XORPS, WF_ER_NONE) \
    X(WF_MACH_CQO, CQO, WF_ER_WIDE) \
    X(WF_MACH_MUL, MUL, WF_ER_WIDE) \
    X(WF_MACH_DIV, DIV, WF_ER_WIDE) \
    X(WF_MACH_IDIV, IDIV, WF_ER_WIDE) \
    X(WF_MACH_ADC_RR, ADC, WF_ER_WIDE) \
    X(WF_MACH_ADC_RI, ADCI, WF_ER_WIDE) \
    X(WF_MACH_SBB_RR, SBB, WF_ER_WIDE) \
    X(WF_MACH_SBB_RI, SBBI, WF_ER_WIDE) \
    X(WF_MACH_SHL_CL, SHLCL, WF_ER_NONE) \
    X(WF_MACH_SHR_CL, SHRCL, WF_ER_WIDE) \
    X(WF_MACH_SAR_CL, SARCL, WF_ER_WIDE) \
    X(WF_MACH_PUSH, PUSH, WF_ER_NONE) \
    X(WF_MACH_POP, POP, WF_ER_NONE) \
    X(WF_MACH_LEAVE, LEAVE, WF_ER_NONE) \
    X(WF_MACH_LEA_LABEL, LEA, WF_ER_WIDE) \
    X(WF_MACH_RAW, RAW, WF_ER_NONE) \
    X(WF_MACH_PUNPCKLQDQ, PUNPCKLQDQ, WF_ER_NONE) \
    X(WF_MACH_PSHUFD, PSHUFD, WF_ER_NONE) \
    X(WF_MACH_PCLMULQDQ, PCLMULQDQ, WF_ER_NONE) \
    X(WF_MACH_TZCNT, TZCNT, WF_ER_WIDE) \
    X(WF_MACH_LZCNT, LZCNT, WF_ER_WIDE) \
    X(WF_MACH_POPCNT, POPCNT, WF_ER_WIDE)

static const uint8_t wf_enc_op_form[192] __attribute__((aligned(64))) = {
#define BUSTER_WF_ENC_OP(op, form, rule) [op] = (uint8_t)(0x80 | WF_FORM_##form),
    BUSTER_WF_ENC_OP_LIST(BUSTER_WF_ENC_OP)
#undef BUSTER_WF_ENC_OP
};
static const uint8_t wf_enc_op_rule[192] __attribute__((aligned(64))) = {
#define BUSTER_WF_ENC_OP(op, form, rule) [op] = (uint8_t)(rule),
    BUSTER_WF_ENC_OP_LIST(BUSTER_WF_ENC_OP)
#undef BUSTER_WF_ENC_OP
};

// ---------------------------------------------------------------------------
// 2. Ops to lanes, 64 at a time
// ---------------------------------------------------------------------------

static bool wf_opt_enc_work_init(WfOptEncWork* w, WfOptIrArena* arena, uint32_t op_cap)
{
    // One spare batch for the ops past a whole number of batches and one for what stands after the last op.
    const size_t batches = (size_t)op_cap / BUSTER_WF_ENC_BATCH + 2u;
    const size_t n = batches * BUSTER_WF_ENC_BATCH;
    const size_t b_stride = (batches + 8u) & ~(size_t)7u;
    w->op_cap = 0u;
    w->align_cap = BUSTER_WF_ENC_ALIGN_INLINE;
    w->br_align_cap = 0u;
    w->arena = arena;
    w->align_pad = w->align_pad_buf;
    w->align_state = w->align_state_buf;
    w->align_cum = w->align_cum_buf;
    w->br_align_at = NULL;
    w->br_align_to = NULL;
    w->lanes = (uint8_t*)wf_opt_ir_arena_alloc(arena, batches * BUSTER_WF_ENC_LANE_BYTES, 64u);
    uint32_t* const u32_buf = (uint32_t*)wf_opt_ir_arena_alloc(arena, (6u * n + batches) * sizeof(uint32_t), 64u);
    uint8_t* const u8_buf = (uint8_t*)wf_opt_ir_arena_alloc(arena, n, 64u);
    uint64_t* const u64_buf = (uint64_t*)wf_opt_ir_arena_alloc(arena, 5u * b_stride * sizeof(uint64_t), 64u);
    const bool ok = w->lanes != NULL && u32_buf != NULL && u8_buf != NULL && u64_buf != NULL;
    if (ok)
    {
        w->op_off = u32_buf;
        w->br_op = u32_buf + n;
        w->br_dist = (int32_t*)(u32_buf + 2u * n);
        w->br_final = (int32_t*)(u32_buf + 3u * n);
        w->br_rank = u32_buf + 4u * n;
        w->br_cum = u32_buf + 5u * n;
        w->batch_br = u32_buf + 6u * n;
        w->br_grow = u8_buf;
        w->batch_bm = u64_buf;
        w->batch_jm = u64_buf + b_stride;
        w->batch_rm = u64_buf + 2u * b_stride;
        w->batch_vm = u64_buf + 3u * b_stride;
        w->br_long = u64_buf + 4u * b_stride;
        w->op_cap = op_cap;
    }
    return ok;
}

// Eight rows of eight qwords to eight columns.
static inline __attribute__((always_inline)) void wf_opt_enc_transpose(__m512i r[8])
{
    const __m512i a0 = _mm512_unpacklo_epi64(r[0], r[1]);
    const __m512i a1 = _mm512_unpackhi_epi64(r[0], r[1]);
    const __m512i a2 = _mm512_unpacklo_epi64(r[2], r[3]);
    const __m512i a3 = _mm512_unpackhi_epi64(r[2], r[3]);
    const __m512i a4 = _mm512_unpacklo_epi64(r[4], r[5]);
    const __m512i a5 = _mm512_unpackhi_epi64(r[4], r[5]);
    const __m512i a6 = _mm512_unpacklo_epi64(r[6], r[7]);
    const __m512i a7 = _mm512_unpackhi_epi64(r[6], r[7]);
    const __m512i b0 = _mm512_shuffle_i64x2(a0, a2, 0x88);
    const __m512i b1 = _mm512_shuffle_i64x2(a1, a3, 0x88);
    const __m512i b2 = _mm512_shuffle_i64x2(a0, a2, 0xDD);
    const __m512i b3 = _mm512_shuffle_i64x2(a1, a3, 0xDD);
    const __m512i b4 = _mm512_shuffle_i64x2(a4, a6, 0x88);
    const __m512i b5 = _mm512_shuffle_i64x2(a5, a7, 0x88);
    const __m512i b6 = _mm512_shuffle_i64x2(a4, a6, 0xDD);
    const __m512i b7 = _mm512_shuffle_i64x2(a5, a7, 0xDD);
    r[0] = _mm512_shuffle_i64x2(b0, b4, 0x88);
    r[1] = _mm512_shuffle_i64x2(b1, b5, 0x88);
    r[2] = _mm512_shuffle_i64x2(b2, b6, 0x88);
    r[3] = _mm512_shuffle_i64x2(b3, b7, 0x88);
    r[4] = _mm512_shuffle_i64x2(b0, b4, 0xDD);
    r[5] = _mm512_shuffle_i64x2(b1, b5, 0xDD);
    r[6] = _mm512_shuffle_i64x2(b2, b6, 0xDD);
    r[7] = _mm512_shuffle_i64x2(b3, b7, 0xDD);
}

// Four dword columns' masks as one mask of 64 ops.
static inline __attribute__((always_inline)) __mmask64 wf_opt_enc_mask(__mmask16 k0, __mmask16 k1, __mmask16 k2, __mmask16 k3)
{
    return _mm512_kunpackd((__mmask64)_mm512_kunpackw((__mmask32)k3, (__mmask32)k2), (__mmask64)_mm512_kunpackw((__mmask32)k1, (__mmask32)k0));
}

static inline __attribute__((always_inline)) __mmask64 wf_opt_enc_fits8(const __m512i v[4])
{
    const __m512i bias = _mm512_set1_epi32(128);
    const __m512i limit = _mm512_set1_epi32(256);
    return wf_opt_enc_mask(_mm512_cmplt_epu32_mask(_mm512_add_epi32(v[0], bias), limit), _mm512_cmplt_epu32_mask(_mm512_add_epi32(v[1], bias), limit),
                           _mm512_cmplt_epu32_mask(_mm512_add_epi32(v[2], bias), limit), _mm512_cmplt_epu32_mask(_mm512_add_epi32(v[3], bias), limit));
}

// A 192-entry byte table, indexed by the low 7 bits below 128 and the low 6 from there on.
static inline __attribute__((always_inline)) __m512i wf_opt_enc_by_op(const uint8_t* table, __m512i op, __mmask64 k_mach)
{
    const __m512i lo = _mm512_permutex2var_epi8(_mm512_load_si512((const void*)table), op, _mm512_load_si512((const void*)(table + 64)));
    return _mm512_mask_permutexvar_epi8(lo, k_mach, op, _mm512_load_si512((const void*)(table + 128)));
}

static inline __attribute__((always_inline)) __m512i wf_opt_enc_by_form(const uint8_t* table, __m512i form)
{
    return _mm512_permutex2var_epi8(_mm512_load_si512((const void*)table), form, _mm512_load_si512((const void*)(table + 64)));
}

// Post-loop scalar ISA refusal check, entered only when the job actually contains a VEX/0F3A/bit-count scalar op
// on a target missing scalar ISA features (keeps the 64-wide AVX-512 loop completely free of SysV ABI calls).
static __attribute__((noinline)) void wf_opt_enc_check_scalar_isa_cold(const WfOptEncJob* job, WfOptEncResult* res)
{
    const uint32_t limit = res->status == WF_ENC_OK ? job->op_count : res->fail_op;
    const uint64_t isa = job->isa;
    for (uint32_t i = 0u; i < limit; i += 1u)
    {
        const uint8_t op = job->ops[i].op;
        uint64_t req = 0u;
        if (op == WF_MOP2_ANDN || op == WF_MOP2_BLSR || op == WF_MOP2_BLSI || op == WF_MACH_TZCNT)
        {
            req = BUSTER_WF_ISA_BMI;
        }
        else if (op == WF_MOP2_SHLX || op == WF_MOP2_SHRX || op == WF_MOP2_SARX)
        {
            req = BUSTER_WF_ISA_BMI2;
        }
        else if (op == WF_MACH_LZCNT)
        {
            req = BUSTER_WF_ISA_LZCNT;
        }
        else if (op == WF_MACH_POPCNT)
        {
            req = BUSTER_WF_ISA_POPCNT;
        }
        else if (op == WF_MACH_PCLMULQDQ)
        {
            req = BUSTER_WF_ISA_PCLMUL;
        }
        if ((isa & req) != req)
        {
            res->status = WF_ENC_ERR_OP;
            res->fail_op = i;
            break;
        }
    }
}

// Fills lanes, op_off and the masks of branches, relocated ops and vector ops. Returns whether any op is a vector
// instruction (>= BUSTER_WF_VI_OP); those lanes stay empty until wf_opt_enc_vectors fills them.
static __attribute__((noinline)) bool wf_opt_enc_lanes(const WfOptEncJob* job, WfOptEncWork* w, WfOptEncResult* res)
{
    const uint32_t n = job->op_count;
    uint32_t* const restrict op_off = w->op_off;
    const uint64_t scalar_isa = BUSTER_WF_ISA_BMI | BUSTER_WF_ISA_BMI2 | BUSTER_WF_ISA_LZCNT | BUSTER_WF_ISA_POPCNT | BUSTER_WF_ISA_PCLMUL;
    const bool all_scalar_isa = (job->isa & scalar_isa) == scalar_isa;

    // Bytes 0..7 of 8 ops (two vectors) as eight 8-byte columns, and the ops' qwords 1.
    const __m512i columns = _mm512_set_epi8(119, 103, 87, 71, 55, 39, 23, 7, 118, 102, 86, 70, 54, 38, 22, 6, 117, 101, 85, 69, 53, 37, 21, 5, 116, 100, 84, 68, 52, 36, 20, 4, 115, 99, 83, 67, 51, 35, 19, 3, 114, 98, 82, 66, 50, 34, 18, 2, 113, 97, 81, 65, 49, 33, 17, 1, 112, 96, 80, 64, 48, 32, 16, 0);
    const __m512i odd64 = _mm512_setr_epi64(1, 3, 5, 7, 9, 11, 13, 15);
    const __m512i even32 = _mm512_setr_epi32(0, 2, 4, 6, 8, 10, 12, 14, 16, 18, 20, 22, 24, 26, 28, 30);
    const __m512i odd32 = _mm512_setr_epi32(1, 3, 5, 7, 9, 11, 13, 15, 17, 19, 21, 23, 25, 27, 29, 31);
    // log2 of a width; 16 reads entry 0, and 5 marks what is no width.
    const __m512i log2_width = _mm512_broadcast_i32x4(_mm_setr_epi8(4, 0, 1, 5, 2, 5, 5, 5, 3, 5, 5, 5, 5, 5, 5, 5));
    const __m512i prefix_byte = _mm512_broadcast_i32x4(_mm_setr_epi8(0, 0x66, (char)0xF3, (char)0xF2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0));
    const __m512i imm_bytes = _mm512_broadcast_i32x4(_mm_setr_epi8(0, 0x01, 0x03, 0x0F, (char)0xFF, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0));
    const __m512i raw_bytes = _mm512_broadcast_i32x4(_mm_setr_epi8(0, 0x01, 0x03, 0x07, 0x0F, 0x1F, 0x3F, 0x7F, (char)0xFF, 0, 0, 0, 0, 0, 0, 0));
    const __m512i zero = _mm512_setzero_si512();
    const __m512i b01 = _mm512_set1_epi8(0x01);
    const __m512i b02 = _mm512_set1_epi8(0x02);
    const __m512i b04 = _mm512_set1_epi8(0x04);
    const __m512i b05 = _mm512_set1_epi8(0x05);
    const __m512i b07 = _mm512_set1_epi8(0x07);
    const __m512i b08 = _mm512_set1_epi8(0x08);
    const __m512i b0f = _mm512_set1_epi8(0x0F);
    const __m512i b10 = _mm512_set1_epi8(0x10);
    const __m512i b20 = _mm512_set1_epi8(0x20);
    const __m512i b38 = _mm512_set1_epi8(0x38);
    const __m512i b40 = _mm512_set1_epi8(0x40);
    const __m512i b80 = _mm512_set1_epi8((char)0x80);
    const __m512i bc0 = _mm512_set1_epi8((char)0xC0);

    uint32_t text = 0u;
    uint32_t nbr = 0u;
    uint32_t nrel = 0u;
    uint64_t bad = 0u;
    uint64_t has_vec = 0u;
    uint64_t any_ext = 0u;
    uint32_t b = 0u;
    op_off[0] = 0u;
    for (; b < n && bad == 0u; b += BUSTER_WF_ENC_BATCH)
    {
        const WfOptPhysMop* const src = job->ops + b;
        const uint32_t batch = b / BUSTER_WF_ENC_BATCH;
        uint8_t* const lane = w->lanes + (size_t)batch * BUSTER_WF_ENC_LANE_BYTES;

        __m512i col[8];
        __m512i disp[4];
        __m512i immv[4];
        if (BUSTER_LIKELY(n - b >= BUSTER_WF_ENC_BATCH))
        {
            __m512i tail_prev = zero;
            for (uint32_t k = 0u; k < 8u; k += 1u)
            {
                const __m512i z0 = _mm512_loadu_si512((const void*)(src + 8u * k));
                const __m512i z1 = _mm512_loadu_si512((const void*)(src + 8u * k + 4u));
                const __m512i tail = _mm512_permutex2var_epi64(z0, odd64, z1);
                col[k] = _mm512_permutex2var_epi8(z0, columns, z1);
                _mm512_store_si512((void*)(lane + (size_t)(BUSTER_WF_ENC_LANE_COLUMNS + k) * 64u), tail);
                if ((k & 1u) != 0u)
                {
                    disp[k / 2u] = _mm512_permutex2var_epi32(tail_prev, even32, tail);
                    immv[k / 2u] = _mm512_permutex2var_epi32(tail_prev, odd32, tail);
                }
                tail_prev = tail;
            }
        }
        else
        {
            // Zero-copy guard-page-safe tail load: full 4-op quads come straight from src, the 1..3 leftover ops
            // load via branchless 16-byte loads into one ZMM, and unused trailing quads stay zero without touching memory.
            const uint32_t left = n - b;
            const uint32_t full4 = left >> 2;
            const uint32_t rem4 = left & 3u;
            __m512i z_part = zero;
            if (rem4 != 0u)
            {
                const WfOptPhysMop* const p = src + (full4 << 2);
                const __m128i v0 = _mm_loadu_si128((const __m128i*)(const void*)p);
                const __m128i v1 = _mm_loadu_si128((const __m128i*)(const void*)(p + (rem4 > 1u ? 1u : 0u)));
                const __m128i v2 = _mm_loadu_si128((const __m128i*)(const void*)(p + (rem4 > 2u ? 2u : 0u)));
                const __m256i lo256 = _mm256_inserti128_si256(_mm256_zextsi128_si256(v0), v1, 1);
                z_part = _mm512_inserti64x4(_mm512_castsi256_si512(lo256), _mm256_zextsi128_si256(v2), 1);
                z_part = _mm512_maskz_mov_epi64((__mmask8)((UINT32_C(1) << (2u * rem4)) - 1u), z_part);
            }
            __m512i tail_prev = zero;
            for (uint32_t k = 0u; k < 8u; k += 1u)
            {
                const uint32_t q0 = 2u * k;
                if (q0 <= full4)
                {
                    const uint32_t q1 = q0 + 1u;
                    const __m512i z0 = q0 < full4 ? _mm512_loadu_si512((const void*)(src + 8u * k)) : z_part;
                    const __m512i z1 = q1 < full4 ? _mm512_loadu_si512((const void*)(src + 8u * k + 4u)) : (q1 == full4 ? z_part : zero);
                    const __m512i tail = _mm512_permutex2var_epi64(z0, odd64, z1);
                    col[k] = _mm512_permutex2var_epi8(z0, columns, z1);
                    _mm512_store_si512((void*)(lane + (size_t)(BUSTER_WF_ENC_LANE_COLUMNS + k) * 64u), tail);
                    if ((k & 1u) != 0u)
                    {
                        disp[k / 2u] = _mm512_permutex2var_epi32(tail_prev, even32, tail);
                        immv[k / 2u] = _mm512_permutex2var_epi32(tail_prev, odd32, tail);
                    }
                    tail_prev = tail;
                }
                else
                {
                    col[k] = zero;
                    if ((k & 1u) != 0u)
                    {
                        disp[k / 2u] = _mm512_permutex2var_epi32(tail_prev, even32, zero);
                        immv[k / 2u] = _mm512_permutex2var_epi32(tail_prev, odd32, zero);
                    }
                    tail_prev = zero;
                }
            }
        }
        wf_opt_enc_transpose(col);
        const __mmask64 k_vi = _mm512_cmpge_epu8_mask(col[0], bc0);
        has_vec |= k_vi;
        w->batch_vm[batch] = k_vi;
        const __m512i op = _mm512_maskz_mov_epi8(~k_vi, col[0]);
        const __m512i width = col[1];
        const __m512i cs = col[2];
        const __m512i flags = _mm512_maskz_mov_epi8(~k_vi, col[3]);

        // Registers: REG_NONE becomes 0x80, so bit 4 is the xmm class and bit 7 a missing register. A spill store
        // keeps its value in src0; it becomes a STORE's (none, none, none, value).
        const __mmask64 k_spill = _mm512_cmpeq_epi8_mask(op, _mm512_set1_epi8(WF_MOP2_SPILL_STORE));
        const __m512i dst = _mm512_min_epu8(col[4], b80);
        const __m512i src0_raw = _mm512_min_epu8(col[5], b80);
        const __m512i src1 = _mm512_min_epu8(col[6], b80);
        const __m512i idx = _mm512_mask_mov_epi8(_mm512_min_epu8(col[7], b80), k_spill, src0_raw);
        const __m512i src0 = _mm512_mask_mov_epi8(src0_raw, k_spill, b80);
        const __m512i others = _mm512_ternarylogic_epi32(src0, src1, idx, 0xFE);
        const __m512i any = _mm512_or_si512(others, dst);

        const __mmask64 k_mach = _mm512_movepi8_mask(op);
        const __mmask64 k_mem = _mm512_test_epi8_mask(flags, b02) | _mm512_cmpeq_epi8_mask(op, _mm512_set1_epi8(WF_MOP2_LEA_SIB));
        const __mmask64 k_sym = _mm512_mask_test_epi8_mask(k_mem, flags, b04);
        const __mmask64 k_not_reg = _mm512_mask_test_epi8_mask(k_mem, flags, b08);
        const __mmask64 k_tpoff = k_sym & k_not_reg;
        const __mmask64 k_rip = k_sym & ~k_tpoff;
        const __mmask64 k_frame = k_not_reg & ~k_tpoff;
        const __mmask64 k_w8 = _mm512_cmpeq_epi8_mask(width, b08);

        // The form: the op's first one, stepped by its rule.
        const __m512i first = wf_opt_enc_by_op(wf_enc_op_form, op, k_mach);
        const __m512i rule = wf_opt_enc_by_op(wf_enc_op_rule, op, k_mach);
        const __mmask64 k_by_src = _mm512_movepi8_mask(rule);
        const __m512i cc = _mm512_and_si512(cs, b0f);
        __m512i w_class = _mm512_shuffle_epi8(log2_width, width);
        w_class = _mm512_mask_subs_epu8(w_class, _mm512_test_epi8_mask(any, b10), w_class, b02);
        w_class = _mm512_mask_shuffle_epi8(w_class, k_by_src, log2_width, cc);
        __m512i step = _mm512_ternarylogic_epi32(_mm512_or_si512(rule, w_class), _mm512_srli_epi16(others, 2), b04, 0xF8);
        step = _mm512_ternarylogic_epi32(step, _mm512_ternarylogic_epi32(_mm512_srli_epi16(dst, 1), _mm512_slli_epi16(flags, 3), b08, 0xA8), b08, 0xF8);
        const __m512i delta = wf_opt_enc_by_form(wf_enc_delta, step);
        const __m512i form = _mm512_add_epi8(first, delta);
        const __mmask64 k_no_width = _mm512_cmpgt_epu8_mask(w_class, _mm512_set1_epi8(3)) | _mm512_mask_cmpeq_epi8_mask(k_by_src, width, b10);

        const __m512i fa = wf_opt_enc_by_form(wf_enc_form_a, form);
        const __m512i fo = wf_opt_enc_by_form(wf_enc_form_op, form);
        const __m512i fs = wf_opt_enc_by_form(wf_enc_form_s, form);
        const __m512i fd = wf_opt_enc_by_form(wf_enc_form_d, form);
        const __m512i ff = wf_opt_enc_by_form(wf_enc_form_f, form);

        // ModRM.reg, ModRM.rm or the base, the index and VEX.vvvv.
        const __mmask64 k_r0 = _mm512_test_epi8_mask(fs, b01);
        const __mmask64 k_r1 = _mm512_test_epi8_mask(fs, b02);
        const __mmask64 k_m0 = _mm512_test_epi8_mask(fs, b04);
        const __mmask64 k_m1 = _mm512_test_epi8_mask(fs, b08);
        const __mmask64 k_v0 = _mm512_test_epi8_mask(fs, b10);
        const __mmask64 k_v1 = _mm512_test_epi8_mask(fs, b20);
        const __m512i reg = _mm512_mask_blend_epi8(k_r1, _mm512_maskz_mov_epi8(k_r0, dst), _mm512_mask_blend_epi8(k_r0, src0, idx));
        const __m512i rm = _mm512_mask_blend_epi8(k_m1, _mm512_maskz_mov_epi8(k_m0, dst), _mm512_mask_blend_epi8(k_m0, src0, src1));
        const __m512i vvvv = _mm512_mask_blend_epi8(k_v1, _mm512_maskz_mov_epi8(k_v0, dst), _mm512_mask_blend_epi8(k_v0, src0, src1));
        const __m512i index = _mm512_mask_blend_epi8(k_m0, src1, idx);
        const __mmask64 k_no_base = _mm512_mask_test_epi8_mask(k_tpoff, rm, b80);
        const __m512i base = _mm512_mask_mov_epi8(rm, k_rip | k_frame | k_no_base, b05);
        const __mmask64 k_index = _mm512_mask_testn_epi8_mask(k_mem, index, b80);

        // Displacement and immediate sizes.
        const __m512i base7 = _mm512_and_si512(base, b07);
        const __mmask64 k_disp0 = wf_opt_enc_mask(_mm512_testn_epi32_mask(disp[0], disp[0]), _mm512_testn_epi32_mask(disp[1], disp[1]), _mm512_testn_epi32_mask(disp[2], disp[2]), _mm512_testn_epi32_mask(disp[3], disp[3]));
        const __mmask64 k_disp8 = wf_opt_enc_fits8(disp);
        const __mmask64 k_imm8 = wf_opt_enc_fits8(immv);
        const __mmask64 k_d0 = _mm512_mask_cmpneq_epi8_mask(k_mem & k_disp0 & ~k_tpoff, base7, b05);
        const __mmask64 k_d8 = k_mem & k_disp8 & ~(k_d0 | k_sym);
        const __mmask64 k_d32 = k_mem & ~(k_d0 | k_d8);
        const __mmask64 k_short_imm = _mm512_mask_test_epi8_mask((k_mem & k_imm8) | (~k_mem & k_disp8), fd, b80);
        const __mmask64 k_acc = _mm512_mask_testn_epi8_mask(_mm512_mask_test_epi8_mask(~(k_mem | k_short_imm), ff, b40), rm, rm);
        __m512i imm = _mm512_shuffle_epi8(imm_bytes, _mm512_and_si512(fd, b07));
        imm = _mm512_mask_mov_epi8(imm, k_short_imm, b01);

        // What refuses an op: no form for its width, a missing register or one of the wrong class, an index that can't
        // be, the wrong kind of memory, an untied two-address op, an immediate where the symbol is.
        const __mmask64 k_raw = _mm512_cmpeq_epi8_mask(op, _mm512_set1_epi8((char)WF_MACH_RAW));
        const __mmask64 k_label = _mm512_cmpeq_epi8_mask(op, _mm512_set1_epi8((char)WF_MACH_LEA_LABEL));
        const __m512i raw = _mm512_shuffle_epi8(raw_bytes, width);
        const __m512i reg_class = _mm512_ternarylogic_epi32(_mm512_slli_epi16(reg, 2), fs, b40, 0x28);
        const __m512i rm_class = _mm512_ternarylogic_epi32(_mm512_slli_epi16(rm, 3), _mm512_maskz_mov_epi8(~k_mem, fs), b80, 0x28);
        __m512i err = _mm512_ternarylogic_epi32(first, delta, b80, 0x8A);
        err = _mm512_ternarylogic_epi32(err, any, _mm512_set1_epi8(0x60), 0xF8);
        err = _mm512_ternarylogic_epi32(err, _mm512_ternarylogic_epi32(reg, base, vvvv, 0xFE), b80, 0xF8);
        err = _mm512_ternarylogic_epi32(err, reg_class, rm_class, 0xFE);
        err = _mm512_ternarylogic_epi32(err, vvvv, b10, 0xF8);
        uint64_t wrong = _mm512_test_epi8_mask(err, err) | _mm512_mask_test_epi8_mask(k_no_width, rule, rule);
        wrong |= _mm512_cmpgt_epu8_mask(width, b10) | _mm512_mask_testn_epi8_mask(k_raw, raw, raw);
        wrong |= _mm512_mask_cmpeq_epi8_mask(k_index, index, b04) | _mm512_mask_test_epi8_mask(k_index, index, b10);
        wrong |= (k_rip & k_index) | _mm512_mask_test_epi8_mask(k_sym, imm, imm) | (k_label & ~k_rip);
        wrong |= _mm512_test_epi8_mask(fd, _mm512_mask_blend_epi8(k_mem, b10, b20)) | _mm512_mask_test_epi8_mask(_mm512_cmpneq_epi8_mask(dst, src0), fd, b08);
        wrong &= ~w->batch_vm[batch];

        // ModRM and SIB. Without a base, SIB's base 5 under mod 0 is the displacement alone.
        const __mmask64 k_sib = ((k_index | _mm512_mask_cmpeq_epi8_mask(k_mem, base7, b04)) & ~k_rip) | k_no_base;
        __m512i mod = _mm512_mask_mov_epi8(bc0, k_mem, zero);
        mod = _mm512_mask_mov_epi8(mod, k_d8, b40);
        mod = _mm512_mask_mov_epi8(mod, k_d32 & ~(k_rip | k_no_base), b80);
        const __m512i reg3 = _mm512_ternarylogic_epi32(_mm512_slli_epi16(reg, 3), ff, b38, 0xA8);
        const __m512i modrm = _mm512_ternarylogic_epi32(mod, reg3, _mm512_mask_mov_epi8(base7, k_sib, b04), 0xFE);
        const __m512i index3 = _mm512_mask_mov_epi8(b20, k_index, _mm512_and_si512(_mm512_slli_epi16(index, 3), b38));
        const __m512i scale = _mm512_maskz_mov_epi8(k_index, _mm512_and_si512(_mm512_slli_epi16(cs, 2), bc0));
        const __m512i sib = _mm512_ternarylogic_epi32(scale, index3, base7, 0xFE);

        // REX, or a three-byte VEX prefix, or legacy 0F 3A escape.
        const __mmask64 k_wide = _mm512_test_epi8_mask(fa, b10) | _mm512_mask_test_epi8_mask(k_w8, fa, b20);
        const __mmask64 k_0f = _mm512_test_epi8_mask(fa, b04);
        const __mmask64 k_vex_raw = _mm512_test_epi8_mask(fa, b08);
        const __mmask64 k_0f3a = k_0f & k_vex_raw;
        const __mmask64 k_vex = k_vex_raw & ~k_0f3a;
        any_ext |= k_vex_raw | _mm512_cmpge_epu8_mask(op, _mm512_set1_epi8((char)WF_MACH_TZCNT));
        const __m512i reg_half = _mm512_srli_epi16(reg, 1);
        __m512i rxb = _mm512_and_si512(reg_half, b04);
        rxb = _mm512_ternarylogic_epi32(rxb, _mm512_srli_epi16(_mm512_maskz_mov_epi8(k_index, index), 2), b02, 0xF8);
        rxb = _mm512_ternarylogic_epi32(rxb, _mm512_srli_epi16(base, 3), b01, 0xF8);
        const __m512i rex = _mm512_mask_add_epi8(rxb, k_wide, rxb, b08);
        const __mmask64 k_byte = _mm512_test_epi8_mask(_mm512_and_si512(reg_half, ff), b02) | _mm512_mask_test_epi8_mask(~k_mem, _mm512_and_si512(rm, ff), b04);
        const __mmask64 k_rex = _mm512_test_epi8_mask(rex, rex) | k_byte | k_vex;
        const __m512i pp_fp = _mm512_mask_blend_epi8(k_w8, b02, _mm512_set1_epi8(WF_EA_F2));
        const __m512i pp = _mm512_mask_mov_epi8(_mm512_and_si512(fa, _mm512_set1_epi8(3)), _mm512_movepi8_mask(fa), pp_fp);
        const __m512i vex1 = _mm512_or_si512(_mm512_slli_epi16(_mm512_xor_si512(rxb, b07), 5), b02);
        const __m512i vex2 = _mm512_ternarylogic_epi32(_mm512_slli_epi16(_mm512_andnot_si512(vvvv, b0f), 3), pp, _mm512_maskz_mov_epi8(k_wide, b80), 0xFE);

        // The opcode byte. AVX-512 has no masked byte OR; every bit added here and in the masks below is clear before.
        const __mmask64 k_modrm = _mm512_test_epi8_mask(ff, b01);
        const __m512i low = _mm512_and_si512(fo, b01);
        __m512i opcode = _mm512_mask_add_epi8(fo, k_short_imm, fo, b02);
        opcode = _mm512_mask_add_epi8(opcode, _mm512_test_epi8_mask(fa, b40), opcode, cc);
        opcode = _mm512_mask_add_epi8(opcode, ~k_modrm, opcode, base7);
        opcode = _mm512_mask_mov_epi8(opcode, k_acc, _mm512_ternarylogic_epi32(reg3, low, b04, 0xFE));
        opcode = _mm512_mask_add_epi8(opcode, _mm512_mask_test_epi8_mask(k_acc, fo, b40), low, _mm512_set1_epi8((char)0xA8));

        // Which lane bytes there are. A copy onto itself and the ops without code have none.
        const __mmask64 k_copy = _mm512_mask_cmpeq_epi8_mask(_mm512_test_epi8_mask(fd, b40), reg, rm);
        const __mmask64 k_code = ~(_mm512_cmpeq_epi8_mask(form, _mm512_set1_epi8((char)(0x80 | WF_FORM_NONE))) | k_copy | k_raw);
        __m512i m_lo = _mm512_maskz_mov_epi8(_mm512_mask_test_epi8_mask(~k_vex, pp, pp), b01);
        m_lo = _mm512_mask_add_epi8(m_lo, k_rex, m_lo, b02);
        m_lo = _mm512_mask_add_epi8(m_lo, k_0f | k_vex, m_lo, b04);
        m_lo = _mm512_mask_add_epi8(m_lo, k_vex_raw, m_lo, b08);
        m_lo = _mm512_mask_add_epi8(m_lo, k_modrm & ~k_acc, m_lo, b20);
        m_lo = _mm512_mask_add_epi8(m_lo, k_sib, m_lo, b40);
        m_lo = _mm512_maskz_add_epi8(k_code, m_lo, b10);
        __m512i m_hi = _mm512_mask_mov_epi8(imm, k_mem, _mm512_and_si512(_mm512_slli_epi16(imm, 4), _mm512_set1_epi8((char)0xF0)));
        m_hi = _mm512_mask_add_epi8(m_hi, k_d8, m_hi, b01);
        m_hi = _mm512_mask_add_epi8(m_hi, k_d32, m_hi, b0f);
        m_hi = _mm512_mask_mov_epi8(_mm512_maskz_mov_epi8(k_code, m_hi), k_raw, raw);

        _mm512_store_si512((void*)lane, _mm512_shuffle_epi8(prefix_byte, pp));
        _mm512_store_si512((void*)(lane + 64u), _mm512_mask_mov_epi8(_mm512_or_si512(rex, b40), k_vex, _mm512_set1_epi8((char)0xC4)));
        _mm512_store_si512((void*)(lane + 128u), _mm512_mask_mov_epi8(b0f, k_vex, vex1));
        _mm512_store_si512((void*)(lane + 192u), _mm512_mask_mov_epi8(vex2, k_0f3a, _mm512_set1_epi8(0x3A)));
        _mm512_store_si512((void*)(lane + 256u), opcode);
        _mm512_store_si512((void*)(lane + 320u), modrm);
        _mm512_store_si512((void*)(lane + 384u), sib);
        _mm512_store_si512((void*)(lane + 448u), m_lo);
        _mm512_store_si512((void*)(lane + 512u), m_hi);

        // Offsets: 16 ops are at most 240 bytes, so the running lengths of each fit bytes.
        const __m512i len = _mm512_add_epi8(_mm512_popcnt_epi8(m_lo), _mm512_popcnt_epi8(m_hi));
        const __m512i s1 = _mm512_add_epi8(len, _mm512_bslli_epi128(len, 1));
        const __m512i s2 = _mm512_add_epi8(s1, _mm512_bslli_epi128(s1, 2));
        const __m512i s4 = _mm512_add_epi8(s2, _mm512_bslli_epi128(s2, 4));
        const __m512i ends = _mm512_add_epi8(s4, _mm512_bslli_epi128(s4, 8));
        const __m128i e0 = _mm512_castsi512_si128(ends);
        const __m128i e1 = _mm512_extracti32x4_epi32(ends, 1);
        const __m128i e2 = _mm512_extracti32x4_epi32(ends, 2);
        const __m128i e3 = _mm512_extracti32x4_epi32(ends, 3);
        const uint32_t t1 = text + (uint32_t)_mm_extract_epi8(e0, 15);
        const uint32_t t2 = t1 + (uint32_t)_mm_extract_epi8(e1, 15);
        const uint32_t t3 = t2 + (uint32_t)_mm_extract_epi8(e2, 15);
        _mm512_storeu_si512((void*)(op_off + b + 1u), _mm512_add_epi32(_mm512_cvtepu8_epi32(e0), _mm512_set1_epi32((int)text)));
        _mm512_storeu_si512((void*)(op_off + b + 17u), _mm512_add_epi32(_mm512_cvtepu8_epi32(e1), _mm512_set1_epi32((int)t1)));
        _mm512_storeu_si512((void*)(op_off + b + 33u), _mm512_add_epi32(_mm512_cvtepu8_epi32(e2), _mm512_set1_epi32((int)t2)));
        _mm512_storeu_si512((void*)(op_off + b + 49u), _mm512_add_epi32(_mm512_cvtepu8_epi32(e3), _mm512_set1_epi32((int)t3)));
        text = t3 + (uint32_t)_mm_extract_epi8(e3, 15);

        const uint64_t jcc = _mm512_cmpeq_epi8_mask(op, _mm512_set1_epi8(WF_MOP2_JCC));
        const uint64_t branches = jcc | k_label | _mm512_cmpeq_epi8_mask(op, _mm512_set1_epi8(WF_MOP2_JMP));
        const uint64_t relocated = (k_sym & ~k_label) | _mm512_cmpeq_epi8_mask(op, _mm512_set1_epi8(WF_MOP2_CALL_REL));
        w->batch_br[batch] = nbr;
        w->batch_bm[batch] = branches;
        w->batch_jm[batch] = jcc;
        w->batch_rm[batch] = relocated;
        nbr += (uint32_t)__builtin_popcountll(branches);
        nrel += (uint32_t)__builtin_popcountll(relocated);
        bad = wrong;
    }
    if (bad != 0u)
    {
        res->status = WF_ENC_ERR_OP;
        res->fail_op = b - BUSTER_WF_ENC_BATCH + (uint32_t)__builtin_ctzll(bad);
    }
    if (BUSTER_UNLIKELY(!all_scalar_isa && any_ext != 0u))
    {
        wf_opt_enc_check_scalar_isa_cold(job, res);
    }
    if (res->status == WF_ENC_OK)
    {
        // What stands after the last op, for labels at the end.
        const uint32_t batches = (n + BUSTER_WF_ENC_BATCH - 1u) / BUSTER_WF_ENC_BATCH;
        w->batch_br[batches] = nbr;
        w->batch_bm[batches] = 0u;
        res->bytes = text;
        res->branch_count = nbr;
        res->reloc_count = nrel;
    }
    return has_vec != 0u;
}

// ---------------------------------------------------------------------------
// 3. Vector instructions
// ---------------------------------------------------------------------------

// A shape's operands. Routes: bits 0 and 1 are where ModRM.reg comes from (nothing, dst, src0, idx), bits 2 and 3 a register
// ModRM.rm or the base (dst, src0, src1, idx; an index follows src0 and src1), bits 4 and 5 VEX.vvvv (nothing, dst, src0,
// src1). Classes: what ModRM.reg and a register ModRM.rm must be, and whether there is memory.
#define BUSTER_WF_VR_R_D 0x01
#define BUSTER_WF_VR_R_S0 0x02
#define BUSTER_WF_VR_R_X 0x03
#define BUSTER_WF_VR_M_D 0x00
#define BUSTER_WF_VR_M_S0 0x04
#define BUSTER_WF_VR_M_S1 0x08
#define BUSTER_WF_VR_M_X 0x0C
#define BUSTER_WF_VR_V_D 0x10
#define BUSTER_WF_VR_V_S0 0x20
#define BUSTER_WF_VR_V_S1 0x30
#define BUSTER_WF_VR_LANES 0x40 // the index is a vector
#define BUSTER_WF_VR_TIED 0x80  // dst_reg must be src0_reg
#define BUSTER_WF_VC_G 1
#define BUSTER_WF_VC_V 2
#define BUSTER_WF_VC_K 4
#define BUSTER_WF_VC(reg, rm) ((reg) | (rm) << 3)
#define BUSTER_WF_VC_MEM 0x40   // needs a memory operand
#define BUSTER_WF_VC_NOMEM 0x80 // takes none

enum WfOptViRoutes
{
    WF_VS_NONE_R = 0,
    WF_VS_UN_R = BUSTER_WF_VR_R_D | BUSTER_WF_VR_M_S0,
    WF_VS_UN_G_R = WF_VS_UN_R,
    WF_VS_UN_K_R = WF_VS_UN_R,
    WF_VS_MOV_R = WF_VS_UN_R,
    WF_VS_LOAD_R = WF_VS_UN_R,
    WF_VS_STORE_R = BUSTER_WF_VR_R_X | BUSTER_WF_VR_M_S0,
    WF_VS_BIN_R = BUSTER_WF_VR_R_D | BUSTER_WF_VR_V_S0 | BUSTER_WF_VR_M_S1,
    WF_VS_CMP_R = WF_VS_BIN_R,
    WF_VS_TRI_R = BUSTER_WF_VR_R_D | BUSTER_WF_VR_V_S1 | BUSTER_WF_VR_M_X | BUSTER_WF_VR_TIED,
    WF_VS_SHIFT_R = BUSTER_WF_VR_V_D | BUSTER_WF_VR_M_S0,
    WF_VS_NARROW_R = BUSTER_WF_VR_R_S0 | BUSTER_WF_VR_M_D,
    WF_VS_TO_G_R = WF_VS_NARROW_R,
    WF_VS_SIGNS_R = WF_VS_UN_R,
    WF_VS_GATHER_R = WF_VS_UN_R | BUSTER_WF_VR_LANES,
    WF_VS_SCATTER_R = WF_VS_STORE_R | BUSTER_WF_VR_LANES,
    WF_VS_K_MOV_R = WF_VS_UN_R,
    WF_VS_K_STORE_R = WF_VS_STORE_R,
    WF_VS_K_FROM_G_R = WF_VS_UN_R,
    WF_VS_K_TO_G_R = WF_VS_UN_R,
    WF_VS_K_UN_R = WF_VS_UN_R,
    WF_VS_K_BIN_R = WF_VS_BIN_R,
    WF_VS_K_TEST_R = BUSTER_WF_VR_R_S0 | BUSTER_WF_VR_M_S1,
};

enum WfOptViClasses
{
    WF_VS_NONE_C = BUSTER_WF_VC_NOMEM,
    WF_VS_UN_C = BUSTER_WF_VC(BUSTER_WF_VC_V, BUSTER_WF_VC_V),
    WF_VS_UN_G_C = BUSTER_WF_VC(BUSTER_WF_VC_V, BUSTER_WF_VC_G) | BUSTER_WF_VC_NOMEM,
    WF_VS_UN_K_C = BUSTER_WF_VC(BUSTER_WF_VC_V, BUSTER_WF_VC_K) | BUSTER_WF_VC_NOMEM,
    WF_VS_MOV_C = WF_VS_UN_C | BUSTER_WF_VC_NOMEM,
    WF_VS_LOAD_C = WF_VS_UN_C | BUSTER_WF_VC_MEM,
    WF_VS_STORE_C = WF_VS_LOAD_C,
    WF_VS_BIN_C = WF_VS_UN_C,
    WF_VS_CMP_C = BUSTER_WF_VC(BUSTER_WF_VC_K, BUSTER_WF_VC_V),
    WF_VS_TRI_C = WF_VS_UN_C,
    WF_VS_SHIFT_C = BUSTER_WF_VC(0, BUSTER_WF_VC_V),
    WF_VS_NARROW_C = WF_VS_UN_C,
    WF_VS_TO_G_C = WF_VS_UN_G_C,
    WF_VS_SIGNS_C = BUSTER_WF_VC(BUSTER_WF_VC_G, BUSTER_WF_VC_V) | BUSTER_WF_VC_NOMEM,
    WF_VS_GATHER_C = WF_VS_LOAD_C,
    WF_VS_SCATTER_C = WF_VS_LOAD_C,
    WF_VS_K_MOV_C = BUSTER_WF_VC(BUSTER_WF_VC_K, BUSTER_WF_VC_K),
    WF_VS_K_STORE_C = WF_VS_K_MOV_C | BUSTER_WF_VC_MEM,
    WF_VS_K_FROM_G_C = BUSTER_WF_VC(BUSTER_WF_VC_K, BUSTER_WF_VC_G) | BUSTER_WF_VC_NOMEM,
    WF_VS_K_TO_G_C = BUSTER_WF_VC(BUSTER_WF_VC_G, BUSTER_WF_VC_K) | BUSTER_WF_VC_NOMEM,
    WF_VS_K_UN_C = WF_VS_K_MOV_C | BUSTER_WF_VC_NOMEM,
    WF_VS_K_BIN_C = WF_VS_K_UN_C,
    WF_VS_K_TEST_C = WF_VS_K_UN_C,
};

// The list's other columns, one byte an instruction. The memory operand's has the masking in bits 6 and 7.
#define BUSTER_WF_VI(name, opcode, prefix, feature, vex, shape, masking, tuple, rest) [WF_VI_##name] = (uint8_t)(opcode),
BUSTER_WF_VI_TABLE(wf_enc_vi_opcode, BUSTER_WF_VI);
#undef BUSTER_WF_VI
#define BUSTER_WF_VI(name, opcode, prefix, feature, vex, shape, masking, tuple, rest) [WF_VI_##name] = (uint8_t)(shape##_R),
BUSTER_WF_VI_TABLE(wf_enc_vi_routes, BUSTER_WF_VI);
#undef BUSTER_WF_VI
#define BUSTER_WF_VI(name, opcode, prefix, feature, vex, shape, masking, tuple, rest) [WF_VI_##name] = (uint8_t)(shape##_C),
BUSTER_WF_VI_TABLE(wf_enc_vi_classes, BUSTER_WF_VI);
#undef BUSTER_WF_VI
#define BUSTER_WF_VI(name, opcode, prefix, feature, vex, shape, masking, tuple, rest) [WF_VI_##name] = (uint8_t)((tuple) | (masking) << 6),
BUSTER_WF_VI_TABLE(wf_enc_vi_memory, BUSTER_WF_VI);
#undef BUSTER_WF_VI

// An operation on masks of 1, 2, 4 and 8 bytes, by its row of enum WfOptViSize: the mandatory prefix, W in bit 2, what is
// added to the opcode in bit 3 and the feature from bit 4 on.
#define BUSTER_WF_VZ(prefix, w, add, feature) (uint8_t)((prefix) | (w) << 2 | (add) << 3 | (feature) << 4)
static const uint8_t wf_enc_vi_size[64] __attribute__((aligned(64))) = {
    [4 * WF_VZ_PLAIN] = BUSTER_WF_VZ(1, 0, 0, WF_VF_DQ),      BUSTER_WF_VZ(0, 0, 0, WF_VF_F),    BUSTER_WF_VZ(1, 1, 0, WF_VF_BW),  BUSTER_WF_VZ(0, 1, 0, WF_VF_BW),
    [4 * WF_VZ_G] = BUSTER_WF_VZ(1, 0, 0, WF_VF_DQ),          BUSTER_WF_VZ(0, 0, 0, WF_VF_F),    BUSTER_WF_VZ(3, 0, 0, WF_VF_BW),  BUSTER_WF_VZ(3, 1, 0, WF_VF_BW),
    [4 * WF_VZ_SHIFT] = BUSTER_WF_VZ(1, 0, 0, WF_VF_DQ),      BUSTER_WF_VZ(1, 1, 0, WF_VF_F),    BUSTER_WF_VZ(1, 0, 1, WF_VF_BW),  BUSTER_WF_VZ(1, 1, 1, WF_VF_BW),
    [4 * WF_VZ_DQ] = BUSTER_WF_VZ(1, 0, 0, WF_VF_DQ),         BUSTER_WF_VZ(0, 0, 0, WF_VF_DQ),   BUSTER_WF_VZ(1, 1, 0, WF_VF_BW),  BUSTER_WF_VZ(0, 1, 0, WF_VF_BW),
    [4 * WF_VZ_UNPACK] = BUSTER_WF_VZ(0, 0, 0, WF_VF_NONE),   BUSTER_WF_VZ(1, 0, 0, WF_VF_F),    BUSTER_WF_VZ(0, 0, 0, WF_VF_BW),  BUSTER_WF_VZ(0, 1, 0, WF_VF_BW),
};

// Entry INST of a table of 256 bytes; UPPER has the entries from 128 on.
static inline __attribute__((always_inline)) __m512i wf_opt_enc_by_inst(const uint8_t* table, __m512i inst, __mmask64 upper)
{
    const __m512i lo = _mm512_permutex2var_epi8(_mm512_load_si512((const void*)table), inst, _mm512_load_si512((const void*)(table + 64)));
    const __m512i hi = _mm512_permutex2var_epi8(_mm512_load_si512((const void*)(table + 128)), inst, _mm512_load_si512((const void*)(table + 192)));
    return _mm512_mask_mov_epi8(lo, upper, hi);
}

// The bytes in which a bit of WANT is not in HAVE.
static inline __attribute__((always_inline)) __mmask64 wf_opt_enc_lacks(__m512i want, __m512i have)
{
    const __m512i missing = _mm512_andnot_si512(have, want);
    return _mm512_test_epi8_mask(missing, missing);
}

// The class of each register, by its number's upper half.
static inline __attribute__((always_inline)) __m512i wf_opt_enc_class(__m512i class_of, __m512i reg)
{
    return _mm512_shuffle_epi8(class_of, _mm512_and_si512(_mm512_srli_epi16(reg, 4), _mm512_set1_epi8(0x0F)));
}

// 16 bytes that each say whether the job's processor has a feature, for a lookup by _mm512_shuffle_epi8.
static __m512i wf_opt_enc_features(uint64_t isa)
{
    uint8_t have[16] = { 0u };
    have[WF_VF_F] = (isa & BUSTER_WF_ISA_AVX512F) != 0u ? 0xFFu : 0u;
    have[WF_VF_BW] = (isa & BUSTER_WF_ISA_AVX512BW) != 0u ? 0xFFu : 0u;
    have[WF_VF_DQ] = (isa & BUSTER_WF_ISA_AVX512DQ) != 0u ? 0xFFu : 0u;
    have[WF_VF_VBMI] = (isa & BUSTER_WF_ISA_AVX512VBMI) != 0u ? 0xFFu : 0u;
    have[WF_VF_VBMI2] = (isa & BUSTER_WF_ISA_AVX512VBMI2) != 0u ? 0xFFu : 0u;
    have[WF_VF_VPCLMULQDQ] = (isa & (BUSTER_WF_ISA_AVX512F | BUSTER_WF_ISA_VPCLMULQDQ)) == (BUSTER_WF_ISA_AVX512F | BUSTER_WF_ISA_VPCLMULQDQ) ? 0xFFu : 0u;
    return _mm512_broadcast_i32x4(_mm_loadu_si128((const __m128i*)(const void*)have));
}

// The same for the VEX forms: enum WfOptViVex's features times 2, plus 1 for 32 bytes; entries 8 and 9 are vpclmulqdq.
static __m512i wf_opt_enc_vex_features(uint64_t isa)
{
    const uint8_t avx = (isa & BUSTER_WF_ISA_AVX) != 0u ? 0xFFu : 0u;
    const uint8_t avx2 = (isa & BUSTER_WF_ISA_AVX2) != 0u ? 0xFFu : 0u;
    const uint8_t fma = (isa & BUSTER_WF_ISA_FMA) != 0u ? 0xFFu : 0u;
    const uint8_t pclmul128 = (isa & BUSTER_WF_ISA_AVX) != 0u && (isa & (BUSTER_WF_ISA_PCLMUL | BUSTER_WF_ISA_VPCLMULQDQ)) != 0u ? 0xFFu : 0u;
    const uint8_t vpclmul256 = (isa & (BUSTER_WF_ISA_AVX | BUSTER_WF_ISA_VPCLMULQDQ)) == (BUSTER_WF_ISA_AVX | BUSTER_WF_ISA_VPCLMULQDQ) ? 0xFFu : 0u;
    const uint8_t have[16] = { avx, avx, avx, avx2, avx2, avx2, fma, fma, pclmul128, vpclmul256, 0u, 0u, 0u, 0u, 0u, 0u };
    return _mm512_broadcast_i32x4(_mm_loadu_si128((const __m128i*)(const void*)have));
}

// The second pass over a job with vector instructions, whose other ops wf_opt_enc_lanes has done: the vector instructions'
// bytes go into the lanes, and then every op gets its offset again.
static __attribute__((noinline)) void wf_opt_enc_vectors(const WfOptEncJob* job, WfOptEncWork* w, WfOptEncResult* res)
{
    const uint32_t n = job->op_count;
    uint32_t* const restrict op_off = w->op_off;
    const __m512i have = wf_opt_enc_features(job->isa);
    const __m512i have_vex = wf_opt_enc_vex_features(job->isa);
    const __mmask64 have_short = (job->isa & BUSTER_WF_ISA_AVX512VL) != 0u ? ~(__mmask64)0u : (__mmask64)0u;

    // Byte B of op K of 8 (two vectors) at 8 B + K.
    const __m512i columns = _mm512_add_epi8(_mm512_set1_epi64(INT64_C(0x7060504030201000)),
                                            _mm512_mullo_epi64(_mm512_setr_epi64(0, 1, 2, 3, 4, 5, 6, 7), _mm512_set1_epi64(INT64_C(0x0101010101010101))));
    const __m512i even32 = _mm512_setr_epi32(0, 2, 4, 6, 8, 10, 12, 14, 16, 18, 20, 22, 24, 26, 28, 30);
    // By a width's upper half: the bit that says in a prefix that there is a form of this length. By its lower half: a mask's
    // size as a power of two, or 0x80.
    const __m512i length_bit = _mm512_broadcast_i32x4(_mm_setr_epi8(0, WF_VP_16, WF_VP_32, 0, (char)WF_VP_64, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0));
    const __m512i mask_size = _mm512_broadcast_i32x4(_mm_setr_epi8(-128, 0, 1, -128, 2, -128, -128, -128, 3, -128, -128, -128, -128, -128, -128, -128));
    // By a register's upper half: its class, one bit.
    const __m512i class_of = _mm512_broadcast_i32x4(_mm_setr_epi8(BUSTER_WF_VC_G, BUSTER_WF_VC_V, BUSTER_WF_VC_K, BUSTER_WF_VC_V, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0));
    const __m512i zero = _mm512_setzero_si512();
    const __m512i b01 = _mm512_set1_epi8(0x01);
    const __m512i b02 = _mm512_set1_epi8(0x02);
    const __m512i b03 = _mm512_set1_epi8(0x03);
    const __m512i b04 = _mm512_set1_epi8(0x04);
    const __m512i b05 = _mm512_set1_epi8(0x05);
    const __m512i b07 = _mm512_set1_epi8(0x07);
    const __m512i b08 = _mm512_set1_epi8(0x08);
    const __m512i b0f = _mm512_set1_epi8(0x0F);
    const __m512i b10 = _mm512_set1_epi8(0x10);
    const __m512i b20 = _mm512_set1_epi8(0x20);
    const __m512i b28 = _mm512_set1_epi8(0x28);
    const __m512i b38 = _mm512_set1_epi8(0x38);
    const __m512i b40 = _mm512_set1_epi8(0x40);
    const __m512i b60 = _mm512_set1_epi8(0x60);
    const __m512i b80 = _mm512_set1_epi8((char)0x80);
    const __m512i bc0 = _mm512_set1_epi8((char)0xC0);
    const __m512i bf8 = _mm512_set1_epi8((char)0xF8);

    WfOptPhysMop last[BUSTER_WF_ENC_BATCH] __attribute__((aligned(64)));
    int32_t scaled[BUSTER_WF_ENC_BATCH] __attribute__((aligned(64)));
    uint32_t text = 0u;
    uint32_t nrel = 0u;
    uint64_t bad = 0u;
    uint32_t b = 0u;
    for (; b < n && bad == 0u; b += BUSTER_WF_ENC_BATCH)
    {
        const uint32_t batch = b / BUSTER_WF_ENC_BATCH;
        uint8_t* const lane = w->lanes + (size_t)batch * BUSTER_WF_ENC_LANE_BYTES;
        uint8_t* const tails = lane + BUSTER_WF_ENC_LANE_COLUMNS * 64u;
        __m512i m_lo = _mm512_load_si512((const void*)(lane + 448u));
        __m512i m_hi = _mm512_load_si512((const void*)(lane + 512u));
        const __mmask64 k_vi = w->batch_vm[batch];
        if (k_vi != 0u)
        {
            const WfOptPhysMop* src = job->ops + b;
            if (n - b < BUSTER_WF_ENC_BATCH)
            {
                memset(last, 0, sizeof(last));
                memcpy(last, src, (size_t)(n - b) * sizeof(WfOptPhysMop));
                src = last;
            }
            __m512i col[8];
            for (uint32_t k = 0u; k < 8u; k += 1u)
            {
                col[k] = _mm512_permutex2var_epi8(_mm512_loadu_si512((const void*)(src + 8u * k)), columns, _mm512_loadu_si512((const void*)(src + 8u * k + 4u)));
            }
            wf_opt_enc_transpose(col);
            const __m512i width = col[1];
            const __m512i cs = col[2];
            const __m512i flags = col[3];
            const __m512i inst = _mm512_ternarylogic_epi32(bc0, cs, col[0], 0xCA);
            const __mmask64 upper = _mm512_movepi8_mask(inst);
            const __m512i opcodes = wf_opt_enc_by_inst(wf_enc_vi_opcode, inst, upper);
            const __m512i prefix = wf_opt_enc_by_inst(wf_vi_prefix, inst, upper);
            const __m512i vex = wf_opt_enc_by_inst(wf_vi_vex, inst, upper);
            const __m512i routes = wf_opt_enc_by_inst(wf_enc_vi_routes, inst, upper);
            const __m512i classes = wf_opt_enc_by_inst(wf_enc_vi_classes, inst, upper);
            const __m512i memory = wf_opt_enc_by_inst(wf_enc_vi_memory, inst, upper);
            const __m512i rest = wf_opt_enc_by_inst(wf_vi_rest, inst, upper);

            const __mmask64 k_mem = _mm512_mask_test_epi8_mask(k_vi, flags, b02);
            const __mmask64 k_sym = _mm512_mask_test_epi8_mask(k_mem, flags, b04);
            const __mmask64 k_not_reg = _mm512_mask_test_epi8_mask(k_mem, flags, b08);
            const __mmask64 k_tpoff = k_sym & k_not_reg;
            const __mmask64 k_rip = k_sym & ~k_tpoff;
            const __mmask64 k_frame = k_not_reg & ~k_tpoff;
            const __mmask64 k_repeat = _mm512_test_epi8_mask(flags, b01);
            const __mmask64 k_imm = _mm512_test_epi8_mask(rest, b10);
            const __mmask64 k_lanes = _mm512_test_epi8_mask(routes, b40);

            // The operands. An instruction whose result is a register in ModRM.rm stores the value in idx instead when there is
            // a memory operand, at src0 and src1. An operand that isn't there is 0x80.
            const __m512i dst = _mm512_min_epu8(col[4], b80);
            const __m512i src0 = _mm512_min_epu8(col[5], b80);
            const __m512i src1 = _mm512_min_epu8(col[6], b80);
            const __m512i idx = _mm512_min_epu8(col[7], b80);
            const __mmask64 k_r0 = _mm512_test_epi8_mask(routes, b01);
            const __mmask64 k_r1 = _mm512_test_epi8_mask(routes, b02);
            const __mmask64 k_m0 = _mm512_test_epi8_mask(routes, b04);
            const __mmask64 k_m1 = _mm512_test_epi8_mask(routes, b08);
            const __mmask64 k_v0 = _mm512_test_epi8_mask(routes, b10);
            const __mmask64 k_v1 = _mm512_test_epi8_mask(routes, b20);
            const __mmask64 k_to_mem = k_mem & ~(k_m0 | k_m1);
            const __mmask64 k_no_reg = ~(k_r0 | k_r1);
            __m512i reg = _mm512_mask_blend_epi8(k_r1, _mm512_maskz_mov_epi8(k_r0, dst), _mm512_mask_blend_epi8(k_r0, src0, idx));
            reg = _mm512_mask_mov_epi8(reg, k_to_mem, idx);
            __m512i rm = _mm512_mask_blend_epi8(k_m1, _mm512_mask_blend_epi8(k_m0 | k_to_mem, dst, src0), _mm512_mask_blend_epi8(k_m0, src1, idx));
            __m512i vvvv = _mm512_mask_blend_epi8(k_v1, _mm512_maskz_mov_epi8(k_v0, dst), _mm512_mask_blend_epi8(k_v0, src0, src1));
            const __m512i index = _mm512_mask_blend_epi8(k_m1, src1, _mm512_mask_blend_epi8(k_m0, idx, b80));
            const __mmask64 k_no_base = _mm512_mask_test_epi8_mask(k_tpoff, rm, b80);
            const __m512i base = _mm512_mask_mov_epi8(rm, k_rip | k_frame | k_no_base, b05);
            const __mmask64 k_index = _mm512_mask_testn_epi8_mask(k_mem, index, b80);

            // Register classes. The numbers 40 to 47 have a mask's upper half, and are none.
            const __mmask64 k_masks = _mm512_testn_epi8_mask(prefix, _mm512_set1_epi8((char)WF_VP_ALL)) & _mm512_testn_epi8_mask(vex, b60);
            const __m512i want_v = _mm512_mask_blend_epi8(k_masks, _mm512_set1_epi8(BUSTER_WF_VC_V), _mm512_set1_epi8(BUSTER_WF_VC_K));
            const __m512i want_index = _mm512_mask_blend_epi8(k_lanes, _mm512_set1_epi8(BUSTER_WF_VC_G), _mm512_set1_epi8(BUSTER_WF_VC_V));
            uint64_t wrong = wf_opt_enc_lacks(_mm512_and_si512(classes, b07), wf_opt_enc_class(class_of, reg));
            wrong |= ~k_mem & wf_opt_enc_lacks(_mm512_and_si512(_mm512_srli_epi16(classes, 3), b07), wf_opt_enc_class(class_of, rm));
            wrong |= (k_v0 | k_v1) & wf_opt_enc_lacks(want_v, wf_opt_enc_class(class_of, vvvv));
            wrong |= k_index & wf_opt_enc_lacks(want_index, wf_opt_enc_class(class_of, index));
            wrong |= _mm512_mask_cmpneq_epi8_mask(k_mem, _mm512_and_si512(base, _mm512_set1_epi8((char)0xF0)), zero);
            wrong |= _mm512_cmpeq_epi8_mask(_mm512_and_si512(dst, bf8), b28) | _mm512_cmpeq_epi8_mask(_mm512_and_si512(src0, bf8), b28);
            wrong |= _mm512_cmpeq_epi8_mask(_mm512_and_si512(src1, bf8), b28) | _mm512_cmpeq_epi8_mask(_mm512_and_si512(idx, bf8), b28);

            // Memory where there is none, or none where it is needed; an index that can't be; an immediate where the symbol is;
            // and an instruction that overwrites its first operand in another register.
            wrong |= _mm512_test_epi8_mask(classes, _mm512_mask_blend_epi8(k_mem, b40, b80));
            wrong |= _mm512_mask_cmpeq_epi8_mask(k_index & ~k_lanes, index, b04) | (k_rip & k_index) | (k_lanes & ~k_index) | (k_sym & k_imm);
            wrong |= _mm512_mask_cmpneq_epi8_mask(_mm512_movepi8_mask(routes), dst, src0);
            wrong |= _mm512_testn_epi8_mask(classes, classes); // a number past the list's end

            // Masks. A gather's destination is not its index.
            const __m512i mask_reg = _mm512_and_si512(cs, b07);
            const __m512i masking = _mm512_and_si512(_mm512_srli_epi16(memory, 6), b03);
            const __mmask64 k_masked = _mm512_test_epi8_mask(cs, b07);
            const __mmask64 k_zero = _mm512_test_epi8_mask(cs, b08);
            const __mmask64 k_needed = _mm512_cmpeq_epi8_mask(masking, b02);
            const __mmask64 k_never = _mm512_cmpeq_epi8_mask(masking, b03);
            wrong |= (k_zero & (~k_masked | k_to_mem | _mm512_test_epi8_mask(masking, masking))) | (k_needed & ~k_masked) | (k_never & k_masked);
            wrong |= _mm512_mask_cmpeq_epi8_mask(k_lanes & ~k_r1, reg, index);
            wrong |= k_repeat & (~k_mem | _mm512_testn_epi8_mask(memory, b20));

            // Which forms there are, by the length and the processor, and by the operands: VEX has no mask, no repeated element,
            // no register from 16 on and no shift of memory by an immediate.
            const __m512i length = _mm512_mask_mov_epi8(zero, _mm512_testn_epi8_mask(width, b0f), _mm512_shuffle_epi8(length_bit, _mm512_and_si512(_mm512_srli_epi16(width, 4), b0f)));
            const __m512i size = _mm512_shuffle_epi8(mask_size, _mm512_min_epu8(width, b0f));
            const __m512i sized = _mm512_permutexvar_epi8(_mm512_ternarylogic_epi32(_mm512_slli_epi16(_mm512_and_si512(rest, b07), 2), size, b03, 0xF8), _mm512_load_si512((const void*)wf_enc_vi_size));
            const __mmask64 k_32 = _mm512_test_epi8_mask(length, b40);
            const __m512i evex_feat = _mm512_and_si512(_mm512_srli_epi16(rest, 5), b07);
            const __m512i vex_family = _mm512_slli_epi16(_mm512_and_si512(vex, b03), 1);
            __m512i vex_feature = _mm512_mask_add_epi8(vex_family, k_32, vex_family, b01);
            vex_feature = _mm512_mask_add_epi8(vex_feature, _mm512_cmpeq_epi8_mask(evex_feat, _mm512_set1_epi8(WF_VF_VPCLMULQDQ)), vex_feature, b08);
            // Bit 4 of these is the fifth bit of a vector register's own number.
            const __m512i high_reg = _mm512_and_si512(reg, _mm512_srli_epi16(reg, 1));
            const __m512i high_rm = _mm512_and_si512(rm, _mm512_srli_epi16(rm, 1));
            const __m512i high_v = _mm512_and_si512(vvvv, _mm512_srli_epi16(vvvv, 1));
            const __m512i high_index = _mm512_and_si512(index, _mm512_srli_epi16(index, 1));
            const __mmask64 k_high_rm = _mm512_mask_test_epi8_mask(~k_mem, high_rm, b10);
            const __mmask64 k_high_index = _mm512_mask_test_epi8_mask(k_mem, high_index, b10);
            const __mmask64 k_shift_mem = k_mem & k_v0 & ~k_v1;
            const __mmask64 k_wide_only = k_masked | k_zero | k_repeat | _mm512_test_epi8_mask(high_reg, b10) | k_high_rm |
                                          _mm512_test_epi8_mask(high_v, b10) | k_high_index | k_shift_mem;
            const __mmask64 k_has_vex = _mm512_test_epi8_mask(_mm512_and_si512(vex, b60), length) & _mm512_test_epi8_mask(_mm512_shuffle_epi8(have_vex, vex_feature), b80);
            const __mmask64 k_has_mask_op = k_masks & _mm512_testn_epi8_mask(size, b80) &
                                            _mm512_test_epi8_mask(_mm512_shuffle_epi8(have, _mm512_and_si512(_mm512_srli_epi16(sized, 4), b0f)), b80);
            const __mmask64 k_shorter = _mm512_mask_testn_epi8_mask(_mm512_test_epi8_mask(prefix, b80), length, b80);
            const __mmask64 k_can_evex = _mm512_test_epi8_mask(_mm512_and_si512(prefix, _mm512_set1_epi8((char)WF_VP_ALL)), length) &
                                         _mm512_test_epi8_mask(_mm512_shuffle_epi8(have, evex_feat), b80) & (have_short | ~k_shorter);
            const __mmask64 k_can_vex = (k_has_vex & ~k_wide_only) | k_has_mask_op;

            // The displacement, and what is left of it in units of an EVEX memory operand.
            __m512i tail[8];
            __m512i disp[4];
            __m512i units[4];
            __mmask16 whole[4];
            for (uint32_t k = 0u; k < 8u; k += 1u)
            {
                tail[k] = _mm512_load_si512((const void*)(tails + (size_t)k * 64u));
            }
            const __m512i w_evex = _mm512_and_si512(prefix, b10);
            const __m512i length_log = _mm512_and_si512(_mm512_srli_epi16(length, 6), b03);
            __m512i unit = _mm512_and_si512(memory, b0f);
            unit = _mm512_mask_add_epi8(unit, _mm512_test_epi8_mask(memory, b10), unit, length_log);
            unit = _mm512_mask_mov_epi8(unit, k_repeat, _mm512_or_si512(b02, _mm512_srli_epi16(w_evex, 4)));
            const __m128i unit_of[4] = { _mm512_castsi512_si128(unit), _mm512_extracti32x4_epi32(unit, 1), _mm512_extracti32x4_epi32(unit, 2), _mm512_extracti32x4_epi32(unit, 3) };
            for (uint32_t k = 0u; k < 4u; k += 1u)
            {
                const __m512i count = _mm512_cvtepu8_epi32(unit_of[k]);
                disp[k] = _mm512_permutex2var_epi32(tail[2u * k], even32, tail[2u * k + 1u]);
                units[k] = _mm512_srav_epi32(disp[k], count);
                whole[k] = _mm512_cmpeq_epi32_mask(_mm512_sllv_epi32(units[k], count), disp[k]);
                _mm512_store_si512((void*)(scaled + 16u * k), units[k]);
            }
            const __m512i base7 = _mm512_and_si512(base, b07);
            const __mmask64 k_disp0 = wf_opt_enc_mask(_mm512_testn_epi32_mask(disp[0], disp[0]), _mm512_testn_epi32_mask(disp[1], disp[1]), _mm512_testn_epi32_mask(disp[2], disp[2]), _mm512_testn_epi32_mask(disp[3], disp[3]));
            const __mmask64 k_d0 = _mm512_mask_cmpneq_epi8_mask(k_mem & k_disp0 & ~k_tpoff, base7, b05);
            const __mmask64 k_vex_d8 = k_mem & wf_opt_enc_fits8(disp) & ~(k_d0 | k_sym);
            const __mmask64 k_evex_d8 = k_mem & wf_opt_enc_fits8(units) & wf_opt_enc_mask(whole[0], whole[1], whole[2], whole[3]) & ~(k_d0 | k_sym);

            // EVEX where VEX can't be, and where its shorter displacement outweighs its longer prefix.
            const __mmask64 k_evex = ~k_can_vex | (k_can_evex & k_evex_d8 & ~k_vex_d8);
            wrong |= k_evex & ~k_can_evex;
            const __mmask64 k_d8 = (k_evex & k_evex_d8) | (~k_evex & k_vex_d8);
            const __mmask64 k_d32 = k_mem & ~(k_d0 | k_d8);
            const __mmask64 k_sib = ((k_index | _mm512_mask_cmpeq_epi8_mask(k_mem, base7, b04)) & ~k_rip) | k_no_base;

            // The prefix's fields.
            __m512i pp = _mm512_and_si512(_mm512_srli_epi16(_mm512_mask_blend_epi8(k_evex, vex, prefix), 2), b03);
            pp = _mm512_mask_mov_epi8(pp, k_masks, _mm512_and_si512(sized, b03));
            __mmask64 k_w = (k_evex & _mm512_test_epi8_mask(prefix, b10)) | (~k_evex & _mm512_test_epi8_mask(vex, b10));
            k_w = (k_w & ~k_masks) | (k_masks & _mm512_test_epi8_mask(sized, b04));
            const __m512i map = _mm512_and_si512(prefix, b03);

            // Two sources trade places, and a move becomes its other form, where that saves VEX a byte: the two-byte prefix has
            // no bit for a register ModRM.rm from 8 on.
            const __mmask64 k_two = ~(k_evex | k_w) & _mm512_cmpeq_epi8_mask(map, b01);
            const __mmask64 k_high_m = _mm512_mask_test_epi8_mask(k_two & ~k_mem, rm, b08);
            const __mmask64 k_swap = _mm512_mask_testn_epi8_mask(k_high_m & _mm512_movepi8_mask(vex), vvvv, b08);
            const __mmask64 k_turn = _mm512_mask_testn_epi8_mask(_mm512_mask_cmpeq_epi8_mask(k_high_m, classes, _mm512_set1_epi8((char)WF_VS_MOV_C)), reg, b08);
            const __m512i old_rm = rm;
            rm = _mm512_mask_mov_epi8(_mm512_mask_mov_epi8(rm, k_swap, vvvv), k_turn, reg);
            vvvv = _mm512_mask_mov_epi8(vvvv, k_swap, old_rm);
            reg = _mm512_mask_mov_epi8(reg, k_turn, old_rm);
            __m512i opcode = _mm512_mask_add_epi8(opcodes, k_turn, opcodes, b10);
            opcode = _mm512_mask_add_epi8(opcode, k_masks & _mm512_test_epi8_mask(sized, b08), opcode, b01);

            // The bits of registers, as EVEX's first byte has them: R, X, B and the reg field's fifth. All are stored inverted.
            const __m512i low_rm = _mm512_mask_mov_epi8(rm, k_mem, base);
            __m512i rxb = _mm512_ternarylogic_epi32(_mm512_slli_epi16(_mm512_and_si512(reg, b08), 4), _mm512_slli_epi16(_mm512_and_si512(low_rm, b08), 2), _mm512_and_si512(high_reg, b10), 0xFE);
            rxb = _mm512_mask_add_epi8(rxb, _mm512_mask_test_epi8_mask(k_index, index, b08) | k_high_rm, rxb, b40);
            const __mmask64 k_short_vex = k_two & _mm512_testn_epi8_mask(rxb, b60);
            const __m512i nv = _mm512_slli_epi16(_mm512_andnot_si512(vvvv, b0f), 3);
            const __m512i evex1 = _mm512_or_si512(_mm512_xor_si512(rxb, _mm512_set1_epi8((char)0xF0)), map);
            const __m512i vex1 = _mm512_or_si512(_mm512_xor_si512(rxb, _mm512_set1_epi8((char)0xE0)), map);
            const __m512i w_bit = _mm512_maskz_mov_epi8(k_w, b80);
            const __m512i evex2 = _mm512_ternarylogic_epi32(_mm512_or_si512(nv, w_bit), pp, b04, 0xFE);
            const __mmask64 k_high_v = _mm512_test_epi8_mask(high_v, b10) | k_high_index;
            __m512i evex3 = _mm512_ternarylogic_epi32(_mm512_slli_epi16(_mm512_and_si512(cs, b08), 4), _mm512_slli_epi16(length_log, 5), mask_reg, 0xFE);
            evex3 = _mm512_mask_add_epi8(evex3, k_repeat, evex3, b10);
            evex3 = _mm512_mask_add_epi8(evex3, ~k_high_v, evex3, b08);
            const __mmask64 k_long = (k_32 & ~k_masks) | (k_masks & _mm512_test_epi8_mask(rest, b08));
            const __m512i vex2 = _mm512_ternarylogic_epi32(nv, pp, _mm512_maskz_mov_epi8(k_long, b04), 0xFE);
            const __m512i vex_r = _mm512_andnot_si512(rxb, b80);

            // ModRM and SIB.
            __m512i mod = _mm512_mask_mov_epi8(bc0, k_mem, zero);
            mod = _mm512_mask_mov_epi8(mod, k_d8, b40);
            mod = _mm512_mask_mov_epi8(mod, k_d32 & ~(k_rip | k_no_base), b80);
            const __m512i reg3 = _mm512_and_si512(_mm512_slli_epi16(_mm512_and_si512(_mm512_mask_blend_epi8(k_no_reg, reg, rest), b07), 3), b38);
            const __m512i rm3 = _mm512_and_si512(low_rm, b07);
            const __m512i modrm = _mm512_ternarylogic_epi32(mod, reg3, _mm512_mask_mov_epi8(rm3, k_sib, b04), 0xFE);
            const __m512i index3 = _mm512_mask_mov_epi8(b20, k_index, _mm512_and_si512(_mm512_slli_epi16(index, 3), b38));
            const __m512i scale = _mm512_maskz_mov_epi8(k_index, _mm512_and_si512(_mm512_slli_epi16(cs, 2), bc0));
            const __m512i sib = _mm512_ternarylogic_epi32(scale, index3, base7, 0xFE);

            // The bytes there are, and the lanes.
            const __mmask64 k_modrm = _mm512_test_epi8_mask(classes, _mm512_set1_epi8(0x3F));
            __m512i head = _mm512_mask_blend_epi8(k_short_vex, _mm512_set1_epi8(0x1E), _mm512_set1_epi8(0x1C));
            head = _mm512_mask_mov_epi8(head, k_evex, _mm512_set1_epi8(0x1F));
            head = _mm512_mask_add_epi8(head, k_modrm, head, b20);
            head = _mm512_mask_add_epi8(head, k_sib, head, b40);
            __m512i end = _mm512_maskz_mov_epi8(k_imm, _mm512_mask_blend_epi8(k_mem, b01, b10));
            end = _mm512_mask_add_epi8(end, k_d8, end, b01);
            end = _mm512_mask_add_epi8(end, k_d32, end, b0f);
            m_lo = _mm512_mask_mov_epi8(m_lo, k_vi, head);
            m_hi = _mm512_mask_mov_epi8(m_hi, k_vi, end);
            const __m512i bytes[7] = {
                _mm512_set1_epi8(0x62),
                _mm512_mask_blend_epi8(k_evex, _mm512_set1_epi8((char)0xC4), evex1),
                _mm512_mask_mov_epi8(_mm512_mask_blend_epi8(k_evex, vex1, evex2), k_short_vex, _mm512_set1_epi8((char)0xC5)),
                _mm512_mask_blend_epi8(k_evex, _mm512_or_si512(vex2, _mm512_mask_blend_epi8(k_short_vex, w_bit, vex_r)), evex3),
                opcode,
                modrm,
                sib,
            };
            for (uint32_t c = 0u; c < 7u; c += 1u)
            {
                uint8_t* const at = lane + (size_t)c * 64u;
                _mm512_store_si512((void*)at, _mm512_mask_mov_epi8(_mm512_load_si512((const void*)at), k_vi, bytes[c]));
            }
            _mm512_store_si512((void*)(lane + 448u), m_lo);
            _mm512_store_si512((void*)(lane + 512u), m_hi);
            const uint64_t shortened = k_vi & k_evex & k_d8;
            for (uint32_t k = 0u; k < 8u && shortened != 0u; k += 1u)
            {
                const __mmask16 low = (__mmask16)_pdep_u32((uint32_t)(shortened >> (8u * k)) & 0xFFu, 0x5555u);
                const __m512i in_units = _mm512_cvtepu32_epi64(_mm256_load_si256((const __m256i*)(const void*)(scaled + 8u * k)));
                _mm512_store_si512((void*)(tails + (size_t)k * 64u), _mm512_mask_mov_epi32(tail[k], low, in_units));
            }
            w->batch_rm[batch] |= k_vi & k_sym;
            nrel += (uint32_t)__builtin_popcountll(k_vi & k_sym);
            bad = wrong & k_vi;
        }

        // Offsets, as in the loop above.
        const __m512i len = _mm512_add_epi8(_mm512_popcnt_epi8(m_lo), _mm512_popcnt_epi8(m_hi));
        const __m512i s1 = _mm512_add_epi8(len, _mm512_bslli_epi128(len, 1));
        const __m512i s2 = _mm512_add_epi8(s1, _mm512_bslli_epi128(s1, 2));
        const __m512i s4 = _mm512_add_epi8(s2, _mm512_bslli_epi128(s2, 4));
        const __m512i ends = _mm512_add_epi8(s4, _mm512_bslli_epi128(s4, 8));
        const __m128i sixteen[4] = { _mm512_castsi512_si128(ends), _mm512_extracti32x4_epi32(ends, 1), _mm512_extracti32x4_epi32(ends, 2), _mm512_extracti32x4_epi32(ends, 3) };
        for (uint32_t k = 0u; k < 4u; k += 1u)
        {
            _mm512_storeu_si512((void*)(op_off + b + 16u * k + 1u), _mm512_add_epi32(_mm512_cvtepu8_epi32(sixteen[k]), _mm512_set1_epi32((int)text)));
            text += (uint32_t)_mm_extract_epi8(sixteen[k], 15);
        }
    }
    if (bad != 0u)
    {
        res->status = WF_ENC_ERR_OP;
        res->fail_op = b - BUSTER_WF_ENC_BATCH + (uint32_t)__builtin_ctzll(bad);
    }
    else
    {
        res->bytes = text;
        res->reloc_count += nrel;
    }
}

// ---------------------------------------------------------------------------
// 4. Branch relaxation and canonical Zen 5 code alignment
// ---------------------------------------------------------------------------

// Branches before op at.
static inline uint32_t wf_opt_enc_rank(const WfOptEncWork* w, uint32_t at)
{
    const uint32_t batch = at / BUSTER_WF_ENC_BATCH;
    const uint64_t before = _bzhi_u64(w->batch_bm[batch], at & (BUSTER_WF_ENC_BATCH - 1u));
    return w->batch_br[batch] + (uint32_t)__builtin_popcountll(before);
}

// Number of alignment directives with op_idx <= at (pads that precede op at); branchless lower-bound avoids Zen 5 bmiss.
static inline uint32_t wf_opt_enc_align_le(const WfOptEncAlign* aligns, uint32_t align_count, uint32_t at)
{
    uint32_t base = 0u;
    uint32_t len = align_count;
    while (len > 1u)
    {
        const uint32_t half = len >> 1;
        base = aligns[base + half].op_idx <= at ? base + half : base;
        len -= half;
    }
    return base + (align_count != 0u && aligns[base].op_idx <= at ? 1u : 0u);
}

// Validates that alignment directives are strictly sorted by op_idx and within bounds.
static bool wf_opt_enc_validate_aligns(const WfOptEncJob* job, uint32_t* fail_op)
{
    bool ok = job->aligns != NULL;
    uint32_t bad_at = 0u;
    for (uint32_t j = 0u; j < job->align_count && ok; j += 1u)
    {
        const WfOptEncAlign* const a = &job->aligns[j];
        const bool sorted = j == 0u || a->op_idx > job->aligns[j - 1u].op_idx;
        const bool in_range = a->op_idx <= job->op_count && a->align_log2 >= 1u && a->align_log2 <= 7u;
        const bool span_ok = a->span_op == 0u || (a->span_op > a->op_idx && a->span_op <= job->op_count);
        if (!sorted || !in_range || !span_ok)
        {
            ok = false;
            bad_at = a->op_idx <= job->op_count ? a->op_idx : 0u;
        }
    }
    *fail_op = bad_at;
    return ok;
}

// The final start offset of op at (and of a label at op at; op_count is the end).
static inline uint32_t wf_opt_enc_offset(const WfOptEncJob* job, const WfOptEncWork* w, uint32_t at, uint32_t long_branches, bool has_align)
{
    uint32_t off = w->op_off[at];
    if (long_branches != 0u)
    {
        off += w->br_cum[wf_opt_enc_rank(w, at)];
    }
    if (has_align)
    {
        off += w->align_cum[wf_opt_enc_align_le(job->aligns, job->align_count, at)];
    }
    return off;
}

// Resolves nested conditional alignment spans [op_idx, span_op) using final padded byte lengths (including inner
// alignment NOPs strictly inside (op_idx, span_op)). Each conditional directive's state moves monotonically
// 0 -> 1 -> 2 (or 0 -> 2), guaranteeing termination in at most 2 * align_count + 1 passes and ensuring every
// padded conditional directive fits inside a single (1u << align_log2)-byte boundary after nested padding.
static __attribute__((noinline)) uint32_t wf_opt_enc_eval_aligns_nested(const WfOptEncJob* job, WfOptEncWork* w, bool has_long)
{
    const uint32_t ac = job->align_count;
    const WfOptEncAlign* const aligns = job->aligns;
    uint8_t* const state = w->align_state;
    uint32_t cum = 0u;
    memset(state, 0, ac);
    bool changed = true;
    while (changed)
    {
        cum = 0u;
        w->align_cum[0] = 0u;
        for (uint32_t j = 0u; j < ac; j += 1u)
        {
            const uint32_t op_i = aligns[j].op_idx;
            const uint32_t align = UINT32_C(1) << aligns[j].align_log2;
            const uint32_t base_off = w->op_off[op_i] + (has_long ? w->br_cum[wf_opt_enc_rank(w, op_i)] : 0u);
            const uint32_t sec_off = job->text_base + base_off + cum;
            const uint32_t rem = sec_off & (align - 1u);
            const uint32_t need = rem == 0u ? 0u : align - rem;
            uint32_t pad = need;
            if (aligns[j].span_op != 0u)
            {
                if (state[j] == 2u)
                {
                    pad = 0u;
                }
                else if (state[j] == 0u)
                {
                    const uint32_t span_op = aligns[j].span_op;
                    const uint32_t span_end = w->op_off[span_op] + (has_long ? w->br_cum[wf_opt_enc_rank(w, span_op)] : 0u);
                    const uint32_t raw_span = span_end - base_off;
                    if (raw_span == 0u || raw_span > align || rem + raw_span <= align)
                    {
                        pad = 0u;
                    }
                }
            }
            if (aligns[j].max_pad != 0u && pad > (uint32_t)aligns[j].max_pad)
            {
                pad = 0u;
            }
            w->align_pad[j] = (uint8_t)pad;
            cum += pad;
            w->align_cum[j + 1u] = cum;
        }
        changed = false;
        for (uint32_t j = 0u; j < ac; j += 1u)
        {
            if (aligns[j].span_op != 0u)
            {
                const uint32_t op_i = aligns[j].op_idx;
                const uint32_t span_op = aligns[j].span_op;
                const uint32_t align = UINT32_C(1) << aligns[j].align_log2;
                const uint32_t base_off = w->op_off[op_i] + (has_long ? w->br_cum[wf_opt_enc_rank(w, op_i)] : 0u);
                const uint32_t span_end = w->op_off[span_op] + (has_long ? w->br_cum[wf_opt_enc_rank(w, span_op)] : 0u);
                const uint32_t end_k = wf_opt_enc_align_le(aligns, ac, span_op - 1u);
                const uint32_t inner_pad = w->align_cum[end_k] - w->align_cum[j + 1u];
                const uint32_t final_span = (span_end - base_off) + inner_pad;
                const uint32_t sec_off = job->text_base + base_off + w->align_cum[j];
                const uint32_t rem = sec_off & (align - 1u);
                const uint32_t need = rem == 0u ? 0u : align - rem;
                const bool fits_max = aligns[j].max_pad == 0u || need <= (uint32_t)aligns[j].max_pad;
                if (w->align_pad[j] != 0u)
                {
                    if (final_span == 0u || final_span > align)
                    {
                        state[j] = 2u;
                        changed = true;
                    }
                }
                else if (state[j] == 0u && final_span != 0u && final_span <= align && rem + final_span > align && need != 0u && fits_max)
                {
                    state[j] = 1u;
                    changed = true;
                }
            }
        }
    }
    return cum;
}

// Evaluates canonical Zen 5 alignment padding for the current branch-growth table.
static uint32_t wf_opt_enc_eval_aligns(const WfOptEncJob* job, WfOptEncWork* w, bool has_long)
{
    const uint32_t ac = job->align_count;
    const WfOptEncAlign* const aligns = job->aligns;
    uint32_t cum = 0u;
    bool has_nested_span = false;
    w->align_cum[0] = 0u;
    for (uint32_t j = 0u; j < ac; j += 1u)
    {
        const uint32_t op_i = aligns[j].op_idx;
        const uint32_t align = UINT32_C(1) << aligns[j].align_log2;
        const uint32_t base_off = w->op_off[op_i] + (has_long ? w->br_cum[wf_opt_enc_rank(w, op_i)] : 0u);
        const uint32_t sec_off = job->text_base + base_off + cum;
        const uint32_t rem = sec_off & (align - 1u);
        uint32_t pad = rem == 0u ? 0u : align - rem;
        const uint32_t span_op = aligns[j].span_op;
        if (span_op != 0u)
        {
            const uint32_t span_end = w->op_off[span_op] + (has_long ? w->br_cum[wf_opt_enc_rank(w, span_op)] : 0u);
            const uint32_t span_bytes = span_end - base_off;
            if (BUSTER_UNLIKELY(span_bytes <= align && j + 1u < ac && aligns[j + 1u].op_idx < span_op))
            {
                has_nested_span = true;
            }
            pad = (span_bytes != 0u && span_bytes <= align && rem + span_bytes > align) ? pad : 0u;
        }
        const uint32_t max_pad = aligns[j].max_pad;
        pad = (max_pad == 0u || pad <= max_pad) ? pad : 0u;
        w->align_pad[j] = (uint8_t)pad;
        cum += pad;
        w->align_cum[j + 1u] = cum;
    }
    if (BUSTER_UNLIKELY(has_nested_span))
    {
        cum = wf_opt_enc_eval_aligns_nested(job, w, has_long);
    }
    return cum;
}

_Static_assert((WF_MOP2_JMP & 0x81u) == 0u && (WF_MOP2_JCC & 0x81u) == 1u && (WF_MACH_LEA_LABEL & 0x80u) != 0u,
               "branch growth bit formula requires JMP even <128, JCC odd <128, LEA_LABEL >=128");

// Cold aligned-job branch scan (align_count != 0): stores exact op indices in br_op for alignment-coupled relaxation.
static __attribute__((noinline)) uint32_t wf_opt_enc_branches_aligned(const WfOptEncJob* job, WfOptEncWork* w)
{
    const WfOptPhysMop* const restrict ops = job->ops;
    const uint32_t* const restrict label_op = job->label_op;
    const uint32_t* const restrict op_off = w->op_off;
    uint8_t* const restrict br_grow = w->br_grow;
    const uint32_t label_count = job->label_count;
    const uint32_t n = job->op_count;
    uint32_t failed = UINT32_MAX;
    uint32_t k = 0u;
    for (uint32_t b = 0u; b < n; b += BUSTER_WF_ENC_BATCH)
    {
        uint64_t left = w->batch_bm[b / BUSTER_WF_ENC_BATCH];
        while (left != 0u)
        {
            const uint32_t bit = (uint32_t)__builtin_ctzll(left);
            const uint32_t at = b + bit;
            const WfOptPhysMop* const m = &ops[at];
            const uint32_t label = (uint32_t)m->disp;
            uint32_t to = label < label_count ? label_op[label] : UINT32_MAX;
            left &= left - 1u;
            if (BUSTER_UNLIKELY(to > n))
            {
                failed = failed == UINT32_MAX ? at : failed;
                to = 0u;
            }
            const uint8_t op_b = m->op;
            w->br_op[k] = at;
            w->br_dist[k] = (int32_t)(op_off[to] - op_off[at + 1u]);
            w->br_rank[k] = wf_opt_enc_rank(w, to);
            br_grow[k] = (op_b & 0x80u) != 0u ? 0u : (uint8_t)(3u + (op_b & 1u));
            k += 1u;
        }
    }
    return failed;
}

// Each branch's precomputed lane tail byte offset, distance with every branch short, rank of its target and 1-byte growth.
// Deriving growth from ops[at].op drops batch_jm/jcc from the inner loop (eliminating GPR spills), and storing lane tail byte
// offsets in br_op eliminates per-branch imul $1088 in wf_opt_enc_pack. Returns the first invalid branch, or UINT32_MAX.
static __attribute__((noinline)) uint32_t wf_opt_enc_branches(const WfOptEncJob* job, WfOptEncWork* w)
{
    const WfOptPhysMop* const restrict ops = job->ops;
    const uint32_t* const restrict label_op = job->label_op;
    const uint32_t* const restrict op_off = w->op_off;
    uint8_t* const restrict br_grow = w->br_grow;
    const uint32_t label_count = job->label_count;
    const uint32_t n = job->op_count;
    uint32_t failed = UINT32_MAX;
    uint32_t k = 0u;
    for (uint32_t b = 0u; b < n; b += BUSTER_WF_ENC_BATCH)
    {
        uint64_t left = w->batch_bm[b / BUSTER_WF_ENC_BATCH];
        const uint32_t lane_off = (b << 4) + b + BUSTER_WF_ENC_LANE_COLUMNS * 64u;
        while (left != 0u)
        {
            const uint32_t bit = (uint32_t)__builtin_ctzll(left);
            const uint32_t at = b + bit;
            const WfOptPhysMop* const m = &ops[at];
            const uint32_t label = (uint32_t)m->disp;
            uint32_t to = label < label_count ? label_op[label] : UINT32_MAX;
            left &= left - 1u;
            if (BUSTER_UNLIKELY(to > n))
            {
                failed = failed == UINT32_MAX ? at : failed;
                to = 0u;
            }
            const uint8_t op_b = m->op;
            w->br_op[k] = lane_off + bit * 8u;
            w->br_dist[k] = (int32_t)(op_off[to] - op_off[at + 1u]);
            w->br_rank[k] = wf_opt_enc_rank(w, to);
            br_grow[k] = (op_b & 0x80u) != 0u ? 0u : (uint8_t)(3u + (op_b & 1u));
            k += 1u;
        }
    }
    return failed;
}

// Populates alignment directive indices for branches only when coupled alignment + branch relaxation actually needs them.
// Branchless 16-wide AVX-512 comparison eliminates per-branch mispredicts for the common ac <= 16 case.
static __attribute__((noinline)) void wf_opt_enc_fill_br_aligns(const WfOptEncJob* job, const WfOptEncWork* w, uint32_t nbr,
                                                                uint32_t* br_align_at, uint32_t* br_align_to)
{
    const WfOptPhysMop* const restrict ops = job->ops;
    const uint32_t* const restrict label_op = job->label_op;
    const WfOptEncAlign* const aligns = job->aligns;
    const uint32_t ac = job->align_count;
    if (BUSTER_LIKELY(ac <= 16u))
    {
        uint32_t a_op[16] __attribute__((aligned(64)));
        _mm512_store_si512((void*)a_op, _mm512_set1_epi32(-1));
        for (uint32_t j = 0u; j < ac; j += 1u)
        {
            a_op[j] = aligns[j].op_idx;
        }
        const __m512i v_op = _mm512_load_si512((const void*)a_op);
        const __mmask16 all16 = (__mmask16)0xFFFFu;
        for (uint32_t k = 0u; k < nbr; k += 1u)
        {
            const uint32_t at = w->br_op[k];
            const uint32_t to = label_op[(uint32_t)ops[at].disp];
            br_align_at[k] = (uint32_t)__builtin_popcount((uint32_t)_mm512_mask_cmple_epu32_mask(all16, v_op, _mm512_set1_epi32((int)at)));
            br_align_to[k] = (uint32_t)__builtin_popcount((uint32_t)_mm512_mask_cmple_epu32_mask(all16, v_op, _mm512_set1_epi32((int)to)));
        }
    }
    else
    {
        for (uint32_t k = 0u; k < nbr; k += 1u)
        {
            const uint32_t at = w->br_op[k];
            const uint32_t to = label_op[(uint32_t)ops[at].disp];
            br_align_at[k] = wf_opt_enc_align_le(aligns, ac, at);
            br_align_to[k] = wf_opt_enc_align_le(aligns, ac, to);
        }
    }
}

// Cold large-function branch relaxation (nbr > 63): handles rare large functions out-of-line so wf_opt_enc_relax stays compact in L1I.
static __attribute__((noinline)) void wf_opt_enc_relax_large_cold(WfOptEncWork* restrict w, WfOptEncResult* restrict res)
{
    const uint32_t nbr = res->branch_count;
    const int32_t* const restrict br_dist = w->br_dist;
    const uint32_t* const restrict br_rank = w->br_rank;
    const uint8_t* const restrict br_grow = w->br_grow;
    int32_t* const restrict br_final = w->br_final;
    uint32_t* const restrict br_cum = w->br_cum;
    uint16_t* const br_long = (uint16_t*)(void*)w->br_long;
    const __m512i v_128 = _mm512_set1_epi32(128);
    const __m512i v_255 = _mm512_set1_epi32(255);
    const __m512i zero = _mm512_setzero_si512();
    const __m512i last = _mm512_set1_epi32(15);
    uint32_t long_cnt = res->long_branches;
    uint32_t rounds = 1u;
    uint32_t total = 0u;
    uint32_t changed = 1u;
    while (changed != 0u)
    {
        __m512i run = zero;
        for (uint32_t k = 0u; k < nbr; k += 16u)
        {
            const __m512i grow = _mm512_maskz_mov_epi32((__mmask16)br_long[k / 16u], _mm512_cvtepu8_epi32(_mm_load_si128((const __m128i*)(const void*)(br_grow + k))));
            const __m512i g1 = _mm512_add_epi32(grow, _mm512_alignr_epi32(grow, zero, 15));
            const __m512i g2 = _mm512_add_epi32(g1, _mm512_alignr_epi32(g1, zero, 14));
            const __m512i g4 = _mm512_add_epi32(g2, _mm512_alignr_epi32(g2, zero, 12));
            const __m512i upto = _mm512_add_epi32(_mm512_add_epi32(g4, _mm512_alignr_epi32(g4, zero, 8)), run);
            _mm512_store_si512((void*)(br_cum + k), _mm512_sub_epi32(upto, grow));
            run = _mm512_permutexvar_epi32(last, upto);
        }
        total = (uint32_t)_mm_cvtsi128_si32(_mm512_castsi512_si128(run));
        br_cum[nbr] = total;
        changed = 0u;
        for (uint32_t k = 0u; k < nbr; k += 16u)
        {
            const uint32_t left = nbr - k;
            const __mmask16 live = (__mmask16)(left >= 16u ? 0xFFFFu : ((UINT32_C(1) << left) - 1u));
            const __mmask16 is_long = (__mmask16)br_long[k / 16u];
            const __m512i grow = _mm512_cvtepu8_epi32(_mm_load_si128((const __m128i*)(const void*)(br_grow + k)));
            const __m512i before = _mm512_load_si512((const void*)(br_cum + k));
            const __m512i end = _mm512_mask_add_epi32(before, is_long, before, grow);
            const __m512i to = _mm512_mask_i32gather_epi32(zero, live, _mm512_load_si512((const void*)(br_rank + k)), (const void*)br_cum, 4);
            const __m512i dist = _mm512_add_epi32(_mm512_load_si512((const void*)(br_dist + k)), _mm512_sub_epi32(to, end));
            _mm512_store_si512((void*)(br_final + k), dist);
            const __mmask16 can = _mm512_mask_test_epi32_mask((__mmask16)(live & ~is_long), grow, grow);
            const __mmask16 far = _mm512_mask_cmpgt_epu32_mask(can, _mm512_add_epi32(dist, v_128), v_255);
            br_long[k / 16u] = (uint16_t)(is_long | far);
            changed |= (uint32_t)far;
            long_cnt += (uint32_t)__builtin_popcount((uint32_t)far);
        }
        rounds += 1u;
    }
    res->long_branches = long_cnt;
    res->relax_rounds = rounds;
    res->bytes += total;
}

// Fast unaligned branch relaxation (job->align_count == 0): every branch starts short; one that doesn't reach becomes
// long, which can push others out of reach, so repeat until none is left. A branch never goes back, so this terminates
// with the fewest long branches. When all branches stay short, Round 1 skips br_final writes and pack reads br_dist directly.
// When nbr <= 63 (over 90% of long-branch functions), br_cum[0..63] lives in 4 ZMMs for gather-free vpermi2d lookup.
static __attribute__((noinline)) void wf_opt_enc_relax(WfOptEncWork* restrict w, WfOptEncResult* restrict res)
{
    const uint32_t nbr = res->branch_count;
    const int32_t* const restrict br_dist = w->br_dist;
    const uint32_t* const restrict br_rank = w->br_rank;
    const uint8_t* const restrict br_grow = w->br_grow;
    int32_t* const restrict br_final = w->br_final;
    uint32_t* const restrict br_cum = w->br_cum;
    uint16_t* const br_long = (uint16_t*)(void*)w->br_long;
    const __m512i v_128 = _mm512_set1_epi32(128);
    const __m512i v_255 = _mm512_set1_epi32(255);
    const __m512i v_32 = _mm512_set1_epi32(32);
    const __m512i zero = _mm512_setzero_si512();
    const __m512i last = _mm512_set1_epi32(15);
    uint32_t changed = 0u;
    uint32_t long_cnt = 0u;

    if (nbr != 0u)
    {
        w->br_long[nbr / 64u] = 0u;
        w->br_long[nbr / 64u + 1u] = 0u;
        // Gather-free Round 1 without dead br_final stores (pack reads br_dist directly when long_branches == 0).
        for (uint32_t k = 0u; k < nbr; k += 16u)
        {
            const uint32_t left = nbr - k;
            const __mmask16 live = (__mmask16)(left >= 16u ? 0xFFFFu : ((UINT32_C(1) << left) - 1u));
            const __m512i grow = _mm512_cvtepu8_epi32(_mm_load_si128((const __m128i*)(const void*)(br_grow + k)));
            const __m512i dist = _mm512_load_si512((const void*)(br_dist + k));
            const __mmask16 can = _mm512_mask_test_epi32_mask(live, grow, grow);
            const __mmask16 far = _mm512_mask_cmpgt_epu32_mask(can, _mm512_add_epi32(dist, v_128), v_255);
            br_long[k / 16u] = (uint16_t)far;
            changed |= (uint32_t)far;
            long_cnt += (uint32_t)__builtin_popcount((uint32_t)far);
        }
        res->long_branches = long_cnt;
        res->relax_rounds = 1u;
        if (changed != 0u)
        {
            if (BUSTER_UNLIKELY(nbr > 63u))
            {
                wf_opt_enc_relax_large_cold(w, res);
            }
            else
            {
                uint32_t rounds = 1u;
                uint32_t total = 0u;
                while (changed != 0u)
                {
                    __m512i run = zero;
                    for (uint32_t k = 0u; k < nbr; k += 16u)
                    {
                        const __m512i grow = _mm512_maskz_mov_epi32((__mmask16)br_long[k / 16u], _mm512_cvtepu8_epi32(_mm_load_si128((const __m128i*)(const void*)(br_grow + k))));
                        const __m512i g1 = _mm512_add_epi32(grow, _mm512_alignr_epi32(grow, zero, 15));
                        const __m512i g2 = _mm512_add_epi32(g1, _mm512_alignr_epi32(g1, zero, 14));
                        const __m512i g4 = _mm512_add_epi32(g2, _mm512_alignr_epi32(g2, zero, 12));
                        const __m512i upto = _mm512_add_epi32(_mm512_add_epi32(g4, _mm512_alignr_epi32(g4, zero, 8)), run);
                        _mm512_store_si512((void*)(br_cum + k), _mm512_sub_epi32(upto, grow));
                        run = _mm512_permutexvar_epi32(last, upto);
                    }
                    total = (uint32_t)_mm_cvtsi128_si32(_mm512_castsi512_si128(run));
                    br_cum[nbr] = total;
                    const __m512i c0 = _mm512_load_si512((const void*)(br_cum));
                    const __m512i c1 = _mm512_load_si512((const void*)(br_cum + 16u));
                    const __m512i c2 = _mm512_load_si512((const void*)(br_cum + 32u));
                    const __m512i c3 = _mm512_load_si512((const void*)(br_cum + 48u));
                    changed = 0u;
                    for (uint32_t k = 0u; k < nbr; k += 16u)
                    {
                        const uint32_t left = nbr - k;
                        const __mmask16 live = (__mmask16)(left >= 16u ? 0xFFFFu : ((UINT32_C(1) << left) - 1u));
                        const __mmask16 is_long = (__mmask16)br_long[k / 16u];
                        const __m512i grow = _mm512_cvtepu8_epi32(_mm_load_si128((const __m128i*)(const void*)(br_grow + k)));
                        const __m512i before = _mm512_load_si512((const void*)(br_cum + k));
                        const __m512i end = _mm512_mask_add_epi32(before, is_long, before, grow);
                        const __m512i rk = _mm512_load_si512((const void*)(br_rank + k));
                        const __m512i to = _mm512_mask_blend_epi32(_mm512_test_epi32_mask(rk, v_32),
                                                                   _mm512_permutex2var_epi32(c0, rk, c1),
                                                                   _mm512_permutex2var_epi32(c2, rk, c3));
                        const __m512i dist = _mm512_add_epi32(_mm512_load_si512((const void*)(br_dist + k)), _mm512_sub_epi32(to, end));
                        _mm512_store_si512((void*)(br_final + k), dist);
                        const __mmask16 can = _mm512_mask_test_epi32_mask((__mmask16)(live & ~is_long), grow, grow);
                        const __mmask16 far = _mm512_mask_cmpgt_epu32_mask(can, _mm512_add_epi32(dist, v_128), v_255);
                        br_long[k / 16u] = (uint16_t)(is_long | far);
                        changed |= (uint32_t)far;
                        long_cnt += (uint32_t)__builtin_popcount((uint32_t)far);
                    }
                    rounds += 1u;
                }
                res->long_branches = long_cnt;
                res->relax_rounds = rounds;
                res->bytes += total;
            }
        }
    }
}

// Coupled alignment + monotonic branch relaxation (job->align_count != 0). Conservative monotonic heuristic that always
// terminates with exact final offsets and branch displacements (growing an earlier branch can shrink a later pad, so
// global minimality of long-branch count is not claimed when align_count != 0).
static __attribute__((noinline)) void wf_opt_enc_relax_aligned(const WfOptEncJob* job, WfOptEncWork* w, WfOptEncResult* res)
{
    const uint32_t nbr = res->branch_count;
    const uint32_t ac = job->align_count;
    bool mem_ok = true;
    if (ac > w->align_cap)
    {
        uint8_t* const pad = w->arena != NULL ? (uint8_t*)wf_opt_ir_arena_alloc(w->arena, (size_t)ac, 64u) : NULL;
        uint8_t* const st = w->arena != NULL ? (uint8_t*)wf_opt_ir_arena_alloc(w->arena, (size_t)ac, 64u) : NULL;
        uint32_t* const cum = w->arena != NULL ? (uint32_t*)wf_opt_ir_arena_alloc(w->arena, (size_t)(ac + 1u) * sizeof(uint32_t), 64u) : NULL;
        if (pad != NULL && st != NULL && cum != NULL)
        {
            w->align_pad = pad;
            w->align_state = st;
            w->align_cum = cum;
            w->align_cap = ac;
        }
        else
        {
            res->status = WF_ENC_ERR_WORK_CAP;
            mem_ok = false;
        }
    }
    if (mem_ok)
    {
        const int32_t* const restrict br_dist = w->br_dist;
        const uint32_t* const restrict br_rank = w->br_rank;
        const uint8_t* const restrict br_grow = w->br_grow;
        int32_t* const restrict br_final = w->br_final;
        uint32_t* const restrict br_cum = w->br_cum;
        uint16_t* const br_long = (uint16_t*)(void*)w->br_long;
        const __m512i v_128 = _mm512_set1_epi32(128);
        const __m512i v_255 = _mm512_set1_epi32(255);
        const __m512i zero = _mm512_setzero_si512();
        const __m512i last = _mm512_set1_epi32(15);
        uint32_t changed = 0u;
        uint32_t total = 0u;
        uint32_t align_total = wf_opt_enc_eval_aligns(job, w, false);

        if (nbr != 0u)
        {
            uint32_t at_stk[256] __attribute__((aligned(64)));
            uint32_t to_stk[256] __attribute__((aligned(64)));
            uint32_t* br_align_at = at_stk;
            uint32_t* br_align_to = to_stk;
            bool br_align_filled = false;
            if (nbr > 256u)
            {
                if (nbr > w->br_align_cap)
                {
                    const size_t cap = ((size_t)nbr + 15u) & ~(size_t)15u;
                    uint32_t* const buf = w->arena != NULL ? (uint32_t*)wf_opt_ir_arena_alloc(w->arena, 2u * cap * sizeof(uint32_t), 64u) : NULL;
                    if (buf != NULL)
                    {
                        w->br_align_at = buf;
                        w->br_align_to = buf + cap;
                        w->br_align_cap = (uint32_t)cap;
                    }
                    else
                    {
                        res->status = WF_ENC_ERR_WORK_CAP;
                        mem_ok = false;
                    }
                }
                br_align_at = w->br_align_at;
                br_align_to = w->br_align_to;
            }
            if (mem_ok)
            {
                w->br_long[nbr / 64u] = 0u;
                w->br_long[nbr / 64u + 1u] = 0u;
                if (align_total == 0u)
                {
                    for (uint32_t k = 0u; k < nbr; k += 16u)
                    {
                        const uint32_t left = nbr - k;
                        const __mmask16 live = (__mmask16)(left >= 16u ? 0xFFFFu : ((UINT32_C(1) << left) - 1u));
                        const __m512i grow = _mm512_cvtepu8_epi32(_mm_load_si128((const __m128i*)(const void*)(br_grow + k)));
                        const __m512i dist = _mm512_load_si512((const void*)(br_dist + k));
                        _mm512_store_si512((void*)(br_final + k), dist);
                        const __mmask16 can = _mm512_mask_test_epi32_mask(live, grow, grow);
                        const __mmask16 far = _mm512_mask_cmpgt_epu32_mask(can, _mm512_add_epi32(dist, v_128), v_255);
                        br_long[k / 16u] = (uint16_t)far;
                        changed |= (uint32_t)far;
                        res->long_branches += (uint32_t)__builtin_popcount((uint32_t)far);
                    }
                    res->relax_rounds = 1u;
                }
                else
                {
                    wf_opt_enc_fill_br_aligns(job, w, nbr, br_align_at, br_align_to);
                    br_align_filled = true;
                    const uint32_t* const restrict align_cum = w->align_cum;
                    for (uint32_t k = 0u; k < nbr; k += 16u)
                    {
                        const uint32_t left = nbr - k;
                        const __mmask16 live = (__mmask16)(left >= 16u ? 0xFFFFu : ((UINT32_C(1) << left) - 1u));
                        const __m512i grow = _mm512_cvtepu8_epi32(_mm_load_si128((const __m128i*)(const void*)(br_grow + k)));
                        const __m512i a_at = _mm512_mask_i32gather_epi32(zero, live, _mm512_load_si512((const void*)(br_align_at + k)), (const void*)align_cum, 4);
                        const __m512i a_to = _mm512_mask_i32gather_epi32(zero, live, _mm512_load_si512((const void*)(br_align_to + k)), (const void*)align_cum, 4);
                        const __m512i dist = _mm512_add_epi32(_mm512_load_si512((const void*)(br_dist + k)), _mm512_sub_epi32(a_to, a_at));
                        _mm512_store_si512((void*)(br_final + k), dist);
                        const __mmask16 can = _mm512_mask_test_epi32_mask(live, grow, grow);
                        const __mmask16 far = _mm512_mask_cmpgt_epu32_mask(can, _mm512_add_epi32(dist, v_128), v_255);
                        br_long[k / 16u] = (uint16_t)far;
                        changed |= (uint32_t)far;
                        res->long_branches += (uint32_t)__builtin_popcount((uint32_t)far);
                    }
                    res->relax_rounds = 1u;
                }
                if (changed != 0u)
                {
                    if (!br_align_filled)
                    {
                        wf_opt_enc_fill_br_aligns(job, w, nbr, br_align_at, br_align_to);
                    }
                    const uint32_t* const restrict align_cum = w->align_cum;
                    while (changed != 0u)
                    {
                        __m512i run = zero;
                        for (uint32_t k = 0u; k < nbr; k += 16u)
                        {
                            const __m512i grow = _mm512_maskz_mov_epi32((__mmask16)br_long[k / 16u], _mm512_cvtepu8_epi32(_mm_load_si128((const __m128i*)(const void*)(br_grow + k))));
                            const __m512i g1 = _mm512_add_epi32(grow, _mm512_alignr_epi32(grow, zero, 15));
                            const __m512i g2 = _mm512_add_epi32(g1, _mm512_alignr_epi32(g1, zero, 14));
                            const __m512i g4 = _mm512_add_epi32(g2, _mm512_alignr_epi32(g2, zero, 12));
                            const __m512i upto = _mm512_add_epi32(_mm512_add_epi32(g4, _mm512_alignr_epi32(g4, zero, 8)), run);
                            _mm512_store_si512((void*)(br_cum + k), _mm512_sub_epi32(upto, grow));
                            run = _mm512_permutexvar_epi32(last, upto);
                        }
                        total = (uint32_t)_mm_cvtsi128_si32(_mm512_castsi512_si128(run));
                        br_cum[nbr] = total;
                        align_total = wf_opt_enc_eval_aligns(job, w, total != 0u);
                        changed = 0u;
                        for (uint32_t k = 0u; k < nbr; k += 16u)
                        {
                            const uint32_t left = nbr - k;
                            const __mmask16 live = (__mmask16)(left >= 16u ? 0xFFFFu : ((UINT32_C(1) << left) - 1u));
                            const __mmask16 is_long = (__mmask16)br_long[k / 16u];
                            const __m512i grow = _mm512_cvtepu8_epi32(_mm_load_si128((const __m128i*)(const void*)(br_grow + k)));
                            const __m512i before = _mm512_load_si512((const void*)(br_cum + k));
                            const __m512i end = _mm512_mask_add_epi32(before, is_long, before, grow);
                            const __m512i to = _mm512_mask_i32gather_epi32(zero, live, _mm512_load_si512((const void*)(br_rank + k)), (const void*)br_cum, 4);
                            const __m512i a_at = _mm512_mask_i32gather_epi32(zero, live, _mm512_load_si512((const void*)(br_align_at + k)), (const void*)align_cum, 4);
                            const __m512i a_to = _mm512_mask_i32gather_epi32(zero, live, _mm512_load_si512((const void*)(br_align_to + k)), (const void*)align_cum, 4);
                            const __m512i br_delta = _mm512_add_epi32(_mm512_sub_epi32(to, end), _mm512_sub_epi32(a_to, a_at));
                            const __m512i dist = _mm512_add_epi32(_mm512_load_si512((const void*)(br_dist + k)), br_delta);
                            _mm512_store_si512((void*)(br_final + k), dist);
                            const __mmask16 can = _mm512_mask_test_epi32_mask((__mmask16)(live & ~is_long), grow, grow);
                            const __mmask16 far = _mm512_mask_cmpgt_epu32_mask(can, _mm512_add_epi32(dist, v_128), v_255);
                            br_long[k / 16u] = (uint16_t)(is_long | far);
                            changed |= (uint32_t)far;
                            res->long_branches += (uint32_t)__builtin_popcount((uint32_t)far);
                        }
                        res->relax_rounds += 1u;
                    }
                }
            }
        }
        if (mem_ok)
        {
            res->align_pad_bytes = align_total;
            res->bytes += total + align_total;
        }
    }
}

// ---------------------------------------------------------------------------
// 5. Lanes to text
// ---------------------------------------------------------------------------

// Canonical AMD Zen 5 multi-byte NOPs (1..9 bytes; max 9B avoids multi-prefix decode stalls).
static const uint8_t wf_enc_nop_bytes[9][9] = {
    { 0x90u },
    { 0x66u, 0x90u },
    { 0x0Fu, 0x1Fu, 0x00u },
    { 0x0Fu, 0x1Fu, 0x40u, 0x00u },
    { 0x0Fu, 0x1Fu, 0x44u, 0x00u, 0x00u },
    { 0x66u, 0x0Fu, 0x1Fu, 0x44u, 0x00u, 0x00u },
    { 0x0Fu, 0x1Fu, 0x80u, 0x00u, 0x00u, 0x00u, 0x00u },
    { 0x0Fu, 0x1Fu, 0x84u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u },
    { 0x66u, 0x0Fu, 0x1Fu, 0x84u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u },
};

static inline uint8_t* wf_opt_enc_emit_nops(uint8_t* out, uint32_t pad)
{
    while (pad > 9u)
    {
        memcpy(out, wf_enc_nop_bytes[8], 9u);
        out += 9u;
        pad -= 9u;
    }
    if (pad != 0u)
    {
        memcpy(out, wf_enc_nop_bytes[pad - 1u], pad);
        out += pad;
    }
    return out;
}

// Fast unaligned lanes-to-text packer (align_pad_bytes == 0): zero calls inside loop, zero stack spills.
static __attribute__((noinline)) void wf_opt_enc_pack(const WfOptEncJob* restrict job, const WfOptEncWork* restrict w, uint32_t patch_nbr, uint32_t long_branches)
{
    const uint32_t n = job->op_count;
    uint8_t* restrict out = job->out;
    uint8_t* const restrict lanes = w->lanes;
    const uint32_t* const restrict br_op = w->br_op;
    const int32_t* const restrict br_vals = long_branches != 0u ? w->br_final : w->br_dist;
    for (uint32_t k = 0u; k < patch_nbr; k += 1u)
    {
        memcpy(lanes + br_op[k], &br_vals[k], sizeof(int32_t));
    }

    // An op's 16 bytes from its row of the head's columns (byte c of op i at 8c + i) and its last 8.
    const __m512i lane_lo = _mm512_set_epi8(95, 94, 93, 92, 91, 90, 89, 88, 59, 51, 43, 35, 27, 19, 11, 3, 87, 86, 85, 84, 83, 82, 81, 80, 58, 50, 42, 34, 26, 18, 10, 2, 79, 78, 77, 76, 75, 74, 73, 72, 57, 49, 41, 33, 25, 17, 9, 1, 71, 70, 69, 68, 67, 66, 65, 64, 56, 48, 40, 32, 24, 16, 8, 0);
    const __m512i lane_hi = _mm512_set_epi8(127, 126, 125, 124, 123, 122, 121, 120, 63, 55, 47, 39, 31, 23, 15, 7, 119, 118, 117, 116, 115, 114, 113, 112, 62, 54, 46, 38, 30, 22, 14, 6, 111, 110, 109, 108, 107, 106, 105, 104, 61, 53, 45, 37, 29, 21, 13, 5, 103, 102, 101, 100, 99, 98, 97, 96, 60, 52, 44, 36, 28, 20, 12, 4);
    const __m512i pair_lo = _mm512_set_epi8(95, 31, 94, 30, 93, 29, 92, 28, 91, 27, 90, 26, 89, 25, 88, 24, 87, 23, 86, 22, 85, 21, 84, 20, 83, 19, 82, 18, 81, 17, 80, 16, 79, 15, 78, 14, 77, 13, 76, 12, 75, 11, 74, 10, 73, 9, 72, 8, 71, 7, 70, 6, 69, 5, 68, 4, 67, 3, 66, 2, 65, 1, 64, 0);
    const __m512i pair_hi = _mm512_add_epi8(pair_lo, _mm512_set1_epi8(32));
    for (uint32_t b = 0u; b < n; b += BUSTER_WF_ENC_BATCH)
    {
        const uint32_t batch = b / BUSTER_WF_ENC_BATCH;
        const uint32_t pairs = ((n - b < BUSTER_WF_ENC_BATCH ? n - b : BUSTER_WF_ENC_BATCH) + 7u) / 8u;
        const uint8_t* const lane = w->lanes + (size_t)batch * BUSTER_WF_ENC_LANE_BYTES;
        __m512i row[8];
        for (uint32_t c = 0u; c < 7u; c += 1u)
        {
            row[c] = _mm512_load_si512((const void*)(lane + (size_t)c * 64u));
        }
        row[7] = _mm512_setzero_si512();
        __m512i m_lo = _mm512_load_si512((const void*)(lane + 448u));
        __m512i m_hi = _mm512_load_si512((const void*)(lane + 512u));

        // Long branches: 70+cc -> 0F 80+cc, EB -> E9, and three more bytes of distance.
        if (long_branches != 0u && w->batch_bm[batch] != 0u)
        {
            const uint32_t first = w->batch_br[batch];
            const uint64_t bits = (w->br_long[first / 64u] >> (first % 64u)) | ((w->br_long[first / 64u + 1u] << 1u) << (63u - first % 64u));
            const uint64_t wide = _pdep_u64(bits, w->batch_bm[batch]);
            const uint64_t jcc = wide & w->batch_jm[batch];
            row[4] = _mm512_ternarylogic_epi32(row[4], _mm512_maskz_set1_epi8(jcc, (char)0xF0), _mm512_maskz_set1_epi8(wide & ~jcc, 0x02), 0x96);
            m_lo = _mm512_mask_add_epi8(m_lo, jcc, m_lo, _mm512_set1_epi8(0x04));
            m_hi = _mm512_mask_add_epi8(m_hi, wide, m_hi, _mm512_set1_epi8(0x0E));
        }

        uint64_t masks[16] __attribute__((aligned(64)));
        _mm512_store_si512((void*)masks, _mm512_permutex2var_epi8(m_lo, pair_lo, m_hi));
        _mm512_store_si512((void*)(masks + 8), _mm512_permutex2var_epi8(m_lo, pair_hi, m_hi));
        wf_opt_enc_transpose(row);

        for (uint32_t k = 0u; k < pairs; k += 1u)
        {
            const __m512i tail = _mm512_load_si512((const void*)(lane + (size_t)(BUSTER_WF_ENC_LANE_COLUMNS + k) * 64u));
            _mm512_storeu_si512((void*)out, _mm512_maskz_compress_epi8(masks[2u * k], _mm512_permutex2var_epi8(row[k], lane_lo, tail)));
            out += __builtin_popcountll(masks[2u * k]);
            _mm512_storeu_si512((void*)out, _mm512_maskz_compress_epi8(masks[2u * k + 1u], _mm512_permutex2var_epi8(row[k], lane_hi, tail)));
            out += __builtin_popcountll(masks[2u * k + 1u]);
        }
    }
}

// Refills up to 64 non-zero alignment pads with a UINT32_MAX sentinel so pack_aligned never skips zero pads in its hot loop.
static uint32_t wf_opt_enc_fill_nz_chunk(const WfOptEncAlign* aligns, const uint8_t* align_pad, uint32_t ac, uint32_t* scan_io,
                                         uint32_t nz_op[65], uint8_t nz_pad[64])
{
    uint32_t scan = *scan_io;
    uint32_t nz = 0u;
    while (scan < ac && nz < 64u)
    {
        const uint8_t pad = align_pad[scan];
        if (pad != 0u)
        {
            nz_op[nz] = aligns[scan].op_idx;
            nz_pad[nz] = pad;
            nz += 1u;
        }
        scan += 1u;
    }
    nz_op[nz] = UINT32_MAX;
    *scan_io = scan;
    return nz;
}

// Emits one 64-op batch that contains at least one non-zero alignment directive, interleaving canonical NOPs cleanly.
static __attribute__((noinline)) uint8_t* wf_opt_enc_pack_aligned_batch(const WfOptEncAlign* aligns, const uint8_t* align_pad, uint32_t ac,
                                                                        uint32_t* scan_io, uint32_t nz_op[65], uint8_t nz_pad[64],
                                                                        uint32_t* nz_io, uint32_t* cur_io, uint32_t b, uint32_t left_ops,
                                                                        uint32_t n, const uint8_t* lane, const __m512i row[8],
                                                                        const uint64_t masks[16], uint8_t* out)
{
    const __m512i lane_lo = _mm512_set_epi8(95, 94, 93, 92, 91, 90, 89, 88, 59, 51, 43, 35, 27, 19, 11, 3, 87, 86, 85, 84, 83, 82, 81, 80, 58, 50, 42, 34, 26, 18, 10, 2, 79, 78, 77, 76, 75, 74, 73, 72, 57, 49, 41, 33, 25, 17, 9, 1, 71, 70, 69, 68, 67, 66, 65, 64, 56, 48, 40, 32, 24, 16, 8, 0);
    const __m512i lane_hi = _mm512_set_epi8(127, 126, 125, 124, 123, 122, 121, 120, 63, 55, 47, 39, 31, 23, 15, 7, 119, 118, 117, 116, 115, 114, 113, 112, 62, 54, 46, 38, 30, 22, 14, 6, 111, 110, 109, 108, 107, 106, 105, 104, 61, 53, 45, 37, 29, 21, 13, 5, 103, 102, 101, 100, 99, 98, 97, 96, 60, 52, 44, 36, 28, 20, 12, 4);
    uint8_t tmp[64] __attribute__((aligned(64)));
    uint32_t nz = *nz_io;
    uint32_t cur = *cur_io;
    const uint32_t groups = (left_ops + 3u) / 4u;
    for (uint32_t g = 0u; g < groups; g += 1u)
    {
        const uint32_t k = g / 2u;
        const uint32_t g_base = b + 4u * g;
        const __m512i tail = _mm512_load_si512((const void*)(lane + (size_t)(BUSTER_WF_ENC_LANE_COLUMNS + k) * 64u));
        const __m512i vec4 = _mm512_permutex2var_epi8(row[k], (g & 1u) == 0u ? lane_lo : lane_hi, tail);
        const uint64_t mask4 = masks[g];
        if (nz_op[cur] >= g_base + 4u)
        {
            _mm512_storeu_si512((void*)out, _mm512_maskz_compress_epi8(mask4, vec4));
            out += __builtin_popcountll(mask4);
        }
        else
        {
            _mm512_store_si512((void*)tmp, _mm512_maskz_compress_epi8(mask4, vec4));
            uint32_t pos = 0u;
            for (uint32_t q = 0u; q < 4u && g_base + q < n; q += 1u)
            {
                if (nz_op[cur] == g_base + q)
                {
                    out = wf_opt_enc_emit_nops(out, nz_pad[cur]);
                    cur += 1u;
                    if (BUSTER_UNLIKELY(cur == nz && *scan_io < ac))
                    {
                        nz = wf_opt_enc_fill_nz_chunk(aligns, align_pad, ac, scan_io, nz_op, nz_pad);
                        cur = 0u;
                    }
                }
                const uint32_t len_q = (uint32_t)__builtin_popcount((uint32_t)((mask4 >> (16u * q)) & 0xFFFFu));
                if (len_q != 0u)
                {
                    memcpy(out, tmp + pos, len_q);
                    out += len_q;
                    pos += len_q;
                }
            }
        }
    }
    *nz_io = nz;
    *cur_io = cur;
    return out;
}

static __attribute__((noinline)) void wf_opt_enc_pack_aligned(const WfOptEncJob* job, const WfOptEncWork* w, uint32_t nbr, uint32_t long_branches)
{
    const uint32_t n = job->op_count;
    const uint32_t ac = job->align_count;
    const WfOptEncAlign* const aligns = job->aligns;
    uint32_t nz_op[65];
    uint8_t nz_pad[64];
    uint32_t scan = 0u;
    uint32_t cur = 0u;
    uint32_t nz = wf_opt_enc_fill_nz_chunk(aligns, w->align_pad, ac, &scan, nz_op, nz_pad);
    uint8_t* out = job->out;
    for (uint32_t k = 0u; k < nbr; k += 1u)
    {
        const uint32_t at = w->br_op[k];
        uint8_t* const row = w->lanes + (size_t)(at / BUSTER_WF_ENC_BATCH) * BUSTER_WF_ENC_LANE_BYTES + BUSTER_WF_ENC_LANE_COLUMNS * 64u;
        memcpy(row + (size_t)(at % BUSTER_WF_ENC_BATCH) * 8u, &w->br_final[k], sizeof(int32_t));
    }

    const __m512i lane_lo = _mm512_set_epi8(95, 94, 93, 92, 91, 90, 89, 88, 59, 51, 43, 35, 27, 19, 11, 3, 87, 86, 85, 84, 83, 82, 81, 80, 58, 50, 42, 34, 26, 18, 10, 2, 79, 78, 77, 76, 75, 74, 73, 72, 57, 49, 41, 33, 25, 17, 9, 1, 71, 70, 69, 68, 67, 66, 65, 64, 56, 48, 40, 32, 24, 16, 8, 0);
    const __m512i lane_hi = _mm512_set_epi8(127, 126, 125, 124, 123, 122, 121, 120, 63, 55, 47, 39, 31, 23, 15, 7, 119, 118, 117, 116, 115, 114, 113, 112, 62, 54, 46, 38, 30, 22, 14, 6, 111, 110, 109, 108, 107, 106, 105, 104, 61, 53, 45, 37, 29, 21, 13, 5, 103, 102, 101, 100, 99, 98, 97, 96, 60, 52, 44, 36, 28, 20, 12, 4);
    const __m512i pair_lo = _mm512_set_epi8(95, 31, 94, 30, 93, 29, 92, 28, 91, 27, 90, 26, 89, 25, 88, 24, 87, 23, 86, 22, 85, 21, 84, 20, 83, 19, 82, 18, 81, 17, 80, 16, 79, 15, 78, 14, 77, 13, 76, 12, 75, 11, 74, 10, 73, 9, 72, 8, 71, 7, 70, 6, 69, 5, 68, 4, 67, 3, 66, 2, 65, 1, 64, 0);
    const __m512i pair_hi = _mm512_add_epi8(pair_lo, _mm512_set1_epi8(32));
    for (uint32_t b = 0u; b < n; b += BUSTER_WF_ENC_BATCH)
    {
        const uint32_t batch = b / BUSTER_WF_ENC_BATCH;
        const uint32_t left_ops = n - b < BUSTER_WF_ENC_BATCH ? n - b : BUSTER_WF_ENC_BATCH;
        const uint32_t pairs = (left_ops + 7u) / 8u;
        const uint8_t* const lane = w->lanes + (size_t)batch * BUSTER_WF_ENC_LANE_BYTES;
        __m512i row[8];
        for (uint32_t c = 0u; c < 7u; c += 1u)
        {
            row[c] = _mm512_load_si512((const void*)(lane + (size_t)c * 64u));
        }
        row[7] = _mm512_setzero_si512();
        __m512i m_lo = _mm512_load_si512((const void*)(lane + 448u));
        __m512i m_hi = _mm512_load_si512((const void*)(lane + 512u));

        if (long_branches != 0u && w->batch_bm[batch] != 0u)
        {
            const uint32_t first = w->batch_br[batch];
            const uint64_t bits = (w->br_long[first / 64u] >> (first % 64u)) | ((w->br_long[first / 64u + 1u] << 1u) << (63u - first % 64u));
            const uint64_t wide = _pdep_u64(bits, w->batch_bm[batch]);
            const uint64_t jcc = wide & w->batch_jm[batch];
            row[4] = _mm512_ternarylogic_epi32(row[4], _mm512_maskz_set1_epi8(jcc, (char)0xF0), _mm512_maskz_set1_epi8(wide & ~jcc, 0x02), 0x96);
            m_lo = _mm512_mask_add_epi8(m_lo, jcc, m_lo, _mm512_set1_epi8(0x04));
            m_hi = _mm512_mask_add_epi8(m_hi, wide, m_hi, _mm512_set1_epi8(0x0E));
        }

        uint64_t masks[16] __attribute__((aligned(64)));
        _mm512_store_si512((void*)masks, _mm512_permutex2var_epi8(m_lo, pair_lo, m_hi));
        _mm512_store_si512((void*)(masks + 8), _mm512_permutex2var_epi8(m_lo, pair_hi, m_hi));
        wf_opt_enc_transpose(row);

        if (BUSTER_LIKELY(nz_op[cur] >= b + left_ops))
        {
            for (uint32_t k = 0u; k < pairs; k += 1u)
            {
                const __m512i tail = _mm512_load_si512((const void*)(lane + (size_t)(BUSTER_WF_ENC_LANE_COLUMNS + k) * 64u));
                _mm512_storeu_si512((void*)out, _mm512_maskz_compress_epi8(masks[2u * k], _mm512_permutex2var_epi8(row[k], lane_lo, tail)));
                out += __builtin_popcountll(masks[2u * k]);
                _mm512_storeu_si512((void*)out, _mm512_maskz_compress_epi8(masks[2u * k + 1u], _mm512_permutex2var_epi8(row[k], lane_hi, tail)));
                out += __builtin_popcountll(masks[2u * k + 1u]);
            }
        }
        else
        {
            out = wf_opt_enc_pack_aligned_batch(aligns, w->align_pad, ac, &scan, nz_op, nz_pad, &nz, &cur, b, left_ops, n, lane, row, masks, out);
        }
    }
    if (BUSTER_UNLIKELY(cur == nz && scan < ac))
    {
        (void)wf_opt_enc_fill_nz_chunk(aligns, w->align_pad, ac, &scan, nz_op, nz_pad);
        cur = 0u;
    }
    if (nz_op[cur] == n)
    {
        out = wf_opt_enc_emit_nops(out, nz_pad[cur]);
    }
    BUSTER_UNUSED(out);
}

// The labels' and the relocations' final offsets (unaligned fast path: align_pad_bytes == 0).
static __attribute__((noinline)) void wf_opt_enc_places(const WfOptEncJob* job, const WfOptEncWork* w, uint32_t long_branches)
{
    const uint32_t n = job->op_count;
    if (job->label_off != NULL)
    {
        for (uint32_t l = 0u; l < job->label_count; l += 1u)
        {
            const uint32_t at = job->label_op[l];
            job->label_off[l] = w->op_off[at] + (long_branches != 0u ? w->br_cum[wf_opt_enc_rank(w, at)] : 0u);
        }
    }
    WfOptEncReloc* rel = job->relocs;
    for (uint32_t b = 0u; b < n; b += BUSTER_WF_ENC_BATCH)
    {
        uint64_t left = w->batch_rm[b / BUSTER_WF_ENC_BATCH];
        while (left != 0u)
        {
            // The field ends the instruction: no relocated op has an immediate after it. RELA keeps the addend in the
            // record, so the field is zero.
            const uint32_t at = b + (uint32_t)__builtin_ctzll(left);
            const WfOptPhysMop* const m = &job->ops[at];
            const uint32_t end_off = w->op_off[at + 1u] + (long_branches != 0u ? w->br_cum[wf_opt_enc_rank(w, at + 1u)] : 0u);
            const uint32_t field = end_off - 4u;
            const bool tpoff = (m->flags & BUSTER_WF_ENC_F_MEM_TPOFF) == BUSTER_WF_ENC_F_MEM_TPOFF; // not from the field
            left &= left - 1u;
            memset(job->out + field, 0, 4u);
            rel->offset = job->text_base + field;
            rel->sym_idx = (uint32_t)m->imm32;
            rel->addend = m->disp - (tpoff ? 0 : 4);
            rel->type = m->op == WF_MOP2_CALL_REL ? BUSTER_WF_ENC_RELOC_PLT32
                        : tpoff                   ? BUSTER_WF_ENC_RELOC_TPOFF32
                                                  : BUSTER_WF_ENC_RELOC_PC32;
            rel += 1;
        }
    }
}

static __attribute__((noinline)) void wf_opt_enc_places_aligned(const WfOptEncJob* job, const WfOptEncWork* w, uint32_t long_branches)
{
    const uint32_t n = job->op_count;
    const uint32_t ac = job->align_count;
    const WfOptEncAlign* const aligns = job->aligns;
    uint32_t nz_op[16] __attribute__((aligned(64)));
    uint32_t nz_cum[17];
    _mm512_store_si512((void*)nz_op, _mm512_set1_epi32(-1));
    nz_cum[0] = 0u;
    uint32_t nz = 0u;
    for (uint32_t j = 0u; j < ac; j += 1u)
    {
        const uint8_t pad = w->align_pad[j];
        if (pad != 0u)
        {
            if (nz < 16u)
            {
                nz_op[nz] = aligns[j].op_idx;
                nz_cum[nz + 1u] = nz_cum[nz] + pad;
            }
            nz += 1u;
        }
    }
    const bool use_vec = nz <= 16u;
    const __m512i v_op = _mm512_load_si512((const void*)nz_op);
    const __mmask16 all16 = (__mmask16)0xFFFFu;
    if (job->label_off != NULL)
    {
        if (BUSTER_LIKELY(use_vec))
        {
            for (uint32_t l = 0u; l < job->label_count; l += 1u)
            {
                const uint32_t at = job->label_op[l];
                const uint32_t cnt = (uint32_t)__builtin_popcount((uint32_t)_mm512_mask_cmple_epu32_mask(all16, v_op, _mm512_set1_epi32((int)at)));
                job->label_off[l] = w->op_off[at] + (long_branches != 0u ? w->br_cum[wf_opt_enc_rank(w, at)] : 0u) + nz_cum[cnt];
            }
        }
        else
        {
            for (uint32_t l = 0u; l < job->label_count; l += 1u)
            {
                job->label_off[l] = wf_opt_enc_offset(job, w, job->label_op[l], long_branches, true);
            }
        }
    }
    WfOptEncReloc* rel = job->relocs;
    for (uint32_t b = 0u; b < n; b += BUSTER_WF_ENC_BATCH)
    {
        uint64_t left = w->batch_rm[b / BUSTER_WF_ENC_BATCH];
        while (left != 0u)
        {
            const uint32_t at = b + (uint32_t)__builtin_ctzll(left);
            const WfOptPhysMop* const m = &job->ops[at];
            uint32_t end_off = w->op_off[at + 1u] + (long_branches != 0u ? w->br_cum[wf_opt_enc_rank(w, at + 1u)] : 0u);
            if (BUSTER_LIKELY(use_vec))
            {
                const uint32_t cnt = (uint32_t)__builtin_popcount((uint32_t)_mm512_mask_cmple_epu32_mask(all16, v_op, _mm512_set1_epi32((int)at)));
                end_off += nz_cum[cnt];
            }
            else
            {
                end_off += w->align_cum[wf_opt_enc_align_le(aligns, ac, at)];
            }
            const uint32_t field = end_off - 4u;
            const bool tpoff = (m->flags & BUSTER_WF_ENC_F_MEM_TPOFF) == BUSTER_WF_ENC_F_MEM_TPOFF;
            left &= left - 1u;
            memset(job->out + field, 0, 4u);
            rel->offset = job->text_base + field;
            rel->sym_idx = (uint32_t)m->imm32;
            rel->addend = m->disp - (tpoff ? 0 : 4);
            rel->type = m->op == WF_MOP2_CALL_REL ? BUSTER_WF_ENC_RELOC_PLT32
                        : tpoff                   ? BUSTER_WF_ENC_RELOC_TPOFF32
                                                  : BUSTER_WF_ENC_RELOC_PC32;
            rel += 1;
        }
    }
}

// ---------------------------------------------------------------------------
// 6. One job
// ---------------------------------------------------------------------------

// Out-of-line aligned job tail (align_count != 0) so wf_opt_enc_job keeps a minimal stack frame and compact L1I footprint.
static __attribute__((noinline)) void wf_opt_enc_job_aligned_cold(const WfOptEncJob* job, WfOptEncWork* w, WfOptEncResult* res)
{
    WfOptEncAlign active_buf[65];
    WfOptEncJob eff_job;
    const WfOptEncJob* active_job = job;
    // Monotonicity pre-filter: a conditional directive whose unpadded all-short span already exceeds its
    // alignment boundary can never emit padding after branch growth or inner padding.
    const uint32_t raw_ac = job->align_count;
    uint32_t live_ac = 0u;
    for (uint32_t j = 0u; j < raw_ac; j += 1u)
    {
        const WfOptEncAlign a = job->aligns[j];
        const uint32_t align = UINT32_C(1) << a.align_log2;
        const bool live = a.span_op == 0u || (w->op_off[a.span_op] - w->op_off[a.op_idx]) <= align;
        active_buf[live_ac < 64u ? live_ac : 64u] = a;
        live_ac += (uint32_t)live;
    }
    if (live_ac == 0u)
    {
        eff_job = *job;
        eff_job.align_count = 0u;
        active_job = &eff_job;
    }
    else if (live_ac <= 64u && live_ac < raw_ac)
    {
        eff_job = *job;
        eff_job.aligns = active_buf;
        eff_job.align_count = live_ac;
        active_job = &eff_job;
    }
    if (active_job->align_count == 0u)
    {
        uint32_t patch_nbr = 0u;
        if (res->branch_count != 0u)
        {
            const uint32_t failed = wf_opt_enc_branches(job, w);
            if (failed != UINT32_MAX)
            {
                res->status = WF_ENC_ERR_LABEL;
                res->fail_op = failed;
            }
            else
            {
                wf_opt_enc_relax(w, res);
                patch_nbr = res->branch_count;
            }
        }
        if (res->status == WF_ENC_OK && (uint64_t)res->bytes + BUSTER_WF_ENC_OUT_SLACK > (uint64_t)job->out_cap)
        {
            res->status = WF_ENC_ERR_OUT_CAP;
        }
        if (res->status == WF_ENC_OK && res->reloc_count > job->reloc_cap)
        {
            res->status = WF_ENC_ERR_RELOC_CAP;
        }
        if (res->status == WF_ENC_OK)
        {
            wf_opt_enc_pack(job, w, patch_nbr, res->long_branches);
            if ((job->label_off != NULL && job->label_count != 0u) || res->reloc_count != 0u)
            {
                wf_opt_enc_places(job, w, res->long_branches);
            }
        }
    }
    else
    {
        if (res->branch_count != 0u)
        {
            const uint32_t failed = wf_opt_enc_branches_aligned(job, w);
            if (failed != UINT32_MAX)
            {
                res->status = WF_ENC_ERR_LABEL;
                res->fail_op = failed;
            }
        }
        if (res->status == WF_ENC_OK)
        {
            wf_opt_enc_relax_aligned(active_job, w, res);
        }
        if (res->status == WF_ENC_OK && (uint64_t)res->bytes + BUSTER_WF_ENC_OUT_SLACK > (uint64_t)job->out_cap)
        {
            res->status = WF_ENC_ERR_OUT_CAP;
        }
        if (res->status == WF_ENC_OK && res->reloc_count > job->reloc_cap)
        {
            res->status = WF_ENC_ERR_RELOC_CAP;
        }
        if (res->status == WF_ENC_OK)
        {
            if (res->align_pad_bytes == 0u)
            {
                uint8_t* const restrict lanes = w->lanes;
                for (uint32_t k = 0u; k < res->branch_count; k += 1u)
                {
                    const uint32_t at = w->br_op[k];
                    uint8_t* const row = lanes + (size_t)(at / BUSTER_WF_ENC_BATCH) * BUSTER_WF_ENC_LANE_BYTES + BUSTER_WF_ENC_LANE_COLUMNS * 64u;
                    memcpy(row + (size_t)(at % BUSTER_WF_ENC_BATCH) * 8u, &w->br_final[k], sizeof(int32_t));
                }
                wf_opt_enc_pack(job, w, 0u, res->long_branches);
                if ((job->label_off != NULL && job->label_count != 0u) || res->reloc_count != 0u)
                {
                    wf_opt_enc_places(job, w, res->long_branches);
                }
            }
            else
            {
                wf_opt_enc_pack_aligned(active_job, w, res->branch_count, res->long_branches);
                if ((job->label_off != NULL && job->label_count != 0u) || res->reloc_count != 0u)
                {
                    wf_opt_enc_places_aligned(active_job, w, res->long_branches);
                }
            }
        }
    }
}

static WfOptEncResult wf_opt_enc_job(const WfOptEncJob* job, WfOptEncWork* w)
{
    WfOptEncResult res = { 0 };
    if (BUSTER_UNLIKELY(job->op_count > w->op_cap || job->align_count > w->op_cap + 1u))
    {
        res.status = WF_ENC_ERR_WORK_CAP;
    }
    else if (BUSTER_UNLIKELY(job->align_count != 0u && !wf_opt_enc_validate_aligns(job, &res.fail_op)))
    {
        res.status = WF_ENC_ERR_OP;
    }
    else
    {
        const bool has_vec = wf_opt_enc_lanes(job, w, &res);
        if (BUSTER_UNLIKELY(res.status == WF_ENC_OK && has_vec))
        {
            wf_opt_enc_vectors(job, w, &res);
        }
        if (BUSTER_UNLIKELY(res.status == WF_ENC_OK && job->align_count != 0u))
        {
            wf_opt_enc_job_aligned_cold(job, w, &res);
        }
        else if (res.status == WF_ENC_OK)
        {
            uint32_t patch_nbr = 0u;
            if (res.branch_count != 0u)
            {
                const uint32_t failed = wf_opt_enc_branches(job, w);
                if (BUSTER_UNLIKELY(failed != UINT32_MAX))
                {
                    res.status = WF_ENC_ERR_LABEL;
                    res.fail_op = failed;
                }
                else
                {
                    wf_opt_enc_relax(w, &res);
                    patch_nbr = res.branch_count;
                }
            }
            if (BUSTER_UNLIKELY(res.status == WF_ENC_OK && (uint64_t)res.bytes + BUSTER_WF_ENC_OUT_SLACK > (uint64_t)job->out_cap))
            {
                res.status = WF_ENC_ERR_OUT_CAP;
            }
            if (BUSTER_UNLIKELY(res.status == WF_ENC_OK && res.reloc_count > job->reloc_cap))
            {
                res.status = WF_ENC_ERR_RELOC_CAP;
            }
            if (res.status == WF_ENC_OK)
            {
                wf_opt_enc_pack(job, w, patch_nbr, res.long_branches);
                if ((job->label_off != NULL && job->label_count != 0u) || res.reloc_count != 0u)
                {
                    wf_opt_enc_places(job, w, res.long_branches);
                }
            }
        }
    }
    return res;
}
