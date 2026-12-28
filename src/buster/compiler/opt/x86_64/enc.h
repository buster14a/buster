// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Wavefront optimizing path K-Enc: x86-64 encoder and branch relaxation for WfOptPhysMop (#5829, #5520 M2).
//
// Producer and consumer:
//   - Input: the machine ops of one or more functions in layout order, each of which is one instruction or none. B2
//     (K-RA) makes most of them; the expansion of its pseudo-ops (ARG_MOV, PARAM_IN, IDIV, MEMCPY, VA_*, ...) makes
//     the rest, among them the WF_MACH_* ops below, which B2 never does. A branch names a label, and a label names the
//     op it stands before; a label at a function's first op tells where it starts.
//   - Output: the ops' bytes, their relocations and the labels' offsets.
//   - Batches are 64 ops, so give a job several small functions: SQLite's average is under 100 ops.
//
// Operands of an op (the ones B2 already writes):
//   - Register form:    dst_reg, src0_reg, src1_reg. A two-address op has dst_reg == src0_reg.
//   - Memory operand (HAS_MEM, and LEA_SIB): [base + index * scale + disp], [rbp + disp] with MEM_FRAME,
//     [rip + sym + disp] with MEM_RIP, sym in imm32, or, with both (F_MEM_TPOFF, which B2 never writes),
//     [base + index * scale + sym@tpoff + disp], where base and index may each be missing. That is an offset from the
//     thread pointer; a RAW op with the byte 64 before the op (%fs) adds the pointer. The base and index are
//       src0_reg and src1_reg of LOAD, STORE, STORE_MI, LEA_*, RMW_*, ZEXT_RM, SEXT_RM, FPEXT_RM, SITOFP_RM,
//         CMP_RI, TEST_RI, CALL_IND and JMP_IND;
//       src1_reg and idx_reg of every op whose other operand is a register (ADD_RM, CMP_RM, FADD_RM, an ADD_RR
//         with a folded spill, ...).
//   - STORE and RMW_* read their value from idx_reg.
//   - Immediate: in disp for a register form, in imm32 beside a memory operand; MOV_RI64 and RAW use both (low half
//     in disp). An immediate beside a symbol has no room for it and is refused.
//   - MOV_RI32 of width 8 sign-extends, in 7 bytes. A 64-bit constant of 0..INT32_MAX is 2 bytes shorter as width 4,
//     which zero-extends, and so is one up to UINT32_MAX against MOV_RI64: the producer picks.
//   - cc_scale's low nibble: the condition of SETCC, CMOVCC and JCC, or the source width in bytes of ZEXT, SEXT,
//     SITOFP, FPTOSI, FPEXT and FPTRUNC.
//   - JMP and JCC: the target label in disp. JCC falls through to the next op.
//   - CALL_REL and JMP_REL: the symbol in imm32, with a PLT32 relocation. Neither is a relaxable branch.
//   - Widths below 4 of MOV, ADD, SUB, AND, OR, XOR, MUL, SHL, NEG, NOT and CMOV compute in 32 bits: B2 leaves the
//     bits above an i8's or i16's width undefined. Loads of 1 and 2 bytes zero-extend.
//   - The ops from BUSTER_WF_VI_OP on are AVX, AVX-512 and mask instructions, whose fields compiler/opt/x86_64/mop_vec.h
//     has. Each takes the shortest of its VEX and EVEX forms that its operands and the job's isa allow. The other ops of
//     such a job are encoded as in any job, so scalar floating point stays SSE.
//
// Contract: every op is either encoded exactly or refused with its index (WfOptEncStatus). An op that isn't one
// instruction, a register of the wrong class, a missing operand, a width an op has no form for, and a two-address op
// whose dst_reg isn't src0_reg are all refused, never encoded as something else. So are vector instructions that isa lacks
// and the forms that the processor refuses: zeroing without a mask, or where the result is a mask or in memory; a gather or
// scatter without a mask; a gather into its own index; and one repeated element where there is none.
//
// Memory: ops may end at a page's end (the last batch goes through a buffer). out needs BUSTER_WF_ENC_OUT_SLACK writable
// bytes past the function's last byte. Work buffers come from the caller's arena, 64-byte aligned.
#pragma once

#include <buster/base.h>
#include <buster/compiler/opt/b2.h>
#include <buster/compiler/opt/x86_64/mop_vec.h>

#define BUSTER_WF_ENC_OUT_SLACK 64u
#define BUSTER_WF_ENC_BATCH 64u

#define BUSTER_WF_ENC_F_MEM_TPOFF (BUSTER_WF_PMOP_F_MEM_RIP | BUSTER_WF_PMOP_F_MEM_FRAME)

