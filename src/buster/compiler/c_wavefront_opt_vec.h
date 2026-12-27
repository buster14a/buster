// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Wavefront optimizing path: the AVX, AVX-512 and mask instructions as machine ops (#6082's S1). docs/spmd.md has what
// they are for.
//
// A vector operation is one WfOptPhysMop, one instruction, with a number from BUSTER_WF_VI_OP on:
//   - op and cc_scale: which instruction of BUSTER_WF_VI_LIST, by op's low 6 bits and cc_scale's top 2 (wf_vi_op, wf_vi_cs).
//     cc_scale's bits 4 and 5 are the index's scale as in every op, bit 3 (BUSTER_WF_VI_CS_ZERO) zeroes the lanes whose mask
//     bit is clear, which otherwise keep dst's old value, and bits 0 to 2 name the mask, k1 to k7, or 0 for none.
//   - width: the vector's bytes, 16, 32 or 64. An instruction that widens or narrows, extracts or inserts has the length of
//     its longer vector. For an operation on masks, whose names start with K_, the mask's bytes: 1, 2, 4 or 8.
//   - Registers: 16 to 31 are xmm0 to xmm15 and 48 to 63 xmm16 to xmm31, whatever the length; 32 to 39 are k0 to k7. 40 to 47
//     are no registers.
//   - Memory operand: as in every op (c_wavefront_opt_enc.h). flags bit 0, which says "has an immediate" elsewhere, says here
//     that it is one element, repeated in every lane (BUSTER_WF_VI_F_REPEAT). Whether there is an immediate is the
//     instruction's own property; it lies where it does in every op, in disp or, beside a memory operand, in imm32.
//   - Operands, by the instruction's shape (enum WfOptViShape). A scatter's and a gather's index is a vector.
#pragma once

#include <buster/compiler/c_wavefront_opt_b2_layout.h>

#define BUSTER_WF_VI_OP 192u
#define BUSTER_WF_VI_CS_MASK UINT8_C(0x07)
#define BUSTER_WF_VI_CS_ZERO UINT8_C(0x08)
#define BUSTER_WF_VI_CS_SCALE UINT8_C(0x30)
#define BUSTER_WF_VI_CS_LIST UINT8_C(0xC0)
#define BUSTER_WF_VI_F_REPEAT BUSTER_WF_PMOP_F_HAS_IMM

// Where the operands are. A shape has an index only where it says so.
enum WfOptViShape
{
    WF_VS_NONE,    // no operands
    WF_VS_UN,      // dst = OP(src0 or [src0 + src1 * scale])
    WF_VS_UN_G,    // dst = OP(src0, a general register)
    WF_VS_UN_K,    // dst = OP(src0, a mask)
    WF_VS_MOV,     // dst = src0, no memory
    WF_VS_LOAD,    // dst = [src0 + src1 * scale]
    WF_VS_STORE,   // [src0 + src1 * scale] = idx
    WF_VS_BIN,     // dst = src0 OP src1 or [src1 + idx * scale]
    WF_VS_CMP,     // the mask dst = src0 OP src1 or [src1 + idx * scale]
    WF_VS_TRI,     // dst = OP(dst, src1, idx or [idx]), and dst is also in src0; memory without an index
    WF_VS_SHIFT,   // dst = src0 or [src0 + src1 * scale], shifted by the immediate
    WF_VS_NARROW,  // dst = OP(src0), or [src0 + src1 * scale] = OP(idx)
    WF_VS_TO_G,    // the general register dst = src0
    WF_VS_SIGNS,   // the general register dst = OP(src0)
    WF_VS_GATHER,  // dst = [src0 + src1 * scale] for each lane of src1. Its mask is clear afterwards, and dst isn't src1
    WF_VS_SCATTER, // [src0 + src1 * scale] = idx for each lane of src1. Its mask is clear afterwards
    WF_VS_K_MOV,   // the mask dst = src0 or [src0 + src1 * scale]
    WF_VS_K_STORE, // [src0 + src1 * scale] = the mask idx
    WF_VS_K_FROM_G, // the mask dst = src0, a general register
    WF_VS_K_TO_G,  // the general register dst = the mask src0
    WF_VS_K_UN,    // the mask dst = OP(src0)
    WF_VS_K_BIN,   // the mask dst = src0 OP src1
    WF_VS_K_TEST,  // the flags of the masks src0 OP src1
    WF_VS_COUNT,
};

// What an instruction does with a mask.
enum WfOptViMasking
{
    WF_VM_ANY,    // it may have one, and may zero the lanes left out
    WF_VM_MERGE,  // it may have one: a lane left out is 0 in a mask, and untouched in memory
    WF_VM_NEEDED, // it has one, which it clears
    WF_VM_NONE,
};

// The bytes of a memory operand, which an EVEX instruction's one-byte displacement counts in: 2 to the power of the low bits,
// and with BUSTER_WF_VT_LENGTH as many powers more as the vector's length has over 16 bytes. An instruction with
// BUSTER_WF_VT_REPEAT also takes one element of 4 bytes, or of 8 with W, repeated.
#define BUSTER_WF_VT_LENGTH UINT8_C(0x10)
#define BUSTER_WF_VT_REPEAT UINT8_C(0x20)
enum WfOptViTuple
{
    WF_VT_1 = 0,
    WF_VT_2 = 1,
    WF_VT_4 = 2,
    WF_VT_8 = 3,
    WF_VT_16 = 4,
    WF_VT_32 = 5,
    WF_VT_WHOLE = 4 | 0x10,
    WF_VT_HALF = 3 | 0x10,
    WF_VT_QUARTER = 2 | 0x10,
    WF_VT_EIGHTH = 1 | 0x10,
    WF_VT_WHOLE_R = 4 | 0x10 | 0x20,
    WF_VT_HALF_R = 3 | 0x10 | 0x20,
};

// The features beside AVX512VL, which every length below the longest needs.
enum WfOptViFeature
{
    WF_VF_NONE = 0, // no such form
    WF_VF_F = 1,
    WF_VF_BW = 2,
    WF_VF_DQ = 3,
    WF_VF_VBMI = 4,
    WF_VF_VBMI2 = 5,
    WF_VF_VPCLMULQDQ = 6,
    WF_VF_COUNT = 7,
};

// The prefix's fields, one byte: the opcode map, the mandatory prefix and W, then the lengths the form has.
enum WfOptViPrefix
{
    WF_VP_0F = 1,
    WF_VP_0F38 = 2,
    WF_VP_0F3A = 3,
    WF_VP_66 = 1 << 2,
    WF_VP_F3 = 2 << 2,
    WF_VP_F2 = 3 << 2,
    WF_VP_W = 1 << 4,
    WF_VP_16 = 1 << 5,
    WF_VP_32 = 1 << 6,
    WF_VP_64 = 1 << 7,
    WF_VP_32_64 = WF_VP_32 | WF_VP_64,
    WF_VP_ALL = WF_VP_16 | WF_VP_32_64,
};

// The VEX form, whose opcode and map are the EVEX form's: the features it needs, then the prefix and W as above, the lengths,
// and whether the two sources may trade places. 0 is no VEX form.
enum WfOptViVex
{
    WF_VX_AVX = 0,  // AVX at both lengths
    WF_VX_INT = 1,  // AVX for 16 bytes, AVX2 for 32
    WF_VX_AVX2 = 2, // AVX2 at both lengths
    WF_VX_FMA = 3,
    WF_VX_FEATURES = 3,
    WF_VX_66 = WF_VP_66,
    WF_VX_F3 = WF_VP_F3,
    WF_VX_F2 = WF_VP_F2,
    WF_VX_W = WF_VP_W,
    WF_VX_16 = WF_VP_16,
    WF_VX_32 = WF_VP_32,
    WF_VX_LENGTHS = WF_VP_16 | WF_VP_32,
    WF_VX_SWAP = 1 << 7,
    // the common ones: integers at both lengths, the same with sources that may trade places, and floating point
    WF_VX_I = WF_VX_INT | WF_VX_66 | WF_VX_LENGTHS,
    WF_VX_IS = WF_VX_I | WF_VX_SWAP,
    WF_VX_I2 = WF_VX_AVX2 | WF_VX_66 | WF_VX_LENGTHS,
    WF_VX_I2W = WF_VX_I2 | WF_VX_W,
    WF_VX_S = WF_VX_AVX | WF_VX_LENGTHS,
    WF_VX_D = WF_VX_AVX | WF_VX_66 | WF_VX_LENGTHS,
    WF_VX_FS = WF_VX_FMA | WF_VX_66 | WF_VX_LENGTHS,
    WF_VX_FD = WF_VX_FS | WF_VX_W,
};

// What is left: bits 0 to 2 are ModRM.reg where it extends the opcode, or how an operation on masks has its size
// (enum WfOptViSize), bit 3 is VEX.L for one of those, and bit 4 an immediate byte.
#define BUSTER_WF_VE_LONG 0x08
#define BUSTER_WF_VE_IMM 0x10
enum WfOptViSize
{
    WF_VZ_PLAIN = 0, // the prefix for 1 and 4 bytes is 66, W is set for 4 and 8
    WF_VZ_G = 1,     // to and from general registers: 66 for 1 byte, F2 for 4 and 8, W for 8
    WF_VZ_SHIFT = 2, // W for 2 and 8, the opcode one higher for 4 and 8
    WF_VZ_DQ = 3,    // as PLAIN, but AVX512DQ for 2 bytes too
    WF_VZ_UNPACK = 4, // from two halves: 66 for 2 bytes, W for 8
};