// R_X86_64_PC32, R_X86_64_PLT32 and R_X86_64_TPOFF32
#define BUSTER_WF_ENC_RELOC_PC32 2u
#define BUSTER_WF_ENC_RELOC_PLT32 4u
#define BUSTER_WF_ENC_RELOC_TPOFF32 23u

// Machine-only opcodes, above every opcode B2 emits (WF_MOP2_OP_COUNT).
enum WfOptMachOp
{
    WF_MACH_XOR_ZERO = 128,   // xor dst, dst (32-bit; writes the flags)
    WF_MACH_XORPS_ZERO = 129, // xorps dst, dst
    WF_MACH_XORPS = 130,      // xorps dst, src1 | mem16
    WF_MACH_CQO = 131,        // cdq (width 4) / cqo (width 8)
    WF_MACH_MUL = 132,        // rdx:rax = rax * src1 | mem
    WF_MACH_DIV = 133,        // rax, rdx = rdx:rax / src1 | mem (unsigned)
    WF_MACH_IDIV = 134,       // the same, signed
    WF_MACH_ADC_RR = 135,
    WF_MACH_ADC_RI = 136,
    WF_MACH_SBB_RR = 137,
    WF_MACH_SBB_RI = 138,
    WF_MACH_SHL_CL = 139,     // dst <<= cl
    WF_MACH_SHR_CL = 140,
    WF_MACH_SAR_CL = 141,
    WF_MACH_PUSH = 142,       // push src0
    WF_MACH_POP = 143,        // pop dst
    WF_MACH_LEAVE = 144,
    WF_MACH_LEA_LABEL = 145,  // lea dst, [rip + label]; the label in disp, flags HAS_MEM | MEM_RIP
    WF_MACH_RAW = 146,        // width (1..8) bytes, little-endian in disp then imm32
    WF_MACH_PUNPCKLQDQ = 147, // dst = src0.lo : src1.lo
    WF_MACH_PSHUFD = 148,     // dst = shuffle(src0, disp)
    WF_MACH_PCLMULQDQ = 149,  // dst = pclmulqdq(dst, src1 | mem16, imm8); needs BUSTER_WF_ISA_PCLMUL
    WF_MACH_JMP_REL = 150,    // sibling call, E9 rel32
    WF_MACH_TZCNT = 151,      // dst = tzcnt(src0 | mem); width 4 or 8; needs BUSTER_WF_ISA_BMI
    WF_MACH_LZCNT = 152,      // dst = lzcnt(src0 | mem); width 4 or 8; needs BUSTER_WF_ISA_LZCNT
    WF_MACH_POPCNT = 153,     // dst = popcnt(src0 | mem); width 4 or 8; needs BUSTER_WF_ISA_POPCNT
    WF_MACH_OP_LIMIT = 154,
};
_Static_assert((uint32_t)WF_MOP2_OP_COUNT <= (uint32_t)WF_MACH_XOR_ZERO && WF_MACH_OP_LIMIT <= 192, "the opcode tables hold 128 + 64 ops");

enum WfOptEncStatus
{
    WF_ENC_OK = 0,
    WF_ENC_ERR_OP = 1,        // the op at fail_op isn't one encodable instruction (see the contract above)
    WF_ENC_ERR_LABEL = 2,     // a branch or LEA_LABEL at fail_op names no label
    WF_ENC_ERR_OUT_CAP = 3,   // bytes is the size needed, without the slack
    WF_ENC_ERR_RELOC_CAP = 4, // reloc_count is the count needed
    WF_ENC_ERR_WORK_CAP = 5,  // more ops than the work buffers hold
};

typedef struct WfOptEncReloc WfOptEncReloc;
struct WfOptEncReloc
{
    uint32_t offset;
    uint32_t sym_idx;
    int32_t addend;
    uint32_t type;
};

// An alignment directive placed immediately before op_idx (0..op_count), sorted strictly ascending by op_idx (#3909, #6228, #5525).
// With span_op == 0: unconditional alignment to (1u << align_log2) bytes (omitted when the needed pad exceeds max_pad != 0).
// With span_op > op_idx: conditional anti-line-split alignment for small loops — evaluates the final padded byte span
// [final_off(op_idx), final_end(span_op - 1)] (including nested alignment NOPs strictly inside (op_idx, span_op)), and aligns only
// when that final padded span fits within (1u << align_log2) bytes, would otherwise cross a (1u << align_log2)-byte boundary, and
// needs at most max_pad bytes (when max_pad != 0). When align_count != 0, coupled branch relaxation promotes branches monotonically
// (short -> long) while re-evaluating exact alignment pads; this conservative heuristic always terminates with exact final offsets
// and branch displacements, though shrinking padding means it does not guarantee globally minimal long branches.
typedef struct WfOptEncAlign WfOptEncAlign;
struct WfOptEncAlign
{
    uint32_t op_idx;
    uint32_t span_op;
    uint8_t align_log2; // 1..7 (2..128 bytes; 5 = 32B dispatch header, 6 = 64B cache-line / Op-Cache loop)
    uint8_t max_pad;    // maximum NOP bytes to insert, or 0 for up to (1u << align_log2) - 1u
    uint16_t pad_;
};

// A batch in WfOptEncWork.lanes: 7 columns of head bytes and 2 of masks (64 bytes each), 8 rows of 8 ops' last 8
// bytes.
#define BUSTER_WF_ENC_LANE_COLUMNS 9u
#define BUSTER_WF_ENC_LANE_BYTES ((BUSTER_WF_ENC_LANE_COLUMNS + 8u) * 64u)

typedef struct WfOptEncJob WfOptEncJob;
struct WfOptEncJob
{
    const WfOptPhysMop* ops;
    uint32_t op_count;
    uint32_t label_count;
    const uint32_t* label_op; // label -> index of the op it stands before, 0..op_count
    uint32_t* label_off;      // out: label -> offset from out, may replace label_op in place after packing
    uint8_t* out;
    uint32_t out_cap;         // writable bytes at out, slack included
    uint32_t text_base;       // out's offset in its section, added to every relocation's offset and alignment check
    WfOptEncReloc* relocs;
    uint32_t reloc_cap;
    uint64_t isa;             // target features (BUSTER_WF_ISA_*)
    const WfOptEncAlign* aligns;
    uint32_t align_count;
};

typedef struct WfOptEncResult WfOptEncResult;
struct WfOptEncResult
{
    uint32_t status;
    uint32_t fail_op;
    uint32_t bytes;
    uint32_t reloc_count;
    uint32_t branch_count;
    uint32_t long_branches;
    uint32_t relax_rounds;
    uint32_t align_pad_bytes;
};

// Inline capacity for alignment padding tables inside WfOptEncWork (avoids per-function arena allocations for typical functions).
#define BUSTER_WF_ENC_ALIGN_INLINE 64u

// A job's buffers, reused from job to job.
typedef struct WfOptEncWork WfOptEncWork;
struct WfOptEncWork
{
    uint32_t op_cap;
    uint32_t align_cap;    // capacity of align_pad / align_state / align_cum (inline 64 by default)
    uint32_t br_align_cap; // capacity of br_align_at / br_align_to when an aligned job exceeds 256 branches
    WfOptIrArena* arena;   // borrowed arena for rare align_count > 64 or br_count > 256 in aligned jobs
    uint8_t* lanes;        // BUSTER_WF_ENC_LANE_BYTES a batch: the columns of its ops' bytes, then their last 8 bytes
    uint32_t* op_off;      // each op's offset with every branch short and no alignment padding
    uint32_t* batch_br;    // branches before each batch
    uint64_t* batch_bm;    // a batch's branches (JMP, JCC, LEA_LABEL), one bit an op
    uint64_t* batch_jm;    // the JCCs among them
    uint64_t* batch_rm;    // its relocated ops
    uint64_t* batch_vm;    // its vector ops (>= BUSTER_WF_VI_OP), one bit an op
    uint32_t* br_op;       // the branches' op indices, ascending
    int32_t* br_dist;      // each branch's distance with every branch short and no alignment padding
    int32_t* br_final;     // its final distance
    uint32_t* br_rank;     // branches before its target
    uint32_t* br_grow;     // bytes its long form adds; 0 for LEA_LABEL, which has one form
    uint32_t* br_cum;      // bytes the long branches before it add
    uint64_t* br_long;     // the long branches, one bit each
    uint32_t* br_align_at; // alignment directives with op_idx <= br_op[k] (lazy)
    uint32_t* br_align_to; // alignment directives with op_idx <= target_op[k] (lazy)
    uint8_t* align_pad;    // chosen NOP padding bytes for each alignment directive
    uint8_t* align_state;  // monotonic state for nested conditional alignment spans
    uint32_t* align_cum;   // cumulative NOP padding bytes before each alignment directive (align_count + 1 entries)
    uint8_t align_pad_buf[BUSTER_WF_ENC_ALIGN_INLINE];
    uint8_t align_state_buf[BUSTER_WF_ENC_ALIGN_INLINE];
    uint32_t align_cum_buf[BUSTER_WF_ENC_ALIGN_INLINE + 1u];
};