// name, opcode, prefix with the EVEX lengths, feature, VEX form, shape, masking, memory operand, rest
#define BUSTER_WF_VI_LIST(X) \
    /* moves: whole vectors, by the size of a masked lane */ \
    X(MOV_B, 0x6F, WF_VP_0F | WF_VP_F2 | WF_VP_ALL, WF_VF_BW, WF_VX_D, WF_VS_MOV, WF_VM_ANY, 0, 0) \
    X(MOV_W, 0x6F, WF_VP_0F | WF_VP_F2 | WF_VP_W | WF_VP_ALL, WF_VF_BW, WF_VX_D, WF_VS_MOV, WF_VM_ANY, 0, 0) \
    X(MOV_D, 0x6F, WF_VP_0F | WF_VP_66 | WF_VP_ALL, WF_VF_F, WF_VX_D, WF_VS_MOV, WF_VM_ANY, 0, 0) \
    X(MOV_Q, 0x6F, WF_VP_0F | WF_VP_66 | WF_VP_W | WF_VP_ALL, WF_VF_F, WF_VX_D, WF_VS_MOV, WF_VM_ANY, 0, 0) \
    X(LOAD_B, 0x6F, WF_VP_0F | WF_VP_F2 | WF_VP_ALL, WF_VF_BW, WF_VX_S | WF_VX_F3, WF_VS_LOAD, WF_VM_ANY, WF_VT_WHOLE, 0) \
    X(LOAD_W, 0x6F, WF_VP_0F | WF_VP_F2 | WF_VP_W | WF_VP_ALL, WF_VF_BW, WF_VX_S | WF_VX_F3, WF_VS_LOAD, WF_VM_ANY, WF_VT_WHOLE, 0) \
    X(LOAD_D, 0x6F, WF_VP_0F | WF_VP_F3 | WF_VP_ALL, WF_VF_F, WF_VX_S | WF_VX_F3, WF_VS_LOAD, WF_VM_ANY, WF_VT_WHOLE, 0) \
    X(LOAD_Q, 0x6F, WF_VP_0F | WF_VP_F3 | WF_VP_W | WF_VP_ALL, WF_VF_F, WF_VX_S | WF_VX_F3, WF_VS_LOAD, WF_VM_ANY, WF_VT_WHOLE, 0) \
    X(STORE_B, 0x7F, WF_VP_0F | WF_VP_F2 | WF_VP_ALL, WF_VF_BW, WF_VX_S | WF_VX_F3, WF_VS_STORE, WF_VM_MERGE, WF_VT_WHOLE, 0) \
    X(STORE_W, 0x7F, WF_VP_0F | WF_VP_F2 | WF_VP_W | WF_VP_ALL, WF_VF_BW, WF_VX_S | WF_VX_F3, WF_VS_STORE, WF_VM_MERGE, WF_VT_WHOLE, 0) \
    X(STORE_D, 0x7F, WF_VP_0F | WF_VP_F3 | WF_VP_ALL, WF_VF_F, WF_VX_S | WF_VX_F3, WF_VS_STORE, WF_VM_MERGE, WF_VT_WHOLE, 0) \
    X(STORE_Q, 0x7F, WF_VP_0F | WF_VP_F3 | WF_VP_W | WF_VP_ALL, WF_VF_F, WF_VX_S | WF_VX_F3, WF_VS_STORE, WF_VM_MERGE, WF_VT_WHOLE, 0) \
    /* one element in every lane: a vector's lowest or memory, then a general register */ \
    X(REPEAT_B, 0x78, WF_VP_0F38 | WF_VP_66 | WF_VP_ALL, WF_VF_BW, WF_VX_I2, WF_VS_UN, WF_VM_ANY, WF_VT_1, 0) \
    X(REPEAT_W, 0x79, WF_VP_0F38 | WF_VP_66 | WF_VP_ALL, WF_VF_BW, WF_VX_I2, WF_VS_UN, WF_VM_ANY, WF_VT_2, 0) \
    X(REPEAT_D, 0x58, WF_VP_0F38 | WF_VP_66 | WF_VP_ALL, WF_VF_F, WF_VX_I2, WF_VS_UN, WF_VM_ANY, WF_VT_4, 0) \
    X(REPEAT_Q, 0x59, WF_VP_0F38 | WF_VP_66 | WF_VP_W | WF_VP_ALL, WF_VF_F, WF_VX_I2, WF_VS_UN, WF_VM_ANY, WF_VT_8, 0) \
    X(REPEAT_GB, 0x7A, WF_VP_0F38 | WF_VP_66 | WF_VP_ALL, WF_VF_BW, 0, WF_VS_UN_G, WF_VM_ANY, 0, 0) \
    X(REPEAT_GW, 0x7B, WF_VP_0F38 | WF_VP_66 | WF_VP_ALL, WF_VF_BW, 0, WF_VS_UN_G, WF_VM_ANY, 0, 0) \
    X(REPEAT_GD, 0x7C, WF_VP_0F38 | WF_VP_66 | WF_VP_ALL, WF_VF_F, 0, WF_VS_UN_G, WF_VM_ANY, 0, 0) \
    X(REPEAT_GQ, 0x7C, WF_VP_0F38 | WF_VP_66 | WF_VP_W | WF_VP_ALL, WF_VF_F, 0, WF_VS_UN_G, WF_VM_ANY, 0, 0) \
    /* the lowest 4 or 8 bytes from and to a general register, then memory; the rest of a vector becomes 0 */ \
    X(FROM_GD, 0x6E, WF_VP_0F | WF_VP_66 | WF_VP_16, WF_VF_F, WF_VX_66 | WF_VX_16, WF_VS_UN_G, WF_VM_NONE, 0, 0) \
    X(FROM_GQ, 0x6E, WF_VP_0F | WF_VP_66 | WF_VP_W | WF_VP_16, WF_VF_F, WF_VX_66 | WF_VX_W | WF_VX_16, WF_VS_UN_G, WF_VM_NONE, 0, 0) \
    X(TO_GD, 0x7E, WF_VP_0F | WF_VP_66 | WF_VP_16, WF_VF_F, WF_VX_66 | WF_VX_16, WF_VS_TO_G, WF_VM_NONE, 0, 0) \
    X(TO_GQ, 0x7E, WF_VP_0F | WF_VP_66 | WF_VP_W | WF_VP_16, WF_VF_F, WF_VX_66 | WF_VX_W | WF_VX_16, WF_VS_TO_G, WF_VM_NONE, 0, 0) \
    X(LOAD_4, 0x6E, WF_VP_0F | WF_VP_66 | WF_VP_16, WF_VF_F, WF_VX_66 | WF_VX_16, WF_VS_LOAD, WF_VM_NONE, WF_VT_4, 0) \
    X(LOAD_8, 0x7E, WF_VP_0F | WF_VP_F3 | WF_VP_W | WF_VP_16, WF_VF_F, WF_VX_F3 | WF_VX_16, WF_VS_LOAD, WF_VM_NONE, WF_VT_8, 0) \
    X(STORE_4, 0x7E, WF_VP_0F | WF_VP_66 | WF_VP_16, WF_VF_F, WF_VX_66 | WF_VX_16, WF_VS_STORE, WF_VM_NONE, WF_VT_4, 0) \
    X(STORE_8, 0xD6, WF_VP_0F | WF_VP_66 | WF_VP_W | WF_VP_16, WF_VF_F, WF_VX_66 | WF_VX_16, WF_VS_STORE, WF_VM_NONE, WF_VT_8, 0) \
    /* all ones in the lanes that a mask names, zeros in the others */ \
    X(FROM_K_B, 0x28, WF_VP_0F38 | WF_VP_F3 | WF_VP_ALL, WF_VF_BW, 0, WF_VS_UN_K, WF_VM_NONE, 0, 0) \
    X(FROM_K_W, 0x28, WF_VP_0F38 | WF_VP_F3 | WF_VP_W | WF_VP_ALL, WF_VF_BW, 0, WF_VS_UN_K, WF_VM_NONE, 0, 0) \
    X(FROM_K_D, 0x38, WF_VP_0F38 | WF_VP_F3 | WF_VP_ALL, WF_VF_DQ, 0, WF_VS_UN_K, WF_VM_NONE, 0, 0) \
    X(FROM_K_Q, 0x38, WF_VP_0F38 | WF_VP_F3 | WF_VP_W | WF_VP_ALL, WF_VF_DQ, 0, WF_VS_UN_K, WF_VM_NONE, 0, 0) \
    /* each byte's top bit, into a general register. Only VEX has it, so its vector is one of the first 16 */ \
    X(SIGNS_B, 0xD7, WF_VP_0F, WF_VF_NONE, WF_VX_I, WF_VS_SIGNS, WF_VM_NONE, 0, 0) \
    /* integers */ \
    X(ADD_B, 0xFC, WF_VP_0F | WF_VP_66 | WF_VP_ALL, WF_VF_BW, WF_VX_IS, WF_VS_BIN, WF_VM_ANY, WF_VT_WHOLE, 0) \
    X(ADD_W, 0xFD, WF_VP_0F | WF_VP_66 | WF_VP_ALL, WF_VF_BW, WF_VX_IS, WF_VS_BIN, WF_VM_ANY, WF_VT_WHOLE, 0) \
    X(ADD_D, 0xFE, WF_VP_0F | WF_VP_66 | WF_VP_ALL, WF_VF_F, WF_VX_IS, WF_VS_BIN, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    X(ADD_Q, 0xD4, WF_VP_0F | WF_VP_66 | WF_VP_W | WF_VP_ALL, WF_VF_F, WF_VX_IS, WF_VS_BIN, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    X(SUB_B, 0xF8, WF_VP_0F | WF_VP_66 | WF_VP_ALL, WF_VF_BW, WF_VX_I, WF_VS_BIN, WF_VM_ANY, WF_VT_WHOLE, 0) \
    X(SUB_W, 0xF9, WF_VP_0F | WF_VP_66 | WF_VP_ALL, WF_VF_BW, WF_VX_I, WF_VS_BIN, WF_VM_ANY, WF_VT_WHOLE, 0) \
    X(SUB_D, 0xFA, WF_VP_0F | WF_VP_66 | WF_VP_ALL, WF_VF_F, WF_VX_I, WF_VS_BIN, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    X(SUB_Q, 0xFB, WF_VP_0F | WF_VP_66 | WF_VP_W | WF_VP_ALL, WF_VF_F, WF_VX_I, WF_VS_BIN, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    X(MUL_W, 0xD5, WF_VP_0F | WF_VP_66 | WF_VP_ALL, WF_VF_BW, WF_VX_IS, WF_VS_BIN, WF_VM_ANY, WF_VT_WHOLE, 0) \
    X(MUL_D, 0x40, WF_VP_0F38 | WF_VP_66 | WF_VP_ALL, WF_VF_F, WF_VX_IS, WF_VS_BIN, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    X(MUL_Q, 0x40, WF_VP_0F38 | WF_VP_66 | WF_VP_W | WF_VP_ALL, WF_VF_DQ, 0, WF_VS_BIN, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    /* the upper halves of 16-bit products; 64-bit products of the lower halves; sums of pairs of 16-bit products */ \
    X(MULHI_SW, 0xE5, WF_VP_0F | WF_VP_66 | WF_VP_ALL, WF_VF_BW, WF_VX_IS, WF_VS_BIN, WF_VM_ANY, WF_VT_WHOLE, 0) \
    X(MULHI_UW, 0xE4, WF_VP_0F | WF_VP_66 | WF_VP_ALL, WF_VF_BW, WF_VX_IS, WF_VS_BIN, WF_VM_ANY, WF_VT_WHOLE, 0) \
    X(MUL_SDQ, 0x28, WF_VP_0F38 | WF_VP_66 | WF_VP_W | WF_VP_ALL, WF_VF_F, WF_VX_IS, WF_VS_BIN, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    X(MUL_UDQ, 0xF4, WF_VP_0F | WF_VP_66 | WF_VP_W | WF_VP_ALL, WF_VF_F, WF_VX_IS, WF_VS_BIN, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    X(DOT_WD, 0xF5, WF_VP_0F | WF_VP_66 | WF_VP_ALL, WF_VF_BW, WF_VX_IS, WF_VS_BIN, WF_VM_ANY, WF_VT_WHOLE, 0) \
    X(MIN_SB, 0x38, WF_VP_0F38 | WF_VP_66 | WF_VP_ALL, WF_VF_BW, WF_VX_IS, WF_VS_BIN, WF_VM_ANY, WF_VT_WHOLE, 0) \
    X(MIN_SW, 0xEA, WF_VP_0F | WF_VP_66 | WF_VP_ALL, WF_VF_BW, WF_VX_IS, WF_VS_BIN, WF_VM_ANY, WF_VT_WHOLE, 0) \
    X(MIN_SD, 0x39, WF_VP_0F38 | WF_VP_66 | WF_VP_ALL, WF_VF_F, WF_VX_IS, WF_VS_BIN, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    X(MIN_SQ, 0x39, WF_VP_0F38 | WF_VP_66 | WF_VP_W | WF_VP_ALL, WF_VF_F, 0, WF_VS_BIN, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    X(MAX_SB, 0x3C, WF_VP_0F38 | WF_VP_66 | WF_VP_ALL, WF_VF_BW, WF_VX_IS, WF_VS_BIN, WF_VM_ANY, WF_VT_WHOLE, 0) \
    X(MAX_SW, 0xEE, WF_VP_0F | WF_VP_66 | WF_VP_ALL, WF_VF_BW, WF_VX_IS, WF_VS_BIN, WF_VM_ANY, WF_VT_WHOLE, 0) \
    X(MAX_SD, 0x3D, WF_VP_0F38 | WF_VP_66 | WF_VP_ALL, WF_VF_F, WF_VX_IS, WF_VS_BIN, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    X(MAX_SQ, 0x3D, WF_VP_0F38 | WF_VP_66 | WF_VP_W | WF_VP_ALL, WF_VF_F, 0, WF_VS_BIN, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    X(MIN_UB, 0xDA, WF_VP_0F | WF_VP_66 | WF_VP_ALL, WF_VF_BW, WF_VX_IS, WF_VS_BIN, WF_VM_ANY, WF_VT_WHOLE, 0) \
    X(MIN_UW, 0x3A, WF_VP_0F38 | WF_VP_66 | WF_VP_ALL, WF_VF_BW, WF_VX_IS, WF_VS_BIN, WF_VM_ANY, WF_VT_WHOLE, 0) \
    X(MIN_UD, 0x3B, WF_VP_0F38 | WF_VP_66 | WF_VP_ALL, WF_VF_F, WF_VX_IS, WF_VS_BIN, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    X(MIN_UQ, 0x3B, WF_VP_0F38 | WF_VP_66 | WF_VP_W | WF_VP_ALL, WF_VF_F, 0, WF_VS_BIN, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    X(MAX_UB, 0xDE, WF_VP_0F | WF_VP_66 | WF_VP_ALL, WF_VF_BW, WF_VX_IS, WF_VS_BIN, WF_VM_ANY, WF_VT_WHOLE, 0) \
    X(MAX_UW, 0x3E, WF_VP_0F38 | WF_VP_66 | WF_VP_ALL, WF_VF_BW, WF_VX_IS, WF_VS_BIN, WF_VM_ANY, WF_VT_WHOLE, 0) \
    X(MAX_UD, 0x3F, WF_VP_0F38 | WF_VP_66 | WF_VP_ALL, WF_VF_F, WF_VX_IS, WF_VS_BIN, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    X(MAX_UQ, 0x3F, WF_VP_0F38 | WF_VP_66 | WF_VP_W | WF_VP_ALL, WF_VF_F, 0, WF_VS_BIN, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    X(ABS_B, 0x1C, WF_VP_0F38 | WF_VP_66 | WF_VP_ALL, WF_VF_BW, WF_VX_I, WF_VS_UN, WF_VM_ANY, WF_VT_WHOLE, 0) \
    X(ABS_W, 0x1D, WF_VP_0F38 | WF_VP_66 | WF_VP_ALL, WF_VF_BW, WF_VX_I, WF_VS_UN, WF_VM_ANY, WF_VT_WHOLE, 0) \
    X(ABS_D, 0x1E, WF_VP_0F38 | WF_VP_66 | WF_VP_ALL, WF_VF_F, WF_VX_I, WF_VS_UN, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    X(ABS_Q, 0x1F, WF_VP_0F38 | WF_VP_66 | WF_VP_W | WF_VP_ALL, WF_VF_F, 0, WF_VS_UN, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    /* bits, by the size of a masked lane; ANDN is ~src0 & src1. TERN's immediate is the truth table of dst, src1 and the third */ \
    X(AND_D, 0xDB, WF_VP_0F | WF_VP_66 | WF_VP_ALL, WF_VF_F, WF_VX_IS, WF_VS_BIN, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    X(AND_Q, 0xDB, WF_VP_0F | WF_VP_66 | WF_VP_W | WF_VP_ALL, WF_VF_F, WF_VX_IS, WF_VS_BIN, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    X(ANDN_D, 0xDF, WF_VP_0F | WF_VP_66 | WF_VP_ALL, WF_VF_F, WF_VX_I, WF_VS_BIN, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    X(ANDN_Q, 0xDF, WF_VP_0F | WF_VP_66 | WF_VP_W | WF_VP_ALL, WF_VF_F, WF_VX_I, WF_VS_BIN, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    X(OR_D, 0xEB, WF_VP_0F | WF_VP_66 | WF_VP_ALL, WF_VF_F, WF_VX_IS, WF_VS_BIN, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    X(OR_Q, 0xEB, WF_VP_0F | WF_VP_66 | WF_VP_W | WF_VP_ALL, WF_VF_F, WF_VX_IS, WF_VS_BIN, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    X(XOR_D, 0xEF, WF_VP_0F | WF_VP_66 | WF_VP_ALL, WF_VF_F, WF_VX_IS, WF_VS_BIN, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    X(XOR_Q, 0xEF, WF_VP_0F | WF_VP_66 | WF_VP_W | WF_VP_ALL, WF_VF_F, WF_VX_IS, WF_VS_BIN, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    X(TERN_D, 0x25, WF_VP_0F3A | WF_VP_66 | WF_VP_ALL, WF_VF_F, 0, WF_VS_TRI, WF_VM_ANY, WF_VT_WHOLE_R, BUSTER_WF_VE_IMM) \
    X(TERN_Q, 0x25, WF_VP_0F3A | WF_VP_66 | WF_VP_W | WF_VP_ALL, WF_VF_F, 0, WF_VS_TRI, WF_VM_ANY, WF_VT_WHOLE_R, BUSTER_WF_VE_IMM) \
    /* shifts by a count for each lane, then by the immediate */ \
    X(SHLV_W, 0x12, WF_VP_0F38 | WF_VP_66 | WF_VP_W | WF_VP_ALL, WF_VF_BW, 0, WF_VS_BIN, WF_VM_ANY, WF_VT_WHOLE, 0) \
    X(SHLV_D, 0x47, WF_VP_0F38 | WF_VP_66 | WF_VP_ALL, WF_VF_F, WF_VX_I2, WF_VS_BIN, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    X(SHLV_Q, 0x47, WF_VP_0F38 | WF_VP_66 | WF_VP_W | WF_VP_ALL, WF_VF_F, WF_VX_I2W, WF_VS_BIN, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    X(SHRV_W, 0x10, WF_VP_0F38 | WF_VP_66 | WF_VP_W | WF_VP_ALL, WF_VF_BW, 0, WF_VS_BIN, WF_VM_ANY, WF_VT_WHOLE, 0) \
    X(SHRV_D, 0x45, WF_VP_0F38 | WF_VP_66 | WF_VP_ALL, WF_VF_F, WF_VX_I2, WF_VS_BIN, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    X(SHRV_Q, 0x45, WF_VP_0F38 | WF_VP_66 | WF_VP_W | WF_VP_ALL, WF_VF_F, WF_VX_I2W, WF_VS_BIN, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    X(SARV_W, 0x11, WF_VP_0F38 | WF_VP_66 | WF_VP_W | WF_VP_ALL, WF_VF_BW, 0, WF_VS_BIN, WF_VM_ANY, WF_VT_WHOLE, 0) \
    X(SARV_D, 0x46, WF_VP_0F38 | WF_VP_66 | WF_VP_ALL, WF_VF_F, WF_VX_I2, WF_VS_BIN, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    X(SARV_Q, 0x46, WF_VP_0F38 | WF_VP_66 | WF_VP_W | WF_VP_ALL, WF_VF_F, 0, WF_VS_BIN, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    X(SHLI_W, 0x71, WF_VP_0F | WF_VP_66 | WF_VP_ALL, WF_VF_BW, WF_VX_I, WF_VS_SHIFT, WF_VM_ANY, WF_VT_WHOLE, BUSTER_WF_VE_IMM | 6) \
    X(SHLI_D, 0x72, WF_VP_0F | WF_VP_66 | WF_VP_ALL, WF_VF_F, WF_VX_I, WF_VS_SHIFT, WF_VM_ANY, WF_VT_WHOLE_R, BUSTER_WF_VE_IMM | 6) \
    X(SHLI_Q, 0x73, WF_VP_0F | WF_VP_66 | WF_VP_W | WF_VP_ALL, WF_VF_F, WF_VX_I, WF_VS_SHIFT, WF_VM_ANY, WF_VT_WHOLE_R, BUSTER_WF_VE_IMM | 6) \
    X(SHRI_W, 0x71, WF_VP_0F | WF_VP_66 | WF_VP_ALL, WF_VF_BW, WF_VX_I, WF_VS_SHIFT, WF_VM_ANY, WF_VT_WHOLE, BUSTER_WF_VE_IMM | 2) \
    X(SHRI_D, 0x72, WF_VP_0F | WF_VP_66 | WF_VP_ALL, WF_VF_F, WF_VX_I, WF_VS_SHIFT, WF_VM_ANY, WF_VT_WHOLE_R, BUSTER_WF_VE_IMM | 2) \
    X(SHRI_Q, 0x73, WF_VP_0F | WF_VP_66 | WF_VP_W | WF_VP_ALL, WF_VF_F, WF_VX_I, WF_VS_SHIFT, WF_VM_ANY, WF_VT_WHOLE_R, BUSTER_WF_VE_IMM | 2) \
    X(SARI_W, 0x71, WF_VP_0F | WF_VP_66 | WF_VP_ALL, WF_VF_BW, WF_VX_I, WF_VS_SHIFT, WF_VM_ANY, WF_VT_WHOLE, BUSTER_WF_VE_IMM | 4) \
    X(SARI_D, 0x72, WF_VP_0F | WF_VP_66 | WF_VP_ALL, WF_VF_F, WF_VX_I, WF_VS_SHIFT, WF_VM_ANY, WF_VT_WHOLE_R, BUSTER_WF_VE_IMM | 4) \
    X(SARI_Q, 0x72, WF_VP_0F | WF_VP_66 | WF_VP_W | WF_VP_ALL, WF_VF_F, 0, WF_VS_SHIFT, WF_VM_ANY, WF_VT_WHOLE_R, BUSTER_WF_VE_IMM | 4) \
    /* comparisons, signed and unsigned, by the immediate: 0 ==, 1 <, 2 <=, 4 !=, 5 >=, 6 >; whether src0 & src1 is not 0, is 0 */ \
    X(CMP_SB, 0x3F, WF_VP_0F3A | WF_VP_66 | WF_VP_ALL, WF_VF_BW, 0, WF_VS_CMP, WF_VM_MERGE, WF_VT_WHOLE, BUSTER_WF_VE_IMM) \
    X(CMP_SW, 0x3F, WF_VP_0F3A | WF_VP_66 | WF_VP_W | WF_VP_ALL, WF_VF_BW, 0, WF_VS_CMP, WF_VM_MERGE, WF_VT_WHOLE, BUSTER_WF_VE_IMM) \
    X(CMP_SD, 0x1F, WF_VP_0F3A | WF_VP_66 | WF_VP_ALL, WF_VF_F, 0, WF_VS_CMP, WF_VM_MERGE, WF_VT_WHOLE_R, BUSTER_WF_VE_IMM) \
    X(CMP_SQ, 0x1F, WF_VP_0F3A | WF_VP_66 | WF_VP_W | WF_VP_ALL, WF_VF_F, 0, WF_VS_CMP, WF_VM_MERGE, WF_VT_WHOLE_R, BUSTER_WF_VE_IMM) \
    X(CMP_UB, 0x3E, WF_VP_0F3A | WF_VP_66 | WF_VP_ALL, WF_VF_BW, 0, WF_VS_CMP, WF_VM_MERGE, WF_VT_WHOLE, BUSTER_WF_VE_IMM) \
    X(CMP_UW, 0x3E, WF_VP_0F3A | WF_VP_66 | WF_VP_W | WF_VP_ALL, WF_VF_BW, 0, WF_VS_CMP, WF_VM_MERGE, WF_VT_WHOLE, BUSTER_WF_VE_IMM) \
    X(CMP_UD, 0x1E, WF_VP_0F3A | WF_VP_66 | WF_VP_ALL, WF_VF_F, 0, WF_VS_CMP, WF_VM_MERGE, WF_VT_WHOLE_R, BUSTER_WF_VE_IMM) \
    X(CMP_UQ, 0x1E, WF_VP_0F3A | WF_VP_66 | WF_VP_W | WF_VP_ALL, WF_VF_F, 0, WF_VS_CMP, WF_VM_MERGE, WF_VT_WHOLE_R, BUSTER_WF_VE_IMM) \
    X(TEST_B, 0x26, WF_VP_0F38 | WF_VP_66 | WF_VP_ALL, WF_VF_BW, 0, WF_VS_CMP, WF_VM_MERGE, WF_VT_WHOLE, 0) \
    X(TEST_W, 0x26, WF_VP_0F38 | WF_VP_66 | WF_VP_W | WF_VP_ALL, WF_VF_BW, 0, WF_VS_CMP, WF_VM_MERGE, WF_VT_WHOLE, 0) \
    X(TEST_D, 0x27, WF_VP_0F38 | WF_VP_66 | WF_VP_ALL, WF_VF_F, 0, WF_VS_CMP, WF_VM_MERGE, WF_VT_WHOLE_R, 0) \
    X(TEST_Q, 0x27, WF_VP_0F38 | WF_VP_66 | WF_VP_W | WF_VP_ALL, WF_VF_F, 0, WF_VS_CMP, WF_VM_MERGE, WF_VT_WHOLE_R, 0) \
    X(TESTN_B, 0x26, WF_VP_0F38 | WF_VP_F3 | WF_VP_ALL, WF_VF_BW, 0, WF_VS_CMP, WF_VM_MERGE, WF_VT_WHOLE, 0) \
    X(TESTN_W, 0x26, WF_VP_0F38 | WF_VP_F3 | WF_VP_W | WF_VP_ALL, WF_VF_BW, 0, WF_VS_CMP, WF_VM_MERGE, WF_VT_WHOLE, 0) \
    X(TESTN_D, 0x27, WF_VP_0F38 | WF_VP_F3 | WF_VP_ALL, WF_VF_F, 0, WF_VS_CMP, WF_VM_MERGE, WF_VT_WHOLE_R, 0) \
    X(TESTN_Q, 0x27, WF_VP_0F38 | WF_VP_F3 | WF_VP_W | WF_VP_ALL, WF_VF_F, 0, WF_VS_CMP, WF_VM_MERGE, WF_VT_WHOLE_R, 0) \
    X(EQ_B, 0x74, WF_VP_0F | WF_VP_66 | WF_VP_ALL, WF_VF_BW, 0, WF_VS_CMP, WF_VM_MERGE, WF_VT_WHOLE, 0) \
    X(EQ_D, 0x76, WF_VP_0F | WF_VP_66 | WF_VP_ALL, WF_VF_F, 0, WF_VS_CMP, WF_VM_MERGE, WF_VT_WHOLE_R, 0) \
    X(EQ_Q, 0x29, WF_VP_0F38 | WF_VP_66 | WF_VP_W | WF_VP_ALL, WF_VF_F, 0, WF_VS_CMP, WF_VM_MERGE, WF_VT_WHOLE_R, 0) \
    /* carry-less multiplication of two 64-bit halves selected by the immediate; unmasked */ \
    X(CLMUL_Q, 0x44, WF_VP_0F3A | WF_VP_66 | WF_VP_ALL, WF_VF_VPCLMULQDQ, WF_VX_AVX | WF_VX_66 | WF_VX_LENGTHS, WF_VS_BIN, WF_VM_NONE, WF_VT_WHOLE, BUSTER_WF_VE_IMM) \
    /* floating point; a comparison's immediate is vcmpps's predicate */ \
    X(CMP_PS, 0xC2, WF_VP_0F | WF_VP_ALL, WF_VF_F, 0, WF_VS_CMP, WF_VM_MERGE, WF_VT_WHOLE_R, BUSTER_WF_VE_IMM) \
    X(CMP_PD, 0xC2, WF_VP_0F | WF_VP_66 | WF_VP_W | WF_VP_ALL, WF_VF_F, 0, WF_VS_CMP, WF_VM_MERGE, WF_VT_WHOLE_R, BUSTER_WF_VE_IMM) \
    X(ADD_PS, 0x58, WF_VP_0F | WF_VP_ALL, WF_VF_F, WF_VX_S | WF_VX_SWAP, WF_VS_BIN, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    X(ADD_PD, 0x58, WF_VP_0F | WF_VP_66 | WF_VP_W | WF_VP_ALL, WF_VF_F, WF_VX_D | WF_VX_SWAP, WF_VS_BIN, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    X(SUB_PS, 0x5C, WF_VP_0F | WF_VP_ALL, WF_VF_F, WF_VX_S, WF_VS_BIN, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    X(SUB_PD, 0x5C, WF_VP_0F | WF_VP_66 | WF_VP_W | WF_VP_ALL, WF_VF_F, WF_VX_D, WF_VS_BIN, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    X(MUL_PS, 0x59, WF_VP_0F | WF_VP_ALL, WF_VF_F, WF_VX_S | WF_VX_SWAP, WF_VS_BIN, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    X(MUL_PD, 0x59, WF_VP_0F | WF_VP_66 | WF_VP_W | WF_VP_ALL, WF_VF_F, WF_VX_D | WF_VX_SWAP, WF_VS_BIN, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    X(DIV_PS, 0x5E, WF_VP_0F | WF_VP_ALL, WF_VF_F, WF_VX_S, WF_VS_BIN, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    X(DIV_PD, 0x5E, WF_VP_0F | WF_VP_66 | WF_VP_W | WF_VP_ALL, WF_VF_F, WF_VX_D, WF_VS_BIN, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    X(MIN_PS, 0x5D, WF_VP_0F | WF_VP_ALL, WF_VF_F, WF_VX_S, WF_VS_BIN, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    X(MIN_PD, 0x5D, WF_VP_0F | WF_VP_66 | WF_VP_W | WF_VP_ALL, WF_VF_F, WF_VX_D, WF_VS_BIN, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    X(MAX_PS, 0x5F, WF_VP_0F | WF_VP_ALL, WF_VF_F, WF_VX_S, WF_VS_BIN, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    X(MAX_PD, 0x5F, WF_VP_0F | WF_VP_66 | WF_VP_W | WF_VP_ALL, WF_VF_F, WF_VX_D, WF_VS_BIN, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    X(SQRT_PS, 0x51, WF_VP_0F | WF_VP_ALL, WF_VF_F, WF_VX_S, WF_VS_UN, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    X(SQRT_PD, 0x51, WF_VP_0F | WF_VP_66 | WF_VP_W | WF_VP_ALL, WF_VF_F, WF_VX_D, WF_VS_UN, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    X(ROUND_PS, 0x08, WF_VP_0F3A | WF_VP_66 | WF_VP_ALL, WF_VF_F, 0, WF_VS_UN, WF_VM_ANY, WF_VT_WHOLE_R, BUSTER_WF_VE_IMM) \
    X(ROUND_PD, 0x09, WF_VP_0F3A | WF_VP_66 | WF_VP_W | WF_VP_ALL, WF_VF_F, 0, WF_VS_UN, WF_VM_ANY, WF_VT_WHOLE_R, BUSTER_WF_VE_IMM) \
    /* fused: 213 is dst = src1 * dst + third, 231 dst = src1 * third + dst, 132 dst = dst * third + src1 */ \
    X(MADD213_PS, 0xA8, WF_VP_0F38 | WF_VP_66 | WF_VP_ALL, WF_VF_F, WF_VX_FS, WF_VS_TRI, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    X(MADD213_PD, 0xA8, WF_VP_0F38 | WF_VP_66 | WF_VP_W | WF_VP_ALL, WF_VF_F, WF_VX_FD, WF_VS_TRI, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    X(MSUB213_PS, 0xAA, WF_VP_0F38 | WF_VP_66 | WF_VP_ALL, WF_VF_F, WF_VX_FS, WF_VS_TRI, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    X(MSUB213_PD, 0xAA, WF_VP_0F38 | WF_VP_66 | WF_VP_W | WF_VP_ALL, WF_VF_F, WF_VX_FD, WF_VS_TRI, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    X(NMADD213_PS, 0xAC, WF_VP_0F38 | WF_VP_66 | WF_VP_ALL, WF_VF_F, WF_VX_FS, WF_VS_TRI, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    X(NMADD213_PD, 0xAC, WF_VP_0F38 | WF_VP_66 | WF_VP_W | WF_VP_ALL, WF_VF_F, WF_VX_FD, WF_VS_TRI, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    X(NMSUB213_PS, 0xAE, WF_VP_0F38 | WF_VP_66 | WF_VP_ALL, WF_VF_F, WF_VX_FS, WF_VS_TRI, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    X(NMSUB213_PD, 0xAE, WF_VP_0F38 | WF_VP_66 | WF_VP_W | WF_VP_ALL, WF_VF_F, WF_VX_FD, WF_VS_TRI, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    X(MADD231_PS, 0xB8, WF_VP_0F38 | WF_VP_66 | WF_VP_ALL, WF_VF_F, WF_VX_FS, WF_VS_TRI, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    X(MADD231_PD, 0xB8, WF_VP_0F38 | WF_VP_66 | WF_VP_W | WF_VP_ALL, WF_VF_F, WF_VX_FD, WF_VS_TRI, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    X(MSUB231_PS, 0xBA, WF_VP_0F38 | WF_VP_66 | WF_VP_ALL, WF_VF_F, WF_VX_FS, WF_VS_TRI, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    X(MSUB231_PD, 0xBA, WF_VP_0F38 | WF_VP_66 | WF_VP_W | WF_VP_ALL, WF_VF_F, WF_VX_FD, WF_VS_TRI, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    X(NMADD231_PS, 0xBC, WF_VP_0F38 | WF_VP_66 | WF_VP_ALL, WF_VF_F, WF_VX_FS, WF_VS_TRI, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    X(NMADD231_PD, 0xBC, WF_VP_0F38 | WF_VP_66 | WF_VP_W | WF_VP_ALL, WF_VF_F, WF_VX_FD, WF_VS_TRI, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    X(NMSUB231_PS, 0xBE, WF_VP_0F38 | WF_VP_66 | WF_VP_ALL, WF_VF_F, WF_VX_FS, WF_VS_TRI, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    X(NMSUB231_PD, 0xBE, WF_VP_0F38 | WF_VP_66 | WF_VP_W | WF_VP_ALL, WF_VF_F, WF_VX_FD, WF_VS_TRI, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    X(MADD132_PS, 0x98, WF_VP_0F38 | WF_VP_66 | WF_VP_ALL, WF_VF_F, WF_VX_FS, WF_VS_TRI, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    X(MADD132_PD, 0x98, WF_VP_0F38 | WF_VP_66 | WF_VP_W | WF_VP_ALL, WF_VF_F, WF_VX_FD, WF_VS_TRI, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    X(MSUB132_PS, 0x9A, WF_VP_0F38 | WF_VP_66 | WF_VP_ALL, WF_VF_F, WF_VX_FS, WF_VS_TRI, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    X(MSUB132_PD, 0x9A, WF_VP_0F38 | WF_VP_66 | WF_VP_W | WF_VP_ALL, WF_VF_F, WF_VX_FD, WF_VS_TRI, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    X(NMADD132_PS, 0x9C, WF_VP_0F38 | WF_VP_66 | WF_VP_ALL, WF_VF_F, WF_VX_FS, WF_VS_TRI, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    X(NMADD132_PD, 0x9C, WF_VP_0F38 | WF_VP_66 | WF_VP_W | WF_VP_ALL, WF_VF_F, WF_VX_FD, WF_VS_TRI, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    X(NMSUB132_PS, 0x9E, WF_VP_0F38 | WF_VP_66 | WF_VP_ALL, WF_VF_F, WF_VX_FS, WF_VS_TRI, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    X(NMSUB132_PD, 0x9E, WF_VP_0F38 | WF_VP_66 | WF_VP_W | WF_VP_ALL, WF_VF_F, WF_VX_FD, WF_VS_TRI, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    /* src1's lanes where the mask is set, src0's elsewhere */ \
    X(BLEND_B, 0x66, WF_VP_0F38 | WF_VP_66 | WF_VP_ALL, WF_VF_BW, 0, WF_VS_BIN, WF_VM_ANY, WF_VT_WHOLE, 0) \
    X(BLEND_W, 0x66, WF_VP_0F38 | WF_VP_66 | WF_VP_W | WF_VP_ALL, WF_VF_BW, 0, WF_VS_BIN, WF_VM_ANY, WF_VT_WHOLE, 0) \
    X(BLEND_D, 0x64, WF_VP_0F38 | WF_VP_66 | WF_VP_ALL, WF_VF_F, 0, WF_VS_BIN, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    X(BLEND_Q, 0x64, WF_VP_0F38 | WF_VP_66 | WF_VP_W | WF_VP_ALL, WF_VF_F, 0, WF_VS_BIN, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    /* the masked lanes next to each other at the start, and back */ \
    X(COMPRESS_B, 0x63, WF_VP_0F38 | WF_VP_66 | WF_VP_ALL, WF_VF_VBMI2, 0, WF_VS_NARROW, WF_VM_ANY, WF_VT_1, 0) \
    X(COMPRESS_W, 0x63, WF_VP_0F38 | WF_VP_66 | WF_VP_W | WF_VP_ALL, WF_VF_VBMI2, 0, WF_VS_NARROW, WF_VM_ANY, WF_VT_2, 0) \
    X(COMPRESS_D, 0x8B, WF_VP_0F38 | WF_VP_66 | WF_VP_ALL, WF_VF_F, 0, WF_VS_NARROW, WF_VM_ANY, WF_VT_4, 0) \
    X(COMPRESS_Q, 0x8B, WF_VP_0F38 | WF_VP_66 | WF_VP_W | WF_VP_ALL, WF_VF_F, 0, WF_VS_NARROW, WF_VM_ANY, WF_VT_8, 0) \
    X(EXPAND_B, 0x62, WF_VP_0F38 | WF_VP_66 | WF_VP_ALL, WF_VF_VBMI2, 0, WF_VS_UN, WF_VM_ANY, WF_VT_1, 0) \
    X(EXPAND_W, 0x62, WF_VP_0F38 | WF_VP_66 | WF_VP_W | WF_VP_ALL, WF_VF_VBMI2, 0, WF_VS_UN, WF_VM_ANY, WF_VT_2, 0) \
    X(EXPAND_D, 0x89, WF_VP_0F38 | WF_VP_66 | WF_VP_ALL, WF_VF_F, 0, WF_VS_UN, WF_VM_ANY, WF_VT_4, 0) \
    X(EXPAND_Q, 0x89, WF_VP_0F38 | WF_VP_66 | WF_VP_W | WF_VP_ALL, WF_VF_F, 0, WF_VS_UN, WF_VM_ANY, WF_VT_8, 0) \
    /* src1's lanes that src0 numbers; the lanes of two tables: dst and the third by src1, or src1 and the third by dst */ \
    X(PERM_B, 0x8D, WF_VP_0F38 | WF_VP_66 | WF_VP_ALL, WF_VF_VBMI, 0, WF_VS_BIN, WF_VM_ANY, WF_VT_WHOLE, 0) \
    X(PERM_W, 0x8D, WF_VP_0F38 | WF_VP_66 | WF_VP_W | WF_VP_ALL, WF_VF_BW, 0, WF_VS_BIN, WF_VM_ANY, WF_VT_WHOLE, 0) \
    X(PERM_D, 0x36, WF_VP_0F38 | WF_VP_66 | WF_VP_32_64, WF_VF_F, WF_VX_AVX2 | WF_VX_66 | WF_VX_32, WF_VS_BIN, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    X(PERM_Q, 0x36, WF_VP_0F38 | WF_VP_66 | WF_VP_W | WF_VP_32_64, WF_VF_F, 0, WF_VS_BIN, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    X(PERM2T_B, 0x7D, WF_VP_0F38 | WF_VP_66 | WF_VP_ALL, WF_VF_VBMI, 0, WF_VS_TRI, WF_VM_ANY, WF_VT_WHOLE, 0) \
    X(PERM2T_W, 0x7D, WF_VP_0F38 | WF_VP_66 | WF_VP_W | WF_VP_ALL, WF_VF_BW, 0, WF_VS_TRI, WF_VM_ANY, WF_VT_WHOLE, 0) \
    X(PERM2T_D, 0x7E, WF_VP_0F38 | WF_VP_66 | WF_VP_ALL, WF_VF_F, 0, WF_VS_TRI, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    X(PERM2T_Q, 0x7E, WF_VP_0F38 | WF_VP_66 | WF_VP_W | WF_VP_ALL, WF_VF_F, 0, WF_VS_TRI, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    X(PERM2I_B, 0x75, WF_VP_0F38 | WF_VP_66 | WF_VP_ALL, WF_VF_VBMI, 0, WF_VS_TRI, WF_VM_ANY, WF_VT_WHOLE, 0) \
    X(PERM2I_W, 0x75, WF_VP_0F38 | WF_VP_66 | WF_VP_W | WF_VP_ALL, WF_VF_BW, 0, WF_VS_TRI, WF_VM_ANY, WF_VT_WHOLE, 0) \
    X(PERM2I_D, 0x76, WF_VP_0F38 | WF_VP_66 | WF_VP_ALL, WF_VF_F, 0, WF_VS_TRI, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    X(PERM2I_Q, 0x76, WF_VP_0F38 | WF_VP_66 | WF_VP_W | WF_VP_ALL, WF_VF_F, 0, WF_VS_TRI, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    /* within each 16 bytes: bytes by src1, 32-bit lanes by the immediate; src0:src1 moved down by the immediate's lanes */ \
    X(SHUF_B, 0x00, WF_VP_0F38 | WF_VP_66 | WF_VP_ALL, WF_VF_BW, WF_VX_I, WF_VS_BIN, WF_VM_ANY, WF_VT_WHOLE, 0) \
    X(SHUF_D, 0x70, WF_VP_0F | WF_VP_66 | WF_VP_ALL, WF_VF_F, WF_VX_I, WF_VS_UN, WF_VM_ANY, WF_VT_WHOLE_R, BUSTER_WF_VE_IMM) \
    X(ALIGN_D, 0x03, WF_VP_0F3A | WF_VP_66 | WF_VP_ALL, WF_VF_F, 0, WF_VS_BIN, WF_VM_ANY, WF_VT_WHOLE_R, BUSTER_WF_VE_IMM) \
    X(ALIGN_Q, 0x03, WF_VP_0F3A | WF_VP_66 | WF_VP_W | WF_VP_ALL, WF_VF_F, 0, WF_VS_BIN, WF_VM_ANY, WF_VT_WHOLE_R, BUSTER_WF_VE_IMM) \
    /* the 16 or 32 bytes that the immediate numbers, out of a longer vector and into one */ \
    X(GET_16, 0x39, WF_VP_0F3A | WF_VP_66 | WF_VP_32_64, WF_VF_F, WF_VX_AVX2 | WF_VX_66 | WF_VX_32, WF_VS_NARROW, WF_VM_ANY, WF_VT_16, BUSTER_WF_VE_IMM) \
    X(GET_32, 0x3B, WF_VP_0F3A | WF_VP_66 | WF_VP_W | WF_VP_64, WF_VF_F, 0, WF_VS_NARROW, WF_VM_ANY, WF_VT_32, BUSTER_WF_VE_IMM) \
    X(PUT_16, 0x38, WF_VP_0F3A | WF_VP_66 | WF_VP_32_64, WF_VF_F, WF_VX_AVX2 | WF_VX_66 | WF_VX_32, WF_VS_BIN, WF_VM_ANY, WF_VT_16, BUSTER_WF_VE_IMM) \
    X(PUT_32, 0x3A, WF_VP_0F3A | WF_VP_66 | WF_VP_W | WF_VP_64, WF_VF_F, 0, WF_VS_BIN, WF_VM_ANY, WF_VT_32, BUSTER_WF_VE_IMM) \
    /* wider integers with zeros, with the sign, and narrower ones */ \
    X(ZEXT_BW, 0x30, WF_VP_0F38 | WF_VP_66 | WF_VP_ALL, WF_VF_BW, WF_VX_I, WF_VS_UN, WF_VM_ANY, WF_VT_HALF, 0) \
    X(ZEXT_BD, 0x31, WF_VP_0F38 | WF_VP_66 | WF_VP_ALL, WF_VF_F, WF_VX_I, WF_VS_UN, WF_VM_ANY, WF_VT_QUARTER, 0) \
    X(ZEXT_BQ, 0x32, WF_VP_0F38 | WF_VP_66 | WF_VP_ALL, WF_VF_F, WF_VX_I, WF_VS_UN, WF_VM_ANY, WF_VT_EIGHTH, 0) \
    X(ZEXT_WD, 0x33, WF_VP_0F38 | WF_VP_66 | WF_VP_ALL, WF_VF_F, WF_VX_I, WF_VS_UN, WF_VM_ANY, WF_VT_HALF, 0) \
    X(ZEXT_WQ, 0x34, WF_VP_0F38 | WF_VP_66 | WF_VP_ALL, WF_VF_F, WF_VX_I, WF_VS_UN, WF_VM_ANY, WF_VT_QUARTER, 0) \
    X(ZEXT_DQ, 0x35, WF_VP_0F38 | WF_VP_66 | WF_VP_ALL, WF_VF_F, WF_VX_I, WF_VS_UN, WF_VM_ANY, WF_VT_HALF, 0) \
    X(SEXT_BW, 0x20, WF_VP_0F38 | WF_VP_66 | WF_VP_ALL, WF_VF_BW, WF_VX_I, WF_VS_UN, WF_VM_ANY, WF_VT_HALF, 0) \
    X(SEXT_BD, 0x21, WF_VP_0F38 | WF_VP_66 | WF_VP_ALL, WF_VF_F, WF_VX_I, WF_VS_UN, WF_VM_ANY, WF_VT_QUARTER, 0) \
    X(SEXT_BQ, 0x22, WF_VP_0F38 | WF_VP_66 | WF_VP_ALL, WF_VF_F, WF_VX_I, WF_VS_UN, WF_VM_ANY, WF_VT_EIGHTH, 0) \
    X(SEXT_WD, 0x23, WF_VP_0F38 | WF_VP_66 | WF_VP_ALL, WF_VF_F, WF_VX_I, WF_VS_UN, WF_VM_ANY, WF_VT_HALF, 0) \
    X(SEXT_WQ, 0x24, WF_VP_0F38 | WF_VP_66 | WF_VP_ALL, WF_VF_F, WF_VX_I, WF_VS_UN, WF_VM_ANY, WF_VT_QUARTER, 0) \
    X(SEXT_DQ, 0x25, WF_VP_0F38 | WF_VP_66 | WF_VP_ALL, WF_VF_F, WF_VX_I, WF_VS_UN, WF_VM_ANY, WF_VT_HALF, 0) \
    X(TRUNC_WB, 0x30, WF_VP_0F38 | WF_VP_F3 | WF_VP_ALL, WF_VF_BW, 0, WF_VS_NARROW, WF_VM_ANY, WF_VT_HALF, 0) \
    X(TRUNC_DB, 0x31, WF_VP_0F38 | WF_VP_F3 | WF_VP_ALL, WF_VF_F, 0, WF_VS_NARROW, WF_VM_ANY, WF_VT_QUARTER, 0) \
    X(TRUNC_QB, 0x32, WF_VP_0F38 | WF_VP_F3 | WF_VP_ALL, WF_VF_F, 0, WF_VS_NARROW, WF_VM_ANY, WF_VT_EIGHTH, 0) \
    X(TRUNC_DW, 0x33, WF_VP_0F38 | WF_VP_F3 | WF_VP_ALL, WF_VF_F, 0, WF_VS_NARROW, WF_VM_ANY, WF_VT_HALF, 0) \
    X(TRUNC_QW, 0x34, WF_VP_0F38 | WF_VP_F3 | WF_VP_ALL, WF_VF_F, 0, WF_VS_NARROW, WF_VM_ANY, WF_VT_QUARTER, 0) \
    X(TRUNC_QD, 0x35, WF_VP_0F38 | WF_VP_F3 | WF_VP_ALL, WF_VF_F, 0, WF_VS_NARROW, WF_VM_ANY, WF_VT_HALF, 0) \
    /* between integers, signed or unsigned, and floating point: lanes of one size, wider ones, narrower ones */ \
    X(SD_TO_PS, 0x5B, WF_VP_0F | WF_VP_ALL, WF_VF_F, WF_VX_S, WF_VS_UN, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    X(UD_TO_PS, 0x7A, WF_VP_0F | WF_VP_F2 | WF_VP_ALL, WF_VF_F, 0, WF_VS_UN, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    X(SQ_TO_PD, 0xE6, WF_VP_0F | WF_VP_F3 | WF_VP_W | WF_VP_ALL, WF_VF_DQ, 0, WF_VS_UN, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    X(UQ_TO_PD, 0x7A, WF_VP_0F | WF_VP_F3 | WF_VP_W | WF_VP_ALL, WF_VF_DQ, 0, WF_VS_UN, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    X(PS_TO_SD, 0x5B, WF_VP_0F | WF_VP_F3 | WF_VP_ALL, WF_VF_F, WF_VX_S | WF_VX_F3, WF_VS_UN, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    X(PS_TO_UD, 0x78, WF_VP_0F | WF_VP_ALL, WF_VF_F, 0, WF_VS_UN, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    X(PD_TO_SQ, 0x7A, WF_VP_0F | WF_VP_66 | WF_VP_W | WF_VP_ALL, WF_VF_DQ, 0, WF_VS_UN, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    X(PD_TO_UQ, 0x78, WF_VP_0F | WF_VP_66 | WF_VP_W | WF_VP_ALL, WF_VF_DQ, 0, WF_VS_UN, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    X(SD_TO_PD, 0xE6, WF_VP_0F | WF_VP_F3 | WF_VP_ALL, WF_VF_F, WF_VX_S | WF_VX_F3, WF_VS_UN, WF_VM_ANY, WF_VT_HALF_R, 0) \
    X(UD_TO_PD, 0x7A, WF_VP_0F | WF_VP_F3 | WF_VP_ALL, WF_VF_F, 0, WF_VS_UN, WF_VM_ANY, WF_VT_HALF_R, 0) \
    X(PS_TO_PD, 0x5A, WF_VP_0F | WF_VP_ALL, WF_VF_F, WF_VX_S, WF_VS_UN, WF_VM_ANY, WF_VT_HALF_R, 0) \
    X(PS_TO_SQ, 0x7A, WF_VP_0F | WF_VP_66 | WF_VP_ALL, WF_VF_DQ, 0, WF_VS_UN, WF_VM_ANY, WF_VT_HALF_R, 0) \
    X(PS_TO_UQ, 0x78, WF_VP_0F | WF_VP_66 | WF_VP_ALL, WF_VF_DQ, 0, WF_VS_UN, WF_VM_ANY, WF_VT_HALF_R, 0) \
    X(PD_TO_PS, 0x5A, WF_VP_0F | WF_VP_66 | WF_VP_W | WF_VP_ALL, WF_VF_F, WF_VX_D, WF_VS_UN, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    X(PD_TO_SD, 0xE6, WF_VP_0F | WF_VP_66 | WF_VP_W | WF_VP_ALL, WF_VF_F, WF_VX_D, WF_VS_UN, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    X(PD_TO_UD, 0x78, WF_VP_0F | WF_VP_W | WF_VP_ALL, WF_VF_F, 0, WF_VS_UN, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    X(SQ_TO_PS, 0x5B, WF_VP_0F | WF_VP_W | WF_VP_ALL, WF_VF_DQ, 0, WF_VS_UN, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    X(UQ_TO_PS, 0x7A, WF_VP_0F | WF_VP_F2 | WF_VP_W | WF_VP_ALL, WF_VF_DQ, 0, WF_VS_UN, WF_VM_ANY, WF_VT_WHOLE_R, 0) \
    /* each lane at an address of its own: the index's lanes, then the data's */ \
    X(GATHER_DD, 0x90, WF_VP_0F38 | WF_VP_66 | WF_VP_ALL, WF_VF_F, 0, WF_VS_GATHER, WF_VM_NEEDED, WF_VT_4, 0) \
    X(GATHER_DQ, 0x90, WF_VP_0F38 | WF_VP_66 | WF_VP_W | WF_VP_ALL, WF_VF_F, 0, WF_VS_GATHER, WF_VM_NEEDED, WF_VT_8, 0) \
    X(GATHER_QD, 0x91, WF_VP_0F38 | WF_VP_66 | WF_VP_ALL, WF_VF_F, 0, WF_VS_GATHER, WF_VM_NEEDED, WF_VT_4, 0) \
    X(GATHER_QQ, 0x91, WF_VP_0F38 | WF_VP_66 | WF_VP_W | WF_VP_ALL, WF_VF_F, 0, WF_VS_GATHER, WF_VM_NEEDED, WF_VT_8, 0) \
    X(SCATTER_DD, 0xA0, WF_VP_0F38 | WF_VP_66 | WF_VP_ALL, WF_VF_F, 0, WF_VS_SCATTER, WF_VM_NEEDED, WF_VT_4, 0) \
    X(SCATTER_DQ, 0xA0, WF_VP_0F38 | WF_VP_66 | WF_VP_W | WF_VP_ALL, WF_VF_F, 0, WF_VS_SCATTER, WF_VM_NEEDED, WF_VT_8, 0) \
    X(SCATTER_QD, 0xA1, WF_VP_0F38 | WF_VP_66 | WF_VP_ALL, WF_VF_F, 0, WF_VS_SCATTER, WF_VM_NEEDED, WF_VT_4, 0) \
    X(SCATTER_QQ, 0xA1, WF_VP_0F38 | WF_VP_66 | WF_VP_W | WF_VP_ALL, WF_VF_F, 0, WF_VS_SCATTER, WF_VM_NEEDED, WF_VT_8, 0) \
    /* on masks of 1, 2, 4 or 8 bytes, always VEX. K_ANDN is ~src0 & src1, K_UNPACK src0 above src1; K_ORTEST sets ZF when the */ \
    /* OR of both is 0 and CF when it is all ones, K_TEST ZF when src0 & src1 is 0 and CF when ~src0 & src1 is */ \
    X(K_MOV, 0x90, WF_VP_0F, WF_VF_NONE, 0, WF_VS_K_MOV, WF_VM_NONE, 0, WF_VZ_PLAIN) \
    X(K_STORE, 0x91, WF_VP_0F, WF_VF_NONE, 0, WF_VS_K_STORE, WF_VM_NONE, 0, WF_VZ_PLAIN) \
    X(K_FROM_G, 0x92, WF_VP_0F, WF_VF_NONE, 0, WF_VS_K_FROM_G, WF_VM_NONE, 0, WF_VZ_G) \
    X(K_TO_G, 0x93, WF_VP_0F, WF_VF_NONE, 0, WF_VS_K_TO_G, WF_VM_NONE, 0, WF_VZ_G) \
    X(K_AND, 0x41, WF_VP_0F, WF_VF_NONE, 0, WF_VS_K_BIN, WF_VM_NONE, 0, BUSTER_WF_VE_LONG | WF_VZ_PLAIN) \
    X(K_ANDN, 0x42, WF_VP_0F, WF_VF_NONE, 0, WF_VS_K_BIN, WF_VM_NONE, 0, BUSTER_WF_VE_LONG | WF_VZ_PLAIN) \
    X(K_OR, 0x45, WF_VP_0F, WF_VF_NONE, 0, WF_VS_K_BIN, WF_VM_NONE, 0, BUSTER_WF_VE_LONG | WF_VZ_PLAIN) \
    X(K_XNOR, 0x46, WF_VP_0F, WF_VF_NONE, 0, WF_VS_K_BIN, WF_VM_NONE, 0, BUSTER_WF_VE_LONG | WF_VZ_PLAIN) \
    X(K_XOR, 0x47, WF_VP_0F, WF_VF_NONE, 0, WF_VS_K_BIN, WF_VM_NONE, 0, BUSTER_WF_VE_LONG | WF_VZ_PLAIN) \
    X(K_ADD, 0x4A, WF_VP_0F, WF_VF_NONE, 0, WF_VS_K_BIN, WF_VM_NONE, 0, BUSTER_WF_VE_LONG | WF_VZ_DQ) \
    X(K_UNPACK, 0x4B, WF_VP_0F, WF_VF_NONE, 0, WF_VS_K_BIN, WF_VM_NONE, 0, BUSTER_WF_VE_LONG | WF_VZ_UNPACK) \
    X(K_NOT, 0x44, WF_VP_0F, WF_VF_NONE, 0, WF_VS_K_UN, WF_VM_NONE, 0, WF_VZ_PLAIN) \
    X(K_SHL, 0x32, WF_VP_0F3A, WF_VF_NONE, 0, WF_VS_K_UN, WF_VM_NONE, 0, BUSTER_WF_VE_IMM | WF_VZ_SHIFT) \
    X(K_SHR, 0x30, WF_VP_0F3A, WF_VF_NONE, 0, WF_VS_K_UN, WF_VM_NONE, 0, BUSTER_WF_VE_IMM | WF_VZ_SHIFT) \
    X(K_ORTEST, 0x98, WF_VP_0F, WF_VF_NONE, 0, WF_VS_K_TEST, WF_VM_NONE, 0, WF_VZ_PLAIN) \
    X(K_TEST, 0x99, WF_VP_0F, WF_VF_NONE, 0, WF_VS_K_TEST, WF_VM_NONE, 0, WF_VZ_DQ) \
    /* clears every register's bytes from 16 on; width 16 */ \
    X(ZEROUPPER, 0x77, WF_VP_0F, WF_VF_NONE, WF_VX_AVX | WF_VX_16, WF_VS_NONE, WF_VM_NONE, 0, 0)

enum WfOptViInst
{
#define BUSTER_WF_VI(name, opcode, prefix, feature, vex, shape, masking, tuple, rest) WF_VI_##name,
    BUSTER_WF_VI_LIST(BUSTER_WF_VI)
#undef BUSTER_WF_VI
    WF_VI_COUNT,
    WF_VI_NONE = 255, // no instruction
};
_Static_assert(WF_VI_COUNT < WF_VI_NONE, "an instruction is named by op's low 6 bits and cc_scale's top 2");

// Three of the list's columns, one byte an instruction: what its two forms need. The rest's has the feature in bits 5 to 7.
#define BUSTER_WF_VI_TABLE(table, value) \
    static const uint8_t table[256] __attribute__((aligned(64))) = { \
        BUSTER_WF_VI_LIST(value) \
    }
#define BUSTER_WF_VI(name, opcode, prefix, feature, vex, shape, masking, tuple, rest) [WF_VI_##name] = (uint8_t)(prefix),
BUSTER_WF_VI_TABLE(wf_vi_prefix, BUSTER_WF_VI);
#undef BUSTER_WF_VI
#define BUSTER_WF_VI(name, opcode, prefix, feature, vex, shape, masking, tuple, rest) [WF_VI_##name] = (uint8_t)(vex),
BUSTER_WF_VI_TABLE(wf_vi_vex, BUSTER_WF_VI);
#undef BUSTER_WF_VI
#define BUSTER_WF_VI(name, opcode, prefix, feature, vex, shape, masking, tuple, rest) [WF_VI_##name] = (uint8_t)((rest) | (feature) << 5),
BUSTER_WF_VI_TABLE(wf_vi_rest, BUSTER_WF_VI);
#undef BUSTER_WF_VI

// Whether a processor with the features ISA has vector instruction VI on WIDTH bytes, as the encoder decides it for operands that
// either form can have. It is not for the operations on masks.
static inline bool wf_vi_has(uint32_t vi, uint32_t width, uint64_t isa)
{
    static const uint64_t features[8] = {
        [WF_VF_F] = BUSTER_WF_ISA_AVX512F,
        [WF_VF_BW] = BUSTER_WF_ISA_AVX512BW,
        [WF_VF_DQ] = BUSTER_WF_ISA_AVX512DQ,
        [WF_VF_VBMI] = BUSTER_WF_ISA_AVX512VBMI,
        [WF_VF_VBMI2] = BUSTER_WF_ISA_AVX512VBMI2,
        [WF_VF_VPCLMULQDQ] = BUSTER_WF_ISA_AVX512F | BUSTER_WF_ISA_VPCLMULQDQ,
    };
    static const uint64_t vex_features[8] = {
        [2 * WF_VX_AVX] = BUSTER_WF_ISA_AVX,   [2 * WF_VX_AVX + 1] = BUSTER_WF_ISA_AVX,   [2 * WF_VX_INT] = BUSTER_WF_ISA_AVX, [2 * WF_VX_INT + 1] = BUSTER_WF_ISA_AVX2,
        [2 * WF_VX_AVX2] = BUSTER_WF_ISA_AVX2, [2 * WF_VX_AVX2 + 1] = BUSTER_WF_ISA_AVX2, [2 * WF_VX_FMA] = BUSTER_WF_ISA_FMA, [2 * WF_VX_FMA + 1] = BUSTER_WF_ISA_FMA,
    };
    const uint32_t length = width == 16u ? WF_VP_16 : width == 32u ? WF_VP_32 : width == 64u ? WF_VP_64 : 0u;
    const uint32_t prefix = wf_vi_prefix[vi & 255u];
    const uint32_t vex = wf_vi_vex[vi & 255u];
    const uint32_t feat_id = wf_vi_rest[vi & 255u] >> 5;
    const uint64_t feature = features[feat_id];
    const bool shorter = (prefix & WF_VP_64) != 0u && width != 64u; // than its longest form, which AVX512VL is for
    const bool evex = (prefix & length) != 0u && feature != 0u && (isa & feature) == feature && (!shorter || (isa & BUSTER_WF_ISA_AVX512VL) != 0u);
    const uint64_t vex_clmul = width == 32u ? BUSTER_WF_ISA_VPCLMULQDQ : BUSTER_WF_ISA_PCLMUL | BUSTER_WF_ISA_VPCLMULQDQ;
    const bool vex_ok = feat_id == WF_VF_VPCLMULQDQ ? (isa & BUSTER_WF_ISA_AVX) != 0u && (isa & vex_clmul) != 0u
                                                    : (isa & vex_features[2u * (vex & WF_VX_FEATURES) + (width == 32u)]) != 0u;
    return evex || ((vex & WF_VX_LENGTHS & length) != 0u && vex_ok);
}

// The instruction of each vector operation on more than 16 bytes, and of those without a baseline one (BUSTER_WF_VEC_LIST).
static const uint8_t wf_vi_of_vec[WF_VEC_COUNT] = {
#define BUSTER_WF_VEC(name, text, shape, lane, sse, wide) [WF_VEC_##name] = WF_VI_##wide,
    BUSTER_WF_VEC_LIST(BUSTER_WF_VEC)
#undef BUSTER_WF_VEC
};

// The same for WHAT with WIDTH bytes in its longest vector: a half of 16 bytes has an instruction of its own.
static inline uint32_t wf_vi_for_vec(uint32_t what, uint32_t width)
{
    const uint32_t vi = what < WF_VEC_COUNT ? wf_vi_of_vec[what] : (uint32_t)WF_VI_NONE;
    return width == 64u ? vi : vi == WF_VI_GET_32 ? (uint32_t)WF_VI_GET_16 : vi == WF_VI_PUT_32 ? (uint32_t)WF_VI_PUT_16 : vi;
}

// The instruction that repeats a vector's lowest element, for VI, which does so with a general register.
static inline uint32_t wf_vi_repeat_low(uint32_t vi)
{
    _Static_assert(WF_VI_REPEAT_GQ - WF_VI_REPEAT_GB == 3 && WF_VI_REPEAT_Q - WF_VI_REPEAT_B == 3, "both have the order of the elements' sizes");
    return vi >= WF_VI_REPEAT_GB && vi <= WF_VI_REPEAT_GQ ? vi - WF_VI_REPEAT_GB + WF_VI_REPEAT_B : vi;
}

// Whether a processor with the features ISA has the instructions for vector operation WHAT, whose longest vector has WIDTH bytes. Without
// AVX-512, an integer goes to a vector register before it is repeated. The baseline ones are the source's business. Operations on masks alone
// are wherever a mask can be, and loads and stores need one, though without it AVX has them.
static inline bool wf_vi_has_vec(uint32_t what, uint32_t width, uint64_t isa)
{
    const bool masks = (wf_ir_type_isa(WF_IR_TY_K8) & ~isa) == 0u;
    return wf_ir_vec_is_mask_logic(what) ? masks : (masks || !wf_ir_vec_is_memory(what)) && wf_vi_has(wf_vi_repeat_low(wf_vi_for_vec(what, width)), width, isa);
}

// The op and the bits of cc_scale that name instruction VI, and back.
static inline uint8_t wf_vi_op(uint32_t vi)
{
    return (uint8_t)(BUSTER_WF_VI_OP | (vi & 0x3Fu));
}

static inline uint8_t wf_vi_cs(uint32_t vi)
{
    return (uint8_t)(vi & BUSTER_WF_VI_CS_LIST);
}

static inline uint32_t wf_vi_of(uint8_t op, uint8_t cc_scale)
{
    return (uint32_t)(op & 0x3Fu) | (uint32_t)(cc_scale & BUSTER_WF_VI_CS_LIST);
}
