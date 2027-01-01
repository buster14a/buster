// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Seeded faults for the B2 checker (#5834), included by tests/compiler/opt/b2.c: wf_opt_b2_test --dump F.wfir --faults
// changes
// one thing at a time in B2's finished output and runs the checker that owns it. b2_run_faults fails if one passes.
// A fault may pass only where it changes nothing: a move whose destination already held the moved value, the save of a
// borrowed register or call result that nothing reads again, or a wrong register that holds the right value. The test decides that with its own walk over the unchanged stream (B2FaultState),
// not by asking the checker, and it checks after each function's faults that the output is accepted again.
// A class with more sites than its budget is sampled at an even stride over the whole module.
//
// The classes with values of more than 16 bytes or masks have no site in a C program (#6125): wf_opt_b2_test --exec runs them, and a few
// faults of each other class, on its generated functions with such values (b2_run_wide_faults).
#pragma once

enum B2FaultClass
{
    // K-RA's output
    B2_FAULT_RA_SRC0,
    B2_FAULT_RA_SRC1,
    B2_FAULT_RA_SRC2,
    B2_FAULT_RA_DROP_RELOAD,
    B2_FAULT_RA_DROP_SPILL,
    B2_FAULT_RA_DROP_FORWARD_MOVE,
    B2_FAULT_RA_DROP_BACK_MOVE,
    B2_FAULT_RA_DROP_STORE,
    B2_FAULT_RA_ADD_SUB,
    B2_FAULT_RA_CONDITION,
    B2_FAULT_RA_WIDTH,
    B2_FAULT_RA_DISP,
    B2_FAULT_RA_IMMEDIATE,
    B2_FAULT_RA_RELOAD_OFFSET,
    B2_FAULT_RA_SPILL_OFFSET,
    B2_FAULT_RA_FOLD_OFFSET,
    B2_FAULT_RA_ARG_REG,
    B2_FAULT_RA_RESULT_REG,
    B2_FAULT_RA_SWAP_OPS,
    B2_FAULT_RA_CALLEE_MASK,
    B2_FAULT_RA_ENTRY_REG,
    B2_FAULT_RA_ARG_SIGN,
    B2_FAULT_RA_PARAM,
    B2_FAULT_RA_SCRATCH,
    B2_FAULT_RA_CALL,
    // K-RA's output for values of more than 16 bytes
    B2_FAULT_RA_WIDE_SLOT,
    B2_FAULT_RA_WIDE_PLACE,
    B2_FAULT_RA_WIDE_ENTRY,
    B2_FAULT_RA_WIDE_BYTES,
    B2_FAULT_RA_WIDE_EDGE,
    B2_FAULT_RA_WIDE_APART,
    B2_FAULT_RA_WIDE_BANK,
    B2_FAULT_RA_WIDE_CALL,
    B2_FAULT_RA_WIDE_VECTOR,
    B2_FAULT_RA_WIDE_FROM,
    B2_FAULT_RA_WIDE_THIRD,
    B2_FAULT_RA_WIDE_CONSTANT,
    B2_FAULT_RA_WIDE_OVER,
    B2_FAULT_RA_WIDE_OPERANDS,
    B2_FAULT_RA_WIDE_APART_FROM,
    // and for masks
    B2_FAULT_RA_MASK_REGISTER,
    B2_FAULT_RA_MASK_NONE,
    B2_FAULT_RA_MASK_PART,
    B2_FAULT_RA_MASK_BANK,
    B2_FAULT_RA_MASK_FLAG,
    B2_FAULT_RA_MASK_ORDER,
    B2_FAULT_RA_MASK_SWAP,
    // and for memory under one
    B2_FAULT_RA_LANES_OTHER,
    B2_FAULT_RA_LANES_NONE,
    B2_FAULT_RA_LANES_SWAP,
    B2_FAULT_RA_ACCESS_INDEX,
    B2_FAULT_RA_ACCESS_PLACE,
    B2_FAULT_RA_ACCESS_SCALE,
    B2_FAULT_RA_ACCESS_SIZE,
    // K-LiveDCE's and K-Match's output for that
    B2_FAULT_LIVE_LANES,
    B2_FAULT_MATCH_LANES_OTHER,
    B2_FAULT_MATCH_LANES_NONE,
    B2_FAULT_MATCH_LANES_SWAP,
    B2_FAULT_MATCH_ACCESS_PLACE,
    B2_FAULT_MATCH_ACCESS_SCALE,
    B2_FAULT_MATCH_ACCESS_SIZE,
    B2_FAULT_MATCH_ACCESS_TWICE,
    B2_FAULT_MATCH_ACCESS_FOLD,
    B2_FAULT_MATCH_ACCESS_LAND,
    // K-Match's output for both
    B2_FAULT_MATCH_MASK_NONE,
    B2_FAULT_MATCH_MASK_OTHER,
    B2_FAULT_MATCH_MASK_QUESTION,
    B2_FAULT_MATCH_MASK_TEST,
    B2_FAULT_MATCH_MASK_ORDER,
    B2_FAULT_MATCH_MASK_SWAP,
    B2_FAULT_MATCH_WIDE_VECTOR,
    B2_FAULT_MATCH_WIDE_FROM,
    B2_FAULT_MATCH_WIDE_OVER,
    B2_FAULT_MATCH_WIDE_TABLE,
    B2_FAULT_MATCH_WIDE_OPERANDS,
    B2_FAULT_MATCH_WIDE_CONSTANT,
    // K-Match's output
    B2_FAULT_MATCH_DROP_STORE,
    B2_FAULT_MATCH_ADD_SUB,
    B2_FAULT_MATCH_CONDITION,
    B2_FAULT_MATCH_SUB_SWAP,
    B2_FAULT_MATCH_OPERAND,
    B2_FAULT_MATCH_DISP,
    B2_FAULT_MATCH_LEA_SCALE,
    B2_FAULT_MATCH_LEA_DISP,
    B2_FAULT_MATCH_IMMEDIATE,
    B2_FAULT_MATCH_SYMBOL,
    B2_FAULT_MATCH_ARG_REG,
    B2_FAULT_MATCH_BRANCH,
    B2_FAULT_MATCH_JUMP,
    B2_FAULT_MATCH_ARG_SIGN,
    B2_FAULT_MATCH_VECTOR_COUNT,
    B2_FAULT_MATCH_COPY_SIZE,
    B2_FAULT_MATCH_OBJECT,
    B2_FAULT_MATCH_RESULT_CLASS,
    B2_FAULT_MATCH_PLACE,
    B2_FAULT_MATCH_FLOAT_ORDER,
    B2_FAULT_MATCH_WIDE,
    B2_FAULT_MATCH_ROTATE_DIR,
    B2_FAULT_MATCH_VEC_SHIFT_IMM,
    B2_FAULT_MATCH_FRAME_ALIGN,
    B2_FAULT_MATCH_FRAME_OVERLAP,
    B2_FAULT_MATCH_FRAME_RANGE,
    B2_FAULT_MATCH_FRAME_NULL,
    // K-LiveDCE's output
    B2_FAULT_LIVE_BIT,
    B2_FAULT_ORDER_COUNT,
    B2_FAULT_ORDER_SWAP,
    B2_FAULT_LAYOUT,
    B2_FAULT_COUNT,
};

#define BUSTER_B2_FAULT_BUDGET 600u
#define BUSTER_B2_FAULT_WIDE_BUDGET 60u // in the generated functions with wide values, for each class that C programs have as well

typedef struct B2FaultRow B2FaultRow;
struct B2FaultRow
{
    const char* name;
    uint32_t kernel; // whose checker must reject it, alone
    uint32_t budget;
};

// Whether class C needs a value of more than 16 bytes or a mask.
static bool b2_fault_is_wide(uint32_t c)
{
    return c >= B2_FAULT_RA_WIDE_SLOT && c <= B2_FAULT_MATCH_WIDE_CONSTANT;
}

static const B2FaultRow b2_fault_rows[B2_FAULT_COUNT] = {
    [B2_FAULT_RA_SRC0] = { "K-RA: wrong src0 register", WF_B2_K_RA, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_RA_SRC1] = { "K-RA: wrong src1 register", WF_B2_K_RA, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_RA_SRC2] = { "K-RA: wrong third-operand (idx_reg) register", WF_B2_K_RA, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_RA_DROP_RELOAD] = { "K-RA: dropped reload", WF_B2_K_RA, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_RA_DROP_SPILL] = { "K-RA: dropped spill store", WF_B2_K_RA, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_RA_DROP_FORWARD_MOVE] = { "K-RA: dropped forward-edge phi move", WF_B2_K_RA, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_RA_DROP_BACK_MOVE] = { "K-RA: dropped loop-carried (back-edge) phi move", WF_B2_K_RA, 4096u },
    [B2_FAULT_RA_DROP_STORE] = { "K-RA: dropped store", WF_B2_K_RA, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_RA_ADD_SUB] = { "K-RA: ADD_RR as SUB_RR", WF_B2_K_RA, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_RA_CONDITION] = { "K-RA: inverted condition", WF_B2_K_RA, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_RA_WIDTH] = { "K-RA: half the width", WF_B2_K_RA, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_RA_DISP] = { "K-RA: load, store or aggregate's displacement off by 8", WF_B2_K_RA, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_RA_IMMEDIATE] = { "K-RA: immediate off by 1", WF_B2_K_RA, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_RA_RELOAD_OFFSET] = { "K-RA: reload from the wrong frame offset", WF_B2_K_RA, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_RA_SPILL_OFFSET] = { "K-RA: spill store to the wrong frame offset", WF_B2_K_RA, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_RA_FOLD_OFFSET] = { "K-RA: folded spill at the wrong frame offset", WF_B2_K_RA, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_RA_ARG_REG] = { "K-RA: ARG_MOV to the wrong ABI register", WF_B2_K_RA, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_RA_RESULT_REG] = { "K-RA: call or division result in the wrong register", WF_B2_K_RA, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_RA_SWAP_OPS] = { "K-RA: two selected operations swapped", WF_B2_K_RA, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_RA_CALLEE_MASK] = { "K-RA: used callee-saved register not in callee_saved_mask", WF_B2_K_RA, 1200u },
    [B2_FAULT_RA_ENTRY_REG] = { "K-RA: wrong register in a block's entry state", WF_B2_K_RA, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_RA_ARG_SIGN] = { "K-RA: argument extended the other way", WF_B2_K_RA, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_RA_PARAM] = { "K-RA: another parameter", WF_B2_K_RA, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_RA_SCRATCH] = { "K-RA: a copy's or table's scratch register is its source's", WF_B2_K_RA, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_RA_CALL] = { "K-RA: an integer or pointer from the register that it had before a call", WF_B2_K_RA, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_RA_WIDE_SLOT] = { "K-RA: 16 bytes of a wide value or register spilled or reloaded", WF_B2_K_RA, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_RA_WIDE_PLACE] = { "K-RA: 16 bytes spilled to a wide slot or reloaded from one", WF_B2_K_RA, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_RA_WIDE_ENTRY] = { "K-RA: a slot of the other size in a block's entry state", WF_B2_K_RA, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_RA_WIDE_BYTES] = { "K-RA: another size for the wide slots", WF_B2_K_RA, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_RA_WIDE_EDGE] = { "K-RA: half of a wide register saved or put back on an edge", WF_B2_K_RA, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_RA_WIDE_APART] = { "K-RA: wide spill slots half as far apart", WF_B2_K_RA, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_RA_WIDE_BANK] = { "K-RA: a value in one of xmm16 to xmm31 that can't be there", WF_B2_K_RA, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_RA_WIDE_CALL] = { "K-RA: a wide value from the register that it had before a call", WF_B2_K_RA, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_RA_WIDE_VECTOR] = { "K-RA: another operation on wide vectors or masks", WF_B2_K_RA, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_RA_WIDE_FROM] = { "K-RA: such an operation on a first operand of another size", WF_B2_K_RA, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_RA_WIDE_THIRD] = { "K-RA: such an operation's result in its first operand's register", WF_B2_K_RA, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_RA_WIDE_CONSTANT] = { "K-RA: a wide constant of other pieces", WF_B2_K_RA, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_RA_WIDE_OVER] = { "K-RA: a fused operation or a permute over another operand", WF_B2_K_RA, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_RA_WIDE_OPERANDS] = { "K-RA: two operands of such a one exchanged", WF_B2_K_RA, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_RA_WIDE_APART_FROM] = { "K-RA: such a result outside the register that it is written over", WF_B2_K_RA, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_RA_MASK_REGISTER] = { "K-RA: another mask register", WF_B2_K_RA, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_RA_MASK_NONE] = { "K-RA: a comparison or a blend by no mask", WF_B2_K_RA, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_RA_MASK_PART] = { "K-RA: half of a mask spilled or reloaded", WF_B2_K_RA, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_RA_MASK_BANK] = { "K-RA: masks in k0 or k7, which hold none", WF_B2_K_RA, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_RA_MASK_FLAG] = { "K-RA: K-Emit told that there are no masks, or that there are", WF_B2_K_RA, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_RA_MASK_ORDER] = { "K-RA: another order of a comparison", WF_B2_K_RA, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_RA_MASK_SWAP] = { "K-RA: a test of masks the other way round", WF_B2_K_RA, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_RA_LANES_OTHER] = { "K-RA: a gather or a scatter by another mask", WF_B2_K_RA, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_RA_LANES_NONE] = { "K-RA: a gather or a scatter whose mask isn't moved to k7", WF_B2_K_RA, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_RA_LANES_SWAP] = { "K-RA: two gathers or scatters by each other's mask", WF_B2_K_RA, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_RA_ACCESS_INDEX] = { "K-RA: a gather into its index's register", WF_B2_K_RA, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_RA_ACCESS_PLACE] = { "K-RA: an access under a mask 8 bytes further on", WF_B2_K_RA, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_RA_ACCESS_SCALE] = { "K-RA: an access under a mask with another scale", WF_B2_K_RA, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_RA_ACCESS_SIZE] = { "K-RA: a gather or a scatter by an index of another size", WF_B2_K_RA, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_LIVE_LANES] = { "K-LiveDCE: one row of a scatter marked dead", WF_B2_K_LIVE, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_MATCH_LANES_OTHER] = { "K-Match: a gather or a scatter by another mask", WF_B2_K_MATCH, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_MATCH_LANES_NONE] = { "K-Match: a gather or a scatter whose mask isn't moved to k7", WF_B2_K_MATCH, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_MATCH_LANES_SWAP] = { "K-Match: two gathers or scatters by each other's mask", WF_B2_K_MATCH, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_MATCH_ACCESS_PLACE] = { "K-Match: an access under a mask 8 bytes further on", WF_B2_K_MATCH, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_MATCH_ACCESS_SCALE] = { "K-Match: an access under a mask with another scale", WF_B2_K_MATCH, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_MATCH_ACCESS_SIZE] = { "K-Match: a gather or a scatter by an index of another size", WF_B2_K_MATCH, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_MATCH_ACCESS_TWICE] = { "K-Match: an access under a mask twice", WF_B2_K_MATCH, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_MATCH_ACCESS_FOLD] = { "K-Match: a load taken past a store or a scatter under a mask", WF_B2_K_MATCH, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_MATCH_ACCESS_LAND] = { "K-Match: a call's result in its variable before an access to that", WF_B2_K_MATCH, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_MATCH_MASK_NONE] = { "K-Match: a comparison or a blend by no mask", WF_B2_K_MATCH, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_MATCH_MASK_OTHER] = { "K-Match: a comparison or a blend by an earlier operation's value", WF_B2_K_MATCH, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_MATCH_MASK_QUESTION] = { "K-Match: whether every active lane is set for whether any is, or that for this", WF_B2_K_MATCH, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_MATCH_MASK_TEST] = { "K-Match: a test of every bit for one of the active lanes", WF_B2_K_MATCH, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_MATCH_MASK_ORDER] = { "K-Match: another order of a comparison", WF_B2_K_MATCH, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_MATCH_MASK_SWAP] = { "K-Match: a test of masks the other way round", WF_B2_K_MATCH, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_MATCH_WIDE_VECTOR] = { "K-Match: another operation on wide vectors or masks", WF_B2_K_MATCH, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_MATCH_WIDE_FROM] = { "K-Match: such an operation on a first operand of another size", WF_B2_K_MATCH, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_MATCH_WIDE_OVER] = { "K-Match: a fused operation or a permute over another operand", WF_B2_K_MATCH, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_MATCH_WIDE_TABLE] = { "K-Match: a permute over its second table", WF_B2_K_MATCH, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_MATCH_WIDE_OPERANDS] = { "K-Match: two operands of such a one exchanged", WF_B2_K_MATCH, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_MATCH_WIDE_CONSTANT] = { "K-Match: a wide constant of other pieces", WF_B2_K_MATCH, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_MATCH_DROP_STORE] = { "K-Match: dropped store", WF_B2_K_MATCH, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_MATCH_ADD_SUB] = { "K-Match: ADD_RR as SUB_RR", WF_B2_K_MATCH, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_MATCH_CONDITION] = { "K-Match: inverted condition", WF_B2_K_MATCH, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_MATCH_SUB_SWAP] = { "K-Match: SUB_RR operands swapped", WF_B2_K_MATCH, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_MATCH_OPERAND] = { "K-Match: an earlier operation's value as src0", WF_B2_K_MATCH, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_MATCH_DISP] = { "K-Match: load or store displacement off by 8", WF_B2_K_MATCH, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_MATCH_LEA_SCALE] = { "K-Match: a lea with another scale", WF_B2_K_MATCH, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_MATCH_LEA_DISP] = { "K-Match: a lea 1 further on", WF_B2_K_MATCH, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_MATCH_IMMEDIATE] = { "K-Match: immediate off by 1", WF_B2_K_MATCH, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_MATCH_SYMBOL] = { "K-Match: load or store of another symbol", WF_B2_K_MATCH, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_MATCH_ARG_REG] = { "K-Match: ARG_MOV to the wrong ABI register", WF_B2_K_MATCH, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_MATCH_BRANCH] = { "K-Match: conditional branch targets swapped", WF_B2_K_MATCH, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_MATCH_JUMP] = { "K-Match: jump without its target", WF_B2_K_MATCH, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_MATCH_ARG_SIGN] = { "K-Match: argument extended the other way", WF_B2_K_MATCH, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_MATCH_VECTOR_COUNT] = { "K-Match: a variadic call's vector registers off by one", WF_B2_K_MATCH, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_MATCH_COPY_SIZE] = { "K-Match: copy or fill of one byte more", WF_B2_K_MATCH, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_MATCH_OBJECT] = { "K-Match: address of the frame object above", WF_B2_K_MATCH, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_MATCH_RESULT_CLASS] = { "K-Match: aggregate result of another class", WF_B2_K_MATCH, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_MATCH_PLACE] = { "K-Match: an aggregate's place in the frame off by 8", WF_B2_K_MATCH, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_MATCH_FLOAT_ORDER] = { "K-Match: floating operands compared the other way round", WF_B2_K_MATCH, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_MATCH_WIDE] = { "K-Match: another __int128 or long double operation", WF_B2_K_MATCH, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_MATCH_ROTATE_DIR] = { "K-Match: rotate in the opposite direction", WF_B2_K_MATCH, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_MATCH_VEC_SHIFT_IMM] = { "K-Match: immediate vector shift count off by 1", WF_B2_K_MATCH, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_MATCH_FRAME_ALIGN] = { "K-Match: static alloca depth misaligned in frame map", WF_B2_K_MATCH, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_MATCH_FRAME_OVERLAP] = { "K-Match: static alloca overlaps another in frame map", WF_B2_K_MATCH, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_MATCH_FRAME_RANGE] = { "K-Match: static alloca depth past static_alloca_bytes", WF_B2_K_MATCH, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_MATCH_FRAME_NULL] = { "K-Match: missing static alloca frame map", WF_B2_K_MATCH, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_LIVE_BIT] = { "K-LiveDCE: live row marked dead", WF_B2_K_LIVE, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_ORDER_COUNT] = { "K-LiveDCE: last block missing from the order", WF_B2_K_LIVE, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_ORDER_SWAP] = { "K-LiveDCE: entry and second block swapped in the order", WF_B2_K_LIVE, BUSTER_B2_FAULT_BUDGET },
    [B2_FAULT_LAYOUT] = { "K-LiveDCE: a block laid out twice, and another not at all", WF_B2_K_LIVE, BUSTER_B2_FAULT_BUDGET },
};

typedef struct B2FaultTally B2FaultTally;
struct B2FaultTally
{
    uint64_t sites;
    uint64_t seen;
    uint64_t stride;
    uint64_t tried;
    uint64_t caught;
    uint64_t harmless; // passed, and changed nothing
};

typedef struct B2Faults B2Faults;
struct B2Faults
{
    B2FaultTally tally[B2_FAULT_COUNT];
    WfOptIrArena* arena;
    const WfOptModule* mod;
    const WfOptFunc* fn;
    WfOptB2FuncOut* out;
    uint32_t fi;
    bool counting;
    bool ok;
};

// The value in each register and slot, by this file's own reading of the unchanged stream.
#define BUSTER_B2_FAULT_SLOTS 4096u
#define BUSTER_B2_FAULT_SAVED_SLOTS 8u // past the values' slots, for the registers an operation borrows
typedef struct B2FaultState B2FaultState;
struct B2FaultState
{
    uint32_t reg[BUSTER_WF_B2_PHYS_REG_COUNT];
    uint32_t lost[BUSTER_WF_B2_PHYS_REG_COUNT]; // what the last call took from a register that nothing has written since
    uint32_t slot[BUSTER_B2_FAULT_SLOTS];
};

// How many slots OUT may name: those of 16 bytes, and the wide ones behind them.
static uint32_t b2_fault_slots(const WfOptB2FuncOut* out)
{
    const uint32_t narrow = out->spill_slot_count + BUSTER_B2_FAULT_SAVED_SLOTS;
    const uint32_t wide = (uint32_t)out->wide_slot_first + out->wide_slot_count;
    return wide > narrow ? wide : narrow;
}

static uint32_t b2_fault_value_width(const B2Faults* f, uint32_t v)
{
    const uint32_t ni = f->fn->inst_count;
    return v < ni ? wf_b2_type_width(f->fn->insts[v].ty) : v < f->out->val_count ? wf_b2_type_width(f->fn->home_tys[v - ni]) : 0u;
}

static bool b2_fault_accepts(const B2Faults* f, uint32_t kernel)
{
    WfOptB2VerifyErr err;
    memset(&err, 0, sizeof(err));
    err.ok = true;
    if ((kernel & WF_B2_K_LIVE) != 0u)
    {
        wf_b2_verify_live_dce(f->arena, f->fn, f->fi, f->out, &err);
    }
    if (err.ok && (kernel & WF_B2_K_MATCH) != 0u)
    {
        wf_b2_verify_match(f->arena, f->fn, f->fi, f->out, &err);
    }
    if (err.ok && (kernel & WF_B2_K_RA) != 0u)
    {
        wf_b2_verify_ra(f->arena, f->fn, f->fi, f->out, &err);
    }
    return err.ok;
}

// Whether this site of class C is one to try; counting only counts it.
static bool b2_fault_take(B2Faults* f, uint32_t c)
{
    B2FaultTally* const t = &f->tally[c];
    bool take = false;
    if (f->counting)
    {
        t->sites += 1u;
    }
    else
    {
        take = t->seen % t->stride == 0u;
        t->seen += 1u;
    }
    return take;
}

// Run the class's checker on the output as it is now, with the fault in it.
static void b2_fault_try(B2Faults* f, uint32_t c, uint32_t b, uint32_t k, bool harmless)
{
    B2FaultTally* const t = &f->tally[c];
    const bool passed = b2_fault_accepts(f, b2_fault_rows[c].kernel);
    t->tried += 1u;
    t->caught += passed ? 0u : 1u;
    t->harmless += passed && harmless ? 1u : 0u;
    if (passed && !harmless)
    {
        const WfOptSymbol* const sym = &f->mod->syms[f->fn->sym_id];
        fprintf(stderr, "FAULT PASSED [%s] fn#%u (%.*s) bb=%u item=%u\n", b2_fault_rows[c].name, f->fi,
                (int)sym->name_len, f->mod->str_pool + sym->name_off, b, k);
        f->ok = false;
    }
}

static void b2_fault_enter(const B2Faults* f, uint32_t b, B2FaultState* st)
{
    const WfOptB2FuncOut* const out = f->out;
    memset(st->reg, 0xFF, sizeof(st->reg));
    memset(st->lost, 0xFF, sizeof(st->lost));
    memset(st->slot, 0xFF, (size_t)b2_fault_slots(out) * sizeof(uint32_t));
    for (uint32_t k = 0u; k < out->bb_entry_cnt[b]; k += 1u)
    {
        const WfOptB2EntryLoc* const el = &out->bb_entries[out->bb_entry_off[b] + k];
        *(el->reg != BUSTER_WF_B2_REG_NONE ? &st->reg[el->reg] : &st->slot[el->slot]) = el->val;
    }
}

// The location an inserted move writes and the value it puts there.
static uint32_t* b2_fault_move(B2FaultState* st, const WfOptPhysMop* pm, const WfOptPhysCert* pc, uint32_t* v)
{
    uint32_t* const to = pm->op == WF_MOP2_SPILL_STORE ? &st->slot[pc->slot] : &st->reg[pm->dst_reg];
    *v = pc->val;
    if (pm->op == WF_MOP2_MOV_RR || pm->op == WF_MOP2_XCHG_RR || pm->op == WF_MOP2_SPILL_STORE)
    {
        *v = st->reg[pm->src0_reg];
    }
    else if (pm->op == WF_MOP2_RELOAD_LOAD)
    {
        *v = st->slot[pc->slot];
    }
    return to;
}

static void b2_fault_step(const B2Faults* f, const WfOptPhysMop* pm, const WfOptPhysCert* pc, B2FaultState* st)
{
    if (pm->dst_reg != BUSTER_WF_B2_REG_NONE)
    {
        st->lost[pm->dst_reg] = BUSTER_WF_IR_VAL_NONE;
    }
    if (pc->vmop == BUSTER_WF_B2_VMOP_NONE)
    {
        uint32_t v = 0u;
        uint32_t* const to = b2_fault_move(st, pm, pc, &v);
        if (pm->op == WF_MOP2_XCHG_RR)
        {
            st->reg[pm->src0_reg] = *to;
        }
        *to = v;
    }
    else
    {
        const uint32_t dst = f->out->vmops[pc->vmop].v_dst;
        const bool call = pm->op == WF_MOP2_CALL_REL || pm->op == WF_MOP2_CALL_IND || pm->op == WF_MOP2_MEMCPY ||
                          pm->op == WF_MOP2_MEMMOVE || pm->op == WF_MOP2_MEMSET || pm->op == WF_MOP2_ATOMIC_RMW ||
                          pm->op == WF_MOP2_VA_START || pm->op == WF_MOP2_VA_ARG || pm->op == WF_MOP2_VA_COPY || pm->op == WF_MOP2_WIDE ||
                          pm->op == WF_MOP2_X86_SYS;
        const bool div = pm->op >= WF_MOP2_IDIV && pm->op <= WF_MOP2_UREM;
        for (uint32_t r = 0u; call && r < BUSTER_WF_B2_PHYS_REG_COUNT; r += 1u)
        {
            const bool kept = r == 3u || (r >= 12u && r <= 15u);
            st->lost[r] = kept || r == pm->dst_reg ? BUSTER_WF_IR_VAL_NONE : st->reg[r];
            st->reg[r] = kept ? st->reg[r] : BUSTER_WF_IR_VAL_NONE;
        }
        if (div || pm->op == WF_MOP2_ATOMIC_CAS)
        {
            st->reg[BUSTER_WF_B2_GPR_RAX] = BUSTER_WF_IR_VAL_NONE;
            st->reg[BUSTER_WF_B2_GPR_RDX] = div ? BUSTER_WF_IR_VAL_NONE : st->reg[BUSTER_WF_B2_GPR_RDX];
        }
        if (pm->op == WF_MOP2_COPY)
        {
            st->reg[pm->dst_reg] = BUSTER_WF_IR_VAL_NONE;
        }
        if (dst < f->out->val_count)
        {
            if (dst >= f->fn->inst_count)
            {
                const uint32_t slots = b2_fault_slots(f->out);
                for (uint32_t r = 0u; r < BUSTER_WF_B2_PHYS_REG_COUNT; r += 1u)
                {
                    st->reg[r] = st->reg[r] == dst ? BUSTER_WF_IR_VAL_NONE : st->reg[r];
                }
                for (uint32_t s = 0u; s < slots; s += 1u)
                {
                    st->slot[s] = st->slot[s] == dst ? BUSTER_WF_IR_VAL_NONE : st->slot[s];
                }
            }
            *(pm->dst_reg != BUSTER_WF_B2_REG_NONE ? &st->reg[pm->dst_reg] : &st->slot[pc->slot]) = dst;
        }
    }
}

// Whether operation K of a list of COUNT saves a register that an operation borrows, in a slot past the values', or gives
// it back: both go by the same register, unlike the moves that break a cycle. It is saved whether or not its value is
// read again.
static bool b2_fault_borrows(const B2Faults* f, const WfOptPhysMop* pm, const WfOptPhysCert* pc, uint32_t k, uint32_t count)
{
    const bool save = pm[k].op == WF_MOP2_SPILL_STORE;
    bool found = false;
    if ((save || pm[k].op == WF_MOP2_RELOAD_LOAD) && pc[k].slot >= f->out->spill_slot_count)
    {
        for (uint32_t q = save ? k + 1u : 0u; q < (save ? count : k) && !found; q += 1u)
        {
            const bool pair = pc[q].slot == pc[k].slot && pm[q].op == (save ? WF_MOP2_RELOAD_LOAD : WF_MOP2_SPILL_STORE);
            found = pair && (save ? pm[q].dst_reg == pm[k].src0_reg : pm[q].src0_reg == pm[k].dst_reg);
        }
    }
    return found;
}

// A call runs for its effects even when all readers of its result are dead, and a division because
// it can trap. Spilling that result then changes nothing. Include phi arguments, calls and home writes.
static bool b2_fault_unused_result(const B2Faults* f, uint32_t v)
{
    const WfOptFunc* const fn = f->fn;
    bool unused = v < fn->inst_count;
    for (uint32_t h = 0u; unused && h < fn->home_write_count; h += 1u)
    {
        unused = fn->home_writes[h].val != v;
    }
    for (uint32_t i = 0u; unused && i < fn->inst_count; i += 1u)
    {
        if (wf_b2_bit_get(f->out->live_bits, i))
        {
            uint32_t operand = 0u;
            for (uint32_t k = 0u; unused && wf_b2v_operand(fn, i, k, &operand); k += 1u)
            {
                unused = operand != v;
            }
        }
    }
    return unused;
}

// Take operation K out of a list of COUNT, try, and put it back.
static void b2_fault_drop(B2Faults* f, uint32_t c, uint32_t b, WfOptPhysMop* pm, WfOptPhysCert* pc, uint32_t k,
                          uint32_t* count, bool harmless)
{
    const WfOptPhysMop pm0 = pm[k];
    const WfOptPhysCert pc0 = pc[k];
    const size_t tail = (size_t)*count - k - 1u;
    memmove(&pm[k], &pm[k + 1u], tail * sizeof(*pm));
    memmove(&pc[k], &pc[k + 1u], tail * sizeof(*pc));
    *count -= 1u;
    b2_fault_try(f, c, b, k, harmless);
    *count += 1u;
    memmove(&pm[k + 1u], &pm[k], tail * sizeof(*pm));
    memmove(&pc[k + 1u], &pc[k], tail * sizeof(*pc));
    pm[k] = pm0;
    pc[k] = pc0;
}

// One register field of a selected operation replaced by its class's first register, or by the second where it is that.
static void b2_fault_operand(B2Faults* f, uint32_t c, uint32_t b, uint32_t k, uint8_t* field, const B2FaultState* st)
{
    const uint8_t was = *field;
    if (was < BUSTER_WF_B2_KMASK_BASE && b2_fault_take(f, c))
    {
        const uint8_t first = was < BUSTER_WF_B2_XMM_BASE ? BUSTER_WF_B2_GPR_RAX : BUSTER_WF_B2_XMM_BASE;
        const uint8_t now = was == first ? (uint8_t)(first + 1u) : first;
        *field = now;
        b2_fault_try(f, c, b, k, st->reg[now] == st->reg[was]);
        *field = was;
    }
}

static bool b2_fault_reads_flags(uint8_t op)
{
    return op == WF_MOP2_JCC || op == WF_MOP2_SETCC || op == WF_MOP2_CMOVCC;
}

static bool b2_fault_is_store(uint8_t op)
{
    return op == WF_MOP2_STORE || op == WF_MOP2_STORE_MI;
}

static bool b2_fault_has_imm(uint8_t op)
{
    return op == WF_MOP2_ADD_RI || op == WF_MOP2_SUB_RI || op == WF_MOP2_AND_RI || op == WF_MOP2_CMP_RI ||
           op == WF_MOP2_SHL_RI;
}

// Operation K of a list, which moves more than 16 bytes between a register and a spill slot, as one of WIDTH bytes, in the first slot
// of 16 bytes past the values' if it has no more. HARMLESS where what is lost isn't needed.
static void b2_fault_narrow(B2Faults* f, uint32_t c, uint32_t b, uint32_t k, WfOptPhysMop* pm, WfOptPhysCert* pc, uint8_t width, bool harmless)
{
    const WfOptPhysMop pm0 = *pm;
    const WfOptPhysCert pc0 = *pc;
    pm->width = width;
    if (width <= 16u)
    {
        pc->slot = (uint16_t)f->out->spill_slot_count;
        pm->disp = -(int32_t)(((f->out->static_alloca_bytes + 15u) & ~15u) + (pc->slot + 1u) * 16u);
    }
    b2_fault_try(f, c, b, k, harmless);
    *pm = pm0;
    *pc = pc0;
}

// Whether OP with FLAGS on WIDTH bytes makes a constant of more than 16. Where that lies in the pool stands in the displacement.
static bool b2_fault_wide_constant(uint8_t op, uint8_t flags, uint8_t width)
{
    return width > 16u && (op == WF_MOP2_MOV_FCONST || (op == WF_MOP2_ARG_MOV && (flags & BUSTER_WF_PMOP_F_HAS_IMM) != 0u));
}

static bool b2_fault_is_mask(uint8_t r)
{
    return wf_b2_reg_rclass(r) == WF_B2_RC_K;
}

// Whether WORD, on WIDTH bytes, is an operation on more than 16 or one with a mask, and *OTHER one beside it.
static bool b2_fault_other_vector(uint32_t word, uint8_t width, uint32_t* other)
{
    const uint32_t what = wf_ir_vec_what(word);
    *other = wf_ir_vec_pack((what ^ 1u) < WF_VEC_COUNT ? what ^ 1u : what - 1u, wf_ir_vec_imm(word));
    return width > 16u || wf_ir_vec_shapes[what] >= WF_VEC_SHAPE_CMP;
}

// Whether machine operation OP with WORD writes over one of three operands, and *OTHER, the same with another one first.
static bool b2_fault_over(uint8_t op, uint32_t word, uint32_t* other)
{
    const uint32_t what = wf_ir_vec_what(word);
    const bool over = op == WF_MOP2_VEC && wf_ir_vec_overwrites(what);
    *other = wf_ir_vec_pack(what, (wf_ir_vec_imm(word) + 1u) % 3u); // the second table too, which no permute writes over
    return over;
}

// Whether M has the same operands as OTHER, b2_fault_over's, as with one factor twice.
static bool b2_fault_over_is_same(const WfOptMop* m, uint32_t other)
{
    const uint32_t sources[3] = { m->v_src0, m->v_src1, m->v_src2 };
    bool same = true;
    for (uint32_t k = 0u; k < 3u; k += 1u)
    {
        same = same && sources[wf_ir_vec_place(wf_ir_vec_imm(m->aux), k)] == sources[wf_ir_vec_place(wf_ir_vec_imm(other), k)];
    }
    return same;
}

// A vector register that no operation of OUT names, or none.
static uint8_t b2_fault_unused(const WfOptB2FuncOut* out)
{
    uint64_t used = 0u;
    for (uint32_t k = 0u; k < out->pmop_count; k += 1u)
    {
        const uint8_t regs[4] = { out->pmops[k].dst_reg, out->pmops[k].src0_reg, out->pmops[k].src1_reg, out->pmops[k].idx_reg };
        for (uint32_t r = 0u; r < 4u; r += 1u)
        {
            used |= regs[r] < BUSTER_WF_B2_PHYS_REG_COUNT ? UINT64_C(1) << regs[r] : 0u;
        }
    }
    uint8_t unused = BUSTER_WF_B2_REG_NONE;
    for (uint8_t r = BUSTER_WF_B2_XMM_BASE; r < BUSTER_WF_B2_XMM_BASE + 16u; r += 1u)
    {
        unused = ((used >> r) & 1u) == 0u ? r : unused;
    }
    return unused;
}

// The shape of vector operation WORD, if operation OP is one, and else none that masks have.
static uint8_t b2_fault_shape(uint8_t op, uint32_t word)
{
    return op == WF_MOP2_VEC ? wf_ir_vec_shapes[wf_ir_vec_what(word)] : (uint8_t)WF_VEC_SHAPE_HALF;
}

// Whether an operation of shape SHAPE has a vector of indexes.
static bool b2_fault_is_indexed(uint8_t shape)
{
    return shape == WF_VEC_SHAPE_GATHER || shape == WF_VEC_SHAPE_SCATTER;
}

// The faults in allocated operation K of block B, whose state before it is ST, that only an access under a mask makes possible.
static void b2_fault_access_pmop(B2Faults* f, uint32_t b, uint32_t k, const B2FaultState* st)
{
    WfOptB2FuncOut* const out = f->out;
    WfOptPhysMop* const list = &out->pmops[out->bb_pmop_off[b]];
    WfOptPhysCert* const certs = &out->pcerts[out->bb_pmop_off[b]];
    uint32_t* const count = &out->bb_pmop_cnt[b];
    WfOptPhysMop* const pm = &list[k];
    const WfOptPhysMop pm0 = *pm;
    const uint8_t shape = b2_fault_shape(pm0.op, (uint32_t)pm0.imm32);
    const uint32_t word = (uint32_t)pm0.imm32;
    if (pm0.op == WF_MOP2_MASK_IN)
    {
        const bool constant = (pm0.flags & BUSTER_WF_PMOP_F_HAS_IMM) != 0u;
        const bool in_reg = pm0.src1_reg != BUSTER_WF_B2_REG_NONE;
        if (b2_fault_take(f, B2_FAULT_RA_LANES_OTHER))
        {
            pm->src1_reg = !in_reg ? pm0.src1_reg : (uint8_t)(pm0.src1_reg == BUSTER_WF_B2_KMASK_BASE + 1u ? pm0.src1_reg + 1u : pm0.src1_reg - 1u);
            pm->disp += constant ? 1 : in_reg ? 0 : 16;
            b2_fault_try(f, B2_FAULT_RA_LANES_OTHER, b, k, in_reg && st->reg[pm->src1_reg] == st->reg[pm0.src1_reg]);
            *pm = pm0;
        }
        if (b2_fault_take(f, B2_FAULT_RA_LANES_NONE))
        {
            // K-Match forgot it too, so that every operation it selected is there and only k7 lacks something.
            WfOptMop* const m = &out->vmops[certs[k].vmop];
            const WfOptMop m0 = *m;
            *m = (WfOptMop){ .op = WF_MOP2_NOP, .ir_id = m0.ir_id, .v_dst = out->val_count, .v_src0 = out->val_count, .v_src1 = out->val_count, .v_src2 = out->val_count };
            *pm = (WfOptPhysMop){ .op = WF_MOP2_NOP, .dst_reg = BUSTER_WF_B2_REG_NONE, .src0_reg = BUSTER_WF_B2_REG_NONE, .src1_reg = BUSTER_WF_B2_REG_NONE, .idx_reg = BUSTER_WF_B2_REG_NONE };
            b2_fault_try(f, B2_FAULT_RA_LANES_NONE, b, k, false);
            *m = m0;
            *pm = pm0;
        }
        uint32_t next = k + 1u;
        while (next < *count && (list[next].op != WF_MOP2_MASK_IN || memcmp(&list[next], &pm0, sizeof(pm0)) == 0))
        {
            next += 1u;
        }
        const WfOptMop* const m = &out->vmops[certs[k].vmop];
        const WfOptMop* const n = &out->vmops[certs[next < *count ? next : k].vmop];
        const bool same = m->v_src1 == n->v_src1 && m->disp == n->disp && m->aux == n->aux; // from another place
        if (next < *count && !same && b2_fault_take(f, B2_FAULT_RA_LANES_SWAP))
        {
            const WfOptPhysMop second = list[next];
            *pm = second;
            list[next] = pm0;
            const bool there = second.src1_reg != BUSTER_WF_B2_REG_NONE && in_reg && st->reg[second.src1_reg] == st->reg[pm0.src1_reg];
            b2_fault_try(f, B2_FAULT_RA_LANES_SWAP, b, k, there);
            *pm = pm0;
            list[next] = second;
        }
    }
    else if (pm0.op == WF_MOP2_VEC && wf_ir_vec_is_memory(wf_ir_vec_what(word)))
    {
        if (b2_fault_take(f, B2_FAULT_RA_ACCESS_PLACE))
        {
            pm->disp += 8;
            b2_fault_try(f, B2_FAULT_RA_ACCESS_PLACE, b, k, false);
            *pm = pm0;
        }
        if ((b2_fault_is_indexed(shape) || (shape == WF_VEC_SHAPE_LOAD && pm0.src1_reg != BUSTER_WF_B2_REG_NONE)) && b2_fault_take(f, B2_FAULT_RA_ACCESS_SCALE))
        {
            pm->imm32 = b2_fault_is_indexed(shape) ? (int32_t)wf_ir_vec_pack(wf_ir_vec_what(word), wf_ir_vec_imm(word) ^ 1u) : pm0.imm32;
            pm->cc_scale = b2_fault_is_indexed(shape) ? pm0.cc_scale : wf_b2_pack_cc_scale(0u, wf_b2_unpack_scale(pm0.cc_scale) ^ 1u, false);
            b2_fault_try(f, B2_FAULT_RA_ACCESS_SCALE, b, k, false);
            *pm = pm0;
        }
        if (b2_fault_is_indexed(shape) && b2_fault_take(f, B2_FAULT_RA_ACCESS_SIZE))
        {
            pm->cc_scale = pm0.cc_scale == 16u ? 32u : pm0.cc_scale / 2u;
            b2_fault_try(f, B2_FAULT_RA_ACCESS_SIZE, b, k, false);
            *pm = pm0;
        }
        if (shape == WF_VEC_SHAPE_GATHER && out->rpo_count == 1u && b2_fault_take(f, B2_FAULT_RA_ACCESS_INDEX))
        {
            // The two registers change places in all that follows, so that nothing is lost of an index that dies here.
            b2x_exchange_from(out, out->bb_pmop_off[b] + k + 1u, pm0.dst_reg, pm0.src1_reg);
            pm->dst_reg = pm0.src1_reg;
            b2_fault_try(f, B2_FAULT_RA_ACCESS_INDEX, b, k, false);
            *pm = pm0;
            b2x_exchange_from(out, out->bb_pmop_off[b] + k + 1u, pm0.dst_reg, pm0.src1_reg);
        }
    }
}

// The faults in allocated operation K of block B, whose state before it is ST, that only a mask makes possible.
static void b2_fault_mask_pmop(B2Faults* f, uint32_t b, uint32_t k, const B2FaultState* st)
{
    WfOptB2FuncOut* const out = f->out;
    WfOptPhysMop* const pm = &out->pmops[out->bb_pmop_off[b] + k];
    const WfOptPhysCert* const pc = &out->pcerts[out->bb_pmop_off[b] + k];
    const WfOptPhysMop pm0 = *pm;
    uint8_t* const fields[3] = { &pm->src0_reg, &pm->src1_reg, &pm->idx_reg };
    if (pc->vmop != BUSTER_WF_B2_VMOP_NONE)
    {
        for (uint32_t s = 0u; s < 3u; s += 1u)
        {
            const uint8_t was = *fields[s];
            if (b2_fault_is_mask(was) && b2_fault_take(f, B2_FAULT_RA_MASK_REGISTER))
            {
                const uint8_t now = (uint8_t)(was == BUSTER_WF_B2_KMASK_BASE + 1u ? was + 1u : was - 1u);
                *fields[s] = now;
                b2_fault_try(f, B2_FAULT_RA_MASK_REGISTER, b, k, st->reg[now] == st->reg[was]);
                *pm = pm0;
            }
        }
        if (pm0.op == WF_MOP2_VEC && b2_fault_is_mask(pm0.idx_reg) && b2_fault_take(f, B2_FAULT_RA_MASK_NONE))
        {
            pm->idx_reg = BUSTER_WF_B2_REG_NONE;
            b2_fault_try(f, B2_FAULT_RA_MASK_NONE, b, k, false);
            *pm = pm0;
        }
        const uint8_t shape = b2_fault_shape(pm0.op, (uint32_t)pm0.imm32);
        if (shape == WF_VEC_SHAPE_CMP && b2_fault_take(f, B2_FAULT_RA_MASK_ORDER))
        {
            pm->imm32 = (int32_t)wf_ir_vec_pack(wf_ir_vec_what((uint32_t)pm0.imm32), wf_ir_vec_imm((uint32_t)pm0.imm32) ^ 1u);
            b2_fault_try(f, B2_FAULT_RA_MASK_ORDER, b, k, false);
            *pm = pm0;
        }
        if (shape == WF_VEC_SHAPE_KTEST && pm0.src1_reg != BUSTER_WF_B2_REG_NONE && pm0.src1_reg != pm0.src0_reg && b2_fault_take(f, B2_FAULT_RA_MASK_SWAP))
        {
            pm->src0_reg = pm0.src1_reg;
            pm->src1_reg = pm0.src0_reg;
            b2_fault_try(f, B2_FAULT_RA_MASK_SWAP, b, k, st->reg[pm0.src0_reg] == st->reg[pm0.src1_reg]);
            *pm = pm0;
        }
    }
    else if (pm0.op == WF_MOP2_SPILL_STORE || pm0.op == WF_MOP2_RELOAD_LOAD)
    {
        const bool store = pm0.op == WF_MOP2_SPILL_STORE;
        const uint32_t v = store ? st->reg[pm0.src0_reg] : st->slot[pc->slot];
        const uint32_t half = b2_fault_is_mask(store ? pm0.src0_reg : pm0.dst_reg) ? b2_fault_value_width(f, v) / 2u : 0u;
        if (half != 0u && b2_fault_take(f, B2_FAULT_RA_MASK_PART))
        {
            pm->width = (uint8_t)half;
            b2_fault_try(f, B2_FAULT_RA_MASK_PART, b, k, b2_fault_borrows(f, pm - k, pc - k, k, out->bb_pmop_cnt[b]));
            *pm = pm0;
        }
    }
}

// If operation K of block B, whose state before it is ST, loads a value from its slot that one of registers [FIRST, END) had before the last call, it takes the
// value from there instead, as if the call had left it. That may be the register that it comes back to.
static void b2_fault_past_call(B2Faults* f, uint32_t c, uint32_t b, uint32_t k, const B2FaultState* st, uint32_t first, uint32_t end)
{
    WfOptB2FuncOut* const out = f->out;
    WfOptPhysMop* const pm = &out->pmops[out->bb_pmop_off[b] + k];
    WfOptPhysCert* const pc = &out->pcerts[out->bb_pmop_off[b] + k];
    uint8_t from = BUSTER_WF_B2_REG_NONE;
    for (uint32_t r = first; pc->vmop == BUSTER_WF_B2_VMOP_NONE && pm->op == WF_MOP2_RELOAD_LOAD && r < end; r += 1u)
    {
        from = st->lost[r] != BUSTER_WF_IR_VAL_NONE && st->lost[r] == st->slot[pc->slot] ? (uint8_t)r : from;
    }
    if (from == pm->dst_reg && from != BUSTER_WF_B2_REG_NONE)
    {
        if (b2_fault_take(f, c))
        {
            b2_fault_drop(f, c, b, pm - k, pc - k, k, &out->bb_pmop_cnt[b], false);
        }
    }
    else if (from != BUSTER_WF_B2_REG_NONE && b2_fault_take(f, c))
    {
        const WfOptPhysMop pm0 = *pm;
        const WfOptPhysCert pc0 = *pc;
        pm->op = WF_MOP2_MOV_RR;
        pm->flags = pm0.flags & BUSTER_WF_PMOP_F_EDGE_MOVE;
        pm->src0_reg = from;
        pm->disp = 0;
        pc->slot = BUSTER_WF_B2_SLOT_NONE;
        b2_fault_try(f, c, b, k, false);
        *pm = pm0;
        *pc = pc0;
    }
}

// The faults in allocated operation K of block B, whose state before it is ST, that only a wide value makes possible.
static void b2_fault_wide_pmop(B2Faults* f, uint32_t b, uint32_t k, const B2FaultState* st)
{
    WfOptB2FuncOut* const out = f->out;
    WfOptPhysMop* const pm = &out->pmops[out->bb_pmop_off[b] + k];
    WfOptPhysCert* const pc = &out->pcerts[out->bb_pmop_off[b] + k];
    const bool moves = pc->vmop == BUSTER_WF_B2_VMOP_NONE && pm->width > 16u && (pm->op == WF_MOP2_SPILL_STORE || pm->op == WF_MOP2_RELOAD_LOAD);
    if (moves && b2_fault_take(f, B2_FAULT_RA_WIDE_SLOT))
    {
        const bool borrows = b2_fault_borrows(f, pm - k, pc - k, k, out->bb_pmop_cnt[b]);
        b2_fault_narrow(f, B2_FAULT_RA_WIDE_SLOT, b, k, pm, pc, 16u, borrows);
    }
    if (moves && b2_fault_take(f, B2_FAULT_RA_WIDE_PLACE))
    {
        // Whatever the register holds: K-Emit looks for a move of 16 bytes among the slots below rbp.
        const uint8_t width = pm->width;
        pm->width = 16u;
        b2_fault_try(f, B2_FAULT_RA_WIDE_PLACE, b, k, false);
        pm->width = width;
    }
    if (moves)
    {
        b2_fault_past_call(f, B2_FAULT_RA_WIDE_CALL, b, k, st, BUSTER_WF_B2_XMM_BASE, BUSTER_WF_B2_PHYS_REG_COUNT);
    }
    uint32_t other = 0u;
    if (pm->op == WF_MOP2_VEC && b2_fault_other_vector((uint32_t)pm->imm32, pm->width, &other) && b2_fault_take(f, B2_FAULT_RA_WIDE_VECTOR))
    {
        const int32_t was = pm->imm32;
        pm->imm32 = (int32_t)other;
        b2_fault_try(f, B2_FAULT_RA_WIDE_VECTOR, b, k, false);
        pm->imm32 = was;
    }
    if (pm->op == WF_MOP2_VEC && pm->cc_scale != 0u && b2_fault_take(f, B2_FAULT_RA_WIDE_FROM))
    {
        const uint8_t was = pm->cc_scale;
        pm->cc_scale = was > 1u ? was / 2u : 2u;
        b2_fault_try(f, B2_FAULT_RA_WIDE_FROM, b, k, false);
        pm->cc_scale = was;
    }
    const bool third = pm->op == WF_MOP2_VEC && pm->dst_reg != pm->src0_reg && wf_b2_reg_rclass(pm->dst_reg) == wf_b2_reg_rclass(pm->src0_reg);
    if (third && b2_fault_take(f, B2_FAULT_RA_WIDE_THIRD))
    {
        const uint8_t to = pm->dst_reg;
        pm->dst_reg = pm->src0_reg;
        b2_fault_try(f, B2_FAULT_RA_WIDE_THIRD, b, k, false);
        pm->dst_reg = to;
    }
    if (b2_fault_over(pm->op, (uint32_t)pm->imm32, &other))
    {
        const WfOptPhysMop pm0 = *pm;
        const uint8_t unused = out->rpo_count == 1u ? b2_fault_unused(out) : BUSTER_WF_B2_REG_NONE;
        if (b2_fault_take(f, B2_FAULT_RA_WIDE_OVER))
        {
            pm->imm32 = (int32_t)other;
            b2_fault_try(f, B2_FAULT_RA_WIDE_OVER, b, k, false);
            *pm = pm0;
        }
        if (b2_fault_take(f, B2_FAULT_RA_WIDE_OPERANDS))
        {
            pm->src1_reg = pm0.idx_reg;
            pm->idx_reg = pm0.src1_reg;
            b2_fault_try(f, B2_FAULT_RA_WIDE_OPERANDS, b, k, st->reg[pm0.src1_reg] == st->reg[pm0.idx_reg]);
            *pm = pm0;
        }
        if (unused != BUSTER_WF_B2_REG_NONE && b2_fault_take(f, B2_FAULT_RA_WIDE_APART_FROM))
        {
            // All that follows reads it where it is now.
            b2x_exchange_from(out, out->bb_pmop_off[b] + k + 1u, pm0.dst_reg, unused);
            pm->dst_reg = unused;
            b2_fault_try(f, B2_FAULT_RA_WIDE_APART_FROM, b, k, false);
            *pm = pm0;
            b2x_exchange_from(out, out->bb_pmop_off[b] + k + 1u, pm0.dst_reg, unused);
        }
    }
    if (b2_fault_wide_constant(pm->op, pm->flags, pm->width) && b2_fault_take(f, B2_FAULT_RA_WIDE_CONSTANT))
    {
        // By turns another number of them and another first one.
        const WfOptPhysMop pm0 = *pm;
        pm->imm32 ^= k % 2u == 0u ? 3 : 0;
        pm->disp ^= k % 2u == 0u ? 0 : 1;
        b2_fault_try(f, B2_FAULT_RA_WIDE_CONSTANT, b, k, false);
        *pm = pm0;
    }
}

// Exchanges registers A and B in all of OUT.
static void b2_fault_exchange(WfOptB2FuncOut* out, uint8_t a, uint8_t b)
{
    b2x_exchange_from(out, 0u, a, b);
    for (uint32_t k = 0u; k < out->edge_mop_count; k += 1u)
    {
        WfOptPhysMop* const pm = &out->edge_mops[k];
        uint8_t* const fields[4] = { &pm->dst_reg, &pm->src0_reg, &pm->src1_reg, &pm->idx_reg };
        for (uint32_t r = 0u; r < 4u; r += 1u)
        {
            *fields[r] = *fields[r] == a ? b : *fields[r] == b ? a : *fields[r];
        }
    }
    for (uint32_t k = 0u; k < out->bb_entry_total; k += 1u)
    {
        WfOptB2EntryLoc* const el = &out->bb_entries[k];
        el->reg = el->reg == a ? b : el->reg == b ? a : el->reg;
    }
}

// Moves every wide spill slot of OUT to half its distance from the first, or BACK. Returns whether there are two.
static bool b2_fault_squeeze(WfOptB2FuncOut* out, bool back)
{
    bool two = false;
    for (uint32_t k = 0u; k < out->pmop_count + out->edge_mop_count; k += 1u)
    {
        WfOptPhysMop* const pm = k < out->pmop_count ? &out->pmops[k] : &out->edge_mops[k - out->pmop_count];
        const uint16_t slot = k < out->pmop_count ? out->pcerts[k].slot : out->edge_certs[k - out->pmop_count].slot;
        if (out->wide_slot_count != 0u && slot != BUSTER_WF_B2_SLOT_NONE && slot >= out->wide_slot_first)
        {
            two = two || slot != out->wide_slot_first;
            pm->disp = back ? pm->disp * 2 : pm->disp / 2;
        }
    }
    return two;
}

// The faults that a function with wide values has as a whole.
static void b2_fault_wide_tables(B2Faults* f)
{
    WfOptB2FuncOut* const out = f->out;
    const bool two = b2_fault_squeeze(out, false);
    if (two && b2_fault_take(f, B2_FAULT_RA_WIDE_APART))
    {
        b2_fault_try(f, B2_FAULT_RA_WIDE_APART, 0u, 0u, false);
    }
    (void)b2_fault_squeeze(out, true);
    if (b2_fault_take(f, B2_FAULT_RA_WIDE_BYTES))
    {
        const uint8_t was = out->wide_bytes;
        out->wide_bytes = was == 64u ? 32u : 64u;
        b2_fault_try(f, B2_FAULT_RA_WIDE_BYTES, 0u, 0u, false);
        out->wide_bytes = was;
    }
    for (uint32_t k = 0u; k < out->bb_entry_total; k += 1u)
    {
        WfOptB2EntryLoc* const el = &out->bb_entries[k];
        const bool wide = el->slot != BUSTER_WF_B2_SLOT_NONE && el->slot >= out->wide_slot_first;
        const bool other = wide ? out->spill_slot_count != 0u : out->wide_slot_count != 0u;
        if (el->slot != BUSTER_WF_B2_SLOT_NONE && other && b2_fault_take(f, B2_FAULT_RA_WIDE_ENTRY))
        {
            const uint16_t was = el->slot;
            el->slot = wide ? 0u : out->wide_slot_first;
            b2_fault_try(f, B2_FAULT_RA_WIDE_ENTRY, 0u, k, false);
            el->slot = was;
        }
    }
    // One of xmm8 to xmm15, in which no call passes anything, holds a value of up to 16 bytes, or a wide one where the target has no
    // xmm16, and becomes one of xmm24 to xmm31.
    uint8_t reg = BUSTER_WF_B2_REG_NONE;
    const bool upper = (wf_ir_type_isa(WF_IR_TY_V512) & ~f->fn->isa) == 0u;
    for (uint32_t k = 0u; k < out->pmop_count; k += 1u)
    {
        const WfOptPhysMop* const pm = &out->pmops[k];
        const bool there = pm->dst_reg >= BUSTER_WF_B2_XMM_BASE + 8u && pm->dst_reg < BUSTER_WF_B2_KMASK_BASE;
        reg = there && (upper ? pm->width <= 16u : pm->width > 16u) && out->pcerts[k].vmop != BUSTER_WF_B2_VMOP_NONE ? pm->dst_reg : reg;
    }
    if (reg != BUSTER_WF_B2_REG_NONE && b2_fault_take(f, B2_FAULT_RA_WIDE_BANK))
    {
        const uint8_t other = (uint8_t)(reg - BUSTER_WF_B2_XMM_BASE + BUSTER_WF_B2_XMM_HIGH_BASE);
        b2_fault_exchange(out, reg, other);
        b2_fault_try(f, B2_FAULT_RA_WIDE_BANK, 0u, reg, false);
        b2_fault_exchange(out, reg, other);
    }
}

// Puts all masks of one register in k0 or, where that is an odd one, in k7, and says the wrong thing about whether there are any.
static void b2_fault_mask_tables(B2Faults* f)
{
    WfOptB2FuncOut* const out = f->out;
    if (b2_fault_take(f, B2_FAULT_RA_MASK_FLAG))
    {
        out->has_masks = !out->has_masks;
        b2_fault_try(f, B2_FAULT_RA_MASK_FLAG, 0u, 0u, false);
        out->has_masks = !out->has_masks;
    }
    uint8_t reg = BUSTER_WF_B2_REG_NONE;
    for (uint32_t k = 0u; k < out->pmop_count; k += 1u)
    {
        reg = b2_fault_is_mask(out->pmops[k].dst_reg) && out->pcerts[k].vmop != BUSTER_WF_B2_VMOP_NONE ? out->pmops[k].dst_reg : reg;
    }
    if (reg != BUSTER_WF_B2_REG_NONE && b2_fault_take(f, B2_FAULT_RA_MASK_BANK))
    {
        const uint8_t other = (uint8_t)(BUSTER_WF_B2_KMASK_BASE + (reg % 2u != 0u ? 7u : 0u));
        b2_fault_exchange(out, reg, other);
        b2_fault_try(f, B2_FAULT_RA_MASK_BANK, 0u, reg, false);
        b2_fault_exchange(out, reg, other);
    }
}

// The faults in allocated operation K of block B, whose state before it is ST.
static void b2_fault_pmop(B2Faults* f, uint32_t b, uint32_t k, B2FaultState* st)
{
    WfOptB2FuncOut* const out = f->out;
    WfOptPhysMop* const list = &out->pmops[out->bb_pmop_off[b]];
    WfOptPhysCert* const certs = &out->pcerts[out->bb_pmop_off[b]];
    uint32_t* const count = &out->bb_pmop_cnt[b];
    WfOptPhysMop* const pm = &list[k];
    const WfOptPhysMop pm0 = *pm;
    const uint8_t op = pm0.op;
    const bool selected = certs[k].vmop != BUSTER_WF_B2_VMOP_NONE;
    const bool in_blk_edge = !selected && (pm0.flags & BUSTER_WF_PMOP_F_EDGE_MOVE) != 0u;
    if (out->wide_bytes != 0u || out->has_masks)
    {
        b2_fault_wide_pmop(f, b, k, st);
        b2_fault_mask_pmop(f, b, k, st);
        b2_fault_access_pmop(f, b, k, st);
    }
    if (selected)
    {
        b2_fault_operand(f, B2_FAULT_RA_SRC0, b, k, &pm->src0_reg, st);
        if (op != WF_MOP2_JMP_TABLE) // its src1 is a scratch register: any other free one is as good
        {
            b2_fault_operand(f, B2_FAULT_RA_SRC1, b, k, &pm->src1_reg, st);
        }
        b2_fault_operand(f, B2_FAULT_RA_SRC2, b, k, &pm->idx_reg, st);
    }
    if (in_blk_edge)
    {
        const WfOptBlock* const blk = &f->fn->blocks[b];
        bool back = false;
        for (uint32_t s = 0u; s < blk->succ_count && !back; s += 1u)
        {
            back = out->rpo_num[f->fn->succs[blk->succ_off + s]] <= out->rpo_num[b];
        }
        const uint32_t c = back ? B2_FAULT_RA_DROP_BACK_MOVE : B2_FAULT_RA_DROP_FORWARD_MOVE;
        if (b2_fault_take(f, c))
        {
            uint32_t v = 0u;
            const uint32_t* const to = b2_fault_move(st, pm, &certs[k], &v);
            b2_fault_drop(f, c, b, list, certs, k, count, *to == v || b2_fault_borrows(f, list, certs, k, *count));
        }
    }
    if (op == WF_MOP2_RELOAD_LOAD || op == WF_MOP2_SPILL_STORE)
    {
        const bool reload = op == WF_MOP2_RELOAD_LOAD;
        const uint32_t drop = reload ? B2_FAULT_RA_DROP_RELOAD : B2_FAULT_RA_DROP_SPILL;
        const uint32_t offset = reload ? B2_FAULT_RA_RELOAD_OFFSET : B2_FAULT_RA_SPILL_OFFSET;
        if (!in_blk_edge && b2_fault_take(f, drop))
        {
            uint32_t v = 0u;
            const uint32_t* const to = b2_fault_move(st, pm, &certs[k], &v);
            const bool unused = !reload && b2_fault_unused_result(f, v);
            b2_fault_drop(f, drop, b, list, certs, k, count, *to == v || unused || b2_fault_borrows(f, list, certs, k, *count));
        }
        if (b2_fault_take(f, offset))
        {
            pm->disp += 8;
            b2_fault_try(f, offset, b, k, false);
            *pm = pm0;
        }
    }
    if (out->prices != NULL)
    {
        // Only a function with prices leaves an integer or pointer in such a register over a call.
        b2_fault_past_call(f, B2_FAULT_RA_CALL, b, k, st, 0u, 16u);
    }
    if (b2_fault_is_store(op) && b2_fault_take(f, B2_FAULT_RA_DROP_STORE))
    {
        b2_fault_drop(f, B2_FAULT_RA_DROP_STORE, b, list, certs, k, count, false);
    }
    if (op == WF_MOP2_ADD_RR && b2_fault_take(f, B2_FAULT_RA_ADD_SUB))
    {
        pm->op = WF_MOP2_SUB_RR;
        b2_fault_try(f, B2_FAULT_RA_ADD_SUB, b, k, false);
        *pm = pm0;
    }
    if (b2_fault_reads_flags(op) && b2_fault_take(f, B2_FAULT_RA_CONDITION))
    {
        pm->cc_scale ^= 1u;
        b2_fault_try(f, B2_FAULT_RA_CONDITION, b, k, false);
        *pm = pm0;
    }
    if (pm0.width >= 4u && pm0.width <= 8u && b2_fault_take(f, B2_FAULT_RA_WIDTH))
    {
        // A register that is lent is saved whole, and half of that can be enough for a mask or a narrow integer.
        const bool store = op == WF_MOP2_SPILL_STORE;
        const bool lent = !selected && (store || op == WF_MOP2_RELOAD_LOAD);
        const uint32_t v = !lent ? BUSTER_WF_IR_VAL_NONE : store ? st->reg[pm0.src0_reg] : st->slot[certs[k].slot];
        pm->width = pm0.width / 2u;
        b2_fault_try(f, B2_FAULT_RA_WIDTH, b, k, lent && b2_fault_value_width(f, v) <= pm->width);
        *pm = pm0;
    }
    if (op == WF_MOP2_COPY && wf_b2_copy_frame_bytes(pm0.cc_scale) != 0u && b2_fault_take(f, B2_FAULT_RA_DISP))
    {
        pm->imm32 += 8;
        b2_fault_try(f, B2_FAULT_RA_DISP, b, k, false);
        *pm = pm0;
    }
    const bool aggregate = (op == WF_MOP2_PARAM_IN || op == WF_MOP2_RESULT || op == WF_MOP2_COPY || op == WF_MOP2_FILL || op == WF_MOP2_LEA_FRAME) &&
                           (pm0.flags & BUSTER_WF_PMOP_F_MEM_FRAME) != 0u;
    if ((op == WF_MOP2_LOAD || op == WF_MOP2_STORE || aggregate) && b2_fault_take(f, B2_FAULT_RA_DISP))
    {
        pm->disp += 8;
        b2_fault_try(f, B2_FAULT_RA_DISP, b, k, false);
        *pm = pm0;
    }
    if ((b2_fault_has_imm(op) || op == WF_MOP2_STORE_MI || op == WF_MOP2_MOV_RI32) &&
        b2_fault_take(f, B2_FAULT_RA_IMMEDIATE))
    {
        // A register form has its immediate in disp, a memory form in imm32.
        const bool in_disp = op != WF_MOP2_STORE_MI;
        pm->disp ^= in_disp ? 1 : 0;
        pm->imm32 ^= in_disp ? 0 : 1;
        b2_fault_try(f, B2_FAULT_RA_IMMEDIATE, b, k, false);
        *pm = pm0;
    }
    if ((pm0.flags & BUSTER_WF_PMOP_F_FOLDED_SPILL) != 0u && b2_fault_take(f, B2_FAULT_RA_FOLD_OFFSET))
    {
        pm->disp += 16;
        b2_fault_try(f, B2_FAULT_RA_FOLD_OFFSET, b, k, false);
        *pm = pm0;
    }
    if (op == WF_MOP2_ARG_MOV && b2_fault_take(f, B2_FAULT_RA_ARG_REG))
    {
        pm->cc_scale ^= 1u;
        b2_fault_try(f, B2_FAULT_RA_ARG_REG, b, k, false);
        *pm = pm0;
    }
    if (op == WF_MOP2_ARG_MOV && b2_fault_take(f, B2_FAULT_RA_ARG_SIGN))
    {
        pm->cc_scale ^= BUSTER_WF_B2_ARG_SIGNED;
        b2_fault_try(f, B2_FAULT_RA_ARG_SIGN, b, k, false);
        *pm = pm0;
    }
    if (op == WF_MOP2_PARAM_IN && b2_fault_take(f, B2_FAULT_RA_PARAM))
    {
        pm->imm32 += 1;
        b2_fault_try(f, B2_FAULT_RA_PARAM, b, k, false);
        *pm = pm0;
    }
    if (op == WF_MOP2_COPY && pm0.src1_reg < 16u && b2_fault_take(f, B2_FAULT_RA_SCRATCH))
    {
        pm->dst_reg = pm0.src1_reg;
        b2_fault_try(f, B2_FAULT_RA_SCRATCH, b, k, false);
        *pm = pm0;
    }
    if (op == WF_MOP2_JMP_TABLE && pm0.src0_reg < 16u && pm0.src1_reg < 16u && b2_fault_take(f, B2_FAULT_RA_SCRATCH))
    {
        pm->src1_reg = pm0.src0_reg;
        b2_fault_try(f, B2_FAULT_RA_SCRATCH, b, k, false);
        *pm = pm0;
    }
    if (selected && pm0.dst_reg < 16u &&
        (op == WF_MOP2_CALL_REL || op == WF_MOP2_CALL_IND || (op >= WF_MOP2_IDIV && op <= WF_MOP2_UREM)) &&
        b2_fault_take(f, B2_FAULT_RA_RESULT_REG))
    {
        pm->dst_reg = BUSTER_WF_B2_GPR_RCX;
        b2_fault_try(f, B2_FAULT_RA_RESULT_REG, b, k, false);
        *pm = pm0;
    }
    if (selected && k + 1u < *count && certs[k + 1u].vmop != BUSTER_WF_B2_VMOP_NONE &&
        b2_fault_take(f, B2_FAULT_RA_SWAP_OPS))
    {
        const WfOptPhysCert pc0 = certs[k];
        pm[0] = pm[1];
        certs[k] = certs[k + 1u];
        pm[1] = pm0;
        certs[k + 1u] = pc0;
        b2_fault_try(f, B2_FAULT_RA_SWAP_OPS, b, k, false);
        certs[k + 1u] = certs[k];
        certs[k] = pc0;
        pm[1] = pm[0];
        *pm = pm0;
    }
}

// Takes operation K out of block B's selected ones, or with M puts that there.
static void b2_fault_shift(B2Faults* f, uint32_t b, uint32_t k, const WfOptMop* m)
{
    WfOptB2FuncOut* const out = f->out;
    WfOptMop* const at = &out->vmops[out->bb_vmop_off[b] + k];
    const size_t tail = (size_t)out->bb_vmop_cnt[b] - k - (m == NULL ? 1u : 0u);
    if (m == NULL)
    {
        memmove(at, at + 1, tail * sizeof(*at));
        out->bb_vmop_cnt[b] -= 1u;
    }
    else
    {
        memmove(at + 1, at, tail * sizeof(*at));
        out->bb_vmop_cnt[b] += 1u;
        *at = *m;
    }
}

static bool b2_fault_is_access(const WfOptMop* m)
{
    return m->op == WF_MOP2_VEC && (m->flags & BUSTER_WF_VMOP_F_HAS_MEM) != 0u;
}

// A load that only operation K of block B reads, its second operand, moved into that past stores or scatters under a mask, one at least,
// and past nothing else that changes memory. It is what K-Match does where there is none.
static void b2_fault_fold(B2Faults* f, uint32_t b, uint32_t k)
{
    WfOptMop* const list = &f->out->vmops[f->out->bb_vmop_off[b]];
    const WfOptMop m0 = list[k];
    const WfB2vArith arith = wf_b2v_arith[m0.ir_id < f->fn->inst_count ? f->fn->insts[m0.ir_id].op : (uint8_t)WF_IR_OP_NOP];
    const uint32_t v = m0.v_src1;
    uint32_t at = k;
    bool crosses = false;
    bool other = arith.rr != m0.op || arith.rm == WF_MOP2_NOP || v >= f->fn->inst_count || v == m0.v_src0;
    while (at > 0u && !other && (at == k || list[at].v_dst != v))
    {
        at -= 1u;
        const bool changes = (list[at].flags & BUSTER_WF_VMOP_F_SIDE_EFFECT) != 0u;
        crosses = crosses || (changes && b2_fault_is_access(&list[at]));
        other = changes && !b2_fault_is_access(&list[at]) && list[at].op != WF_MOP2_MASK_IN;
    }
    const WfOptMop load = list[at];
    if (!other && crosses && at < k && load.v_dst == v && load.op == WF_MOP2_LOAD && load.width == m0.width && b2_fault_take(f, B2_FAULT_MATCH_ACCESS_FOLD))
    {
        const bool rip = (load.flags & BUSTER_WF_VMOP_F_MEM_RIP) != 0u;
        list[k].op = arith.rm;
        list[k].flags = (uint8_t)(m0.flags | (load.flags & BUSTER_WF_PMOP_F_COPY_MASK));
        list[k].cc_scale = load.cc_scale;
        list[k].v_src1 = load.v_src0;
        list[k].v_src2 = load.v_src1;
        list[k].disp = load.disp;
        list[k].aux = rip ? load.aux : v;
        b2_fault_shift(f, b, at, NULL);
        f->out->folded_away[load.ir_id] = 1u;
        b2_fault_try(f, B2_FAULT_MATCH_ACCESS_FOLD, b, k, false);
        f->out->folded_away[load.ir_id] = 0u;
        b2_fault_shift(f, b, at, &load);
        list[k] = m0;
    }
}

// The aggregate that operation K of block B, a RESULT, puts into an object of its own, put into the variable that a copy stores it to instead,
// past accesses under a mask, one at least, and nothing else that uses memory. It is what K-Match does where there is none.
static void b2_fault_land(B2Faults* f, uint32_t b, uint32_t k)
{
    WfOptMop* const list = &f->out->vmops[f->out->bb_vmop_off[b]];
    const uint32_t count = f->out->bb_vmop_cnt[b];
    const WfOptMop m0 = list[k];
    const bool apart = k + 1u < count && list[k + 1u].op == WF_MOP2_LEA_FRAME && list[k + 1u].disp == m0.disp;
    const uint32_t v = apart ? list[k + 1u].v_dst : 0u;
    uint32_t at = k + 2u;
    bool crosses = false;
    bool other = !apart;
    while (at < count && !other && list[at].v_src1 != v)
    {
        const bool uses = (list[at].flags & (BUSTER_WF_VMOP_F_HAS_MEM | BUSTER_WF_VMOP_F_SIDE_EFFECT)) != 0u;
        crosses = crosses || b2_fault_is_access(&list[at]);
        other = uses && !b2_fault_is_access(&list[at]) && list[at].op != WF_MOP2_MASK_IN;
        at += 1u;
    }
    if (!other && crosses && at < count && list[at].op == WF_MOP2_COPY && (list[at].flags & BUSTER_WF_VMOP_F_MEM_FRAME) != 0u && b2_fault_take(f, B2_FAULT_MATCH_ACCESS_LAND))
    {
        const WfOptMop copy = list[at];
        const WfOptMop address = list[k + 1u];
        list[k].disp = copy.disp;
        b2_fault_shift(f, b, at, NULL);
        b2_fault_shift(f, b, k + 1u, NULL);
        f->out->folded_away[copy.ir_id] = 1u;
        b2_fault_try(f, B2_FAULT_MATCH_ACCESS_LAND, b, k, false);
        f->out->folded_away[copy.ir_id] = 0u;
        b2_fault_shift(f, b, k + 1u, &address);
        b2_fault_shift(f, b, at, &copy);
        list[k] = m0;
    }
}

// The faults in selected operation K of block B that only an access under a mask makes possible.
static void b2_fault_access_vmop(B2Faults* f, uint32_t b, uint32_t k)
{
    WfOptB2FuncOut* const out = f->out;
    WfOptMop* const list = &out->vmops[out->bb_vmop_off[b]];
    WfOptMop* const m = &list[k];
    const WfOptMop m0 = *m;
    const uint8_t shape = b2_fault_shape(m0.op, m0.aux);
    if (m0.op == WF_MOP2_MASK_IN)
    {
        const bool constant = (m0.flags & BUSTER_WF_VMOP_F_HAS_IMM) != 0u;
        uint32_t other = f->fn->inst_count;
        for (uint32_t q = 0u; q < k; q += 1u)
        {
            const uint32_t v = list[q].v_dst;
            other = v < f->fn->inst_count && v != m0.v_src1 && wf_ir_type_is_mask(f->fn->insts[v].ty) ? v : other;
        }
        if ((constant || other < f->fn->inst_count) && b2_fault_take(f, B2_FAULT_MATCH_LANES_OTHER))
        {
            m->disp ^= constant ? 1 : 0;
            m->v_src1 = constant ? m0.v_src1 : other;
            b2_fault_try(f, B2_FAULT_MATCH_LANES_OTHER, b, k, false);
            *m = m0;
        }
        if (b2_fault_take(f, B2_FAULT_MATCH_LANES_NONE))
        {
            b2_fault_shift(f, b, k, NULL);
            b2_fault_try(f, B2_FAULT_MATCH_LANES_NONE, b, k, false);
            b2_fault_shift(f, b, k, &m0);
        }
        uint32_t next = k + 1u;
        while (next < out->bb_vmop_cnt[b] && (list[next].op != WF_MOP2_MASK_IN || (list[next].v_src1 == m0.v_src1 && list[next].disp == m0.disp && list[next].aux == m0.aux)))
        {
            next += 1u;
        }
        if (next < out->bb_vmop_cnt[b] && b2_fault_take(f, B2_FAULT_MATCH_LANES_SWAP))
        {
            // Each stays its own row's.
            const WfOptMop second = list[next];
            *m = second;
            m->ir_id = m0.ir_id;
            list[next] = m0;
            list[next].ir_id = second.ir_id;
            b2_fault_try(f, B2_FAULT_MATCH_LANES_SWAP, b, k, false);
            *m = m0;
            list[next] = second;
        }
    }
    else if (b2_fault_is_access(&m0))
    {
        if (b2_fault_take(f, B2_FAULT_MATCH_ACCESS_PLACE))
        {
            m->disp += 8;
            b2_fault_try(f, B2_FAULT_MATCH_ACCESS_PLACE, b, k, false);
            *m = m0;
        }
        if ((b2_fault_is_indexed(shape) || (shape == WF_VEC_SHAPE_LOAD && m0.v_src1 < out->val_count)) && b2_fault_take(f, B2_FAULT_MATCH_ACCESS_SCALE))
        {
            m->aux = b2_fault_is_indexed(shape) ? wf_ir_vec_pack(wf_ir_vec_what(m0.aux), wf_ir_vec_imm(m0.aux) ^ 1u) : m0.aux;
            m->cc_scale = b2_fault_is_indexed(shape) ? m0.cc_scale : wf_b2_pack_cc_scale(0u, wf_b2_unpack_scale(m0.cc_scale) ^ 1u, false);
            b2_fault_try(f, B2_FAULT_MATCH_ACCESS_SCALE, b, k, false);
            *m = m0;
        }
        if (b2_fault_is_indexed(shape) && b2_fault_take(f, B2_FAULT_MATCH_ACCESS_SIZE))
        {
            m->cc_scale = m0.cc_scale == 16u ? 32u : m0.cc_scale / 2u;
            b2_fault_try(f, B2_FAULT_MATCH_ACCESS_SIZE, b, k, false);
            *m = m0;
        }
        if (out->rpo_count == 1u && b2_fault_take(f, B2_FAULT_MATCH_ACCESS_TWICE))
        {
            // K-Match fills its list from the end, and has room for more operations than a function can have: 64 are left in front.
            out->vmops -= 1;
            memmove(out->vmops, out->vmops + 1, ((size_t)k + 1u) * sizeof(*m));
            out->vmop_count += 1u;
            out->bb_vmop_cnt[b] += 1u;
            b2_fault_try(f, B2_FAULT_MATCH_ACCESS_TWICE, b, k, false);
            out->bb_vmop_cnt[b] -= 1u;
            out->vmop_count -= 1u;
            memmove(out->vmops + 1, out->vmops, ((size_t)k + 1u) * sizeof(*m));
            out->vmops += 1;
        }
    }
    else if (m0.op == WF_MOP2_RESULT)
    {
        b2_fault_land(f, b, k);
    }
    else
    {
        b2_fault_fold(f, b, k);
    }
}

// The faults in selected operation K of block B.
static void b2_fault_vmop(B2Faults* f, uint32_t b, uint32_t k)
{
    WfOptB2FuncOut* const out = f->out;
    WfOptMop* const m = &out->vmops[out->bb_vmop_off[b] + k];
    const WfOptMop m0 = *m;
    const uint8_t op = m0.op;
    const uint32_t ni = f->fn->inst_count;
    const uint32_t before = k > 0u ? m[-1].v_dst : ni;
    uint32_t other = 0u;
    if (out->has_masks)
    {
        b2_fault_access_vmop(f, b, k);
    }
    if (op == WF_MOP2_VEC && b2_fault_other_vector(m0.aux, m0.width, &other) && b2_fault_take(f, B2_FAULT_MATCH_WIDE_VECTOR))
    {
        m->aux = other;
        b2_fault_try(f, B2_FAULT_MATCH_WIDE_VECTOR, b, k, false);
        *m = m0;
    }
    if (op == WF_MOP2_VEC && m0.cc_scale != 0u && b2_fault_take(f, B2_FAULT_MATCH_WIDE_FROM))
    {
        m->cc_scale = m0.cc_scale > 1u ? m0.cc_scale / 2u : 2u;
        b2_fault_try(f, B2_FAULT_MATCH_WIDE_FROM, b, k, false);
        *m = m0;
    }
    if (b2_fault_over(op, m0.aux, &other))
    {
        if (b2_fault_take(f, B2_FAULT_MATCH_WIDE_OVER))
        {
            m->aux = other;
            b2_fault_try(f, B2_FAULT_MATCH_WIDE_OVER, b, k, b2_fault_over_is_same(&m0, other));
            *m = m0;
        }
        if (wf_ir_vec_shapes[wf_ir_vec_what(m0.aux)] == WF_VEC_SHAPE_PERM2 && b2_fault_take(f, B2_FAULT_MATCH_WIDE_TABLE))
        {
            // All as it would be if an instruction wrote over the second table.
            const uint32_t sources[3] = { m0.v_src0, m0.v_src1, m0.v_src2 };
            m->aux = wf_ir_vec_pack(wf_ir_vec_what(m0.aux), 2u);
            m->v_src0 = sources[wf_ir_vec_place(wf_ir_vec_imm(m0.aux), 2u)];
            m->v_src1 = sources[wf_ir_vec_place(wf_ir_vec_imm(m0.aux), 0u)];
            m->v_src2 = sources[wf_ir_vec_place(wf_ir_vec_imm(m0.aux), 1u)];
            b2_fault_try(f, B2_FAULT_MATCH_WIDE_TABLE, b, k, false);
            *m = m0;
        }
        if (m0.v_src1 != m0.v_src2 && b2_fault_take(f, B2_FAULT_MATCH_WIDE_OPERANDS))
        {
            m->v_src1 = m0.v_src2;
            m->v_src2 = m0.v_src1;
            b2_fault_try(f, B2_FAULT_MATCH_WIDE_OPERANDS, b, k, false);
            *m = m0;
        }
    }
    else if (op == WF_MOP2_VEC && m0.v_src2 < f->out->val_count)
    {
        if (b2_fault_take(f, B2_FAULT_MATCH_MASK_NONE))
        {
            m->v_src2 = f->out->val_count;
            b2_fault_try(f, B2_FAULT_MATCH_MASK_NONE, b, k, false);
            *m = m0;
        }
        if (before < ni && before != m0.v_src2 && b2_fault_take(f, B2_FAULT_MATCH_MASK_OTHER))
        {
            m->v_src2 = before;
            b2_fault_try(f, B2_FAULT_MATCH_MASK_OTHER, b, k, false);
            *m = m0;
        }
    }
    if (b2_fault_shape(op, m0.aux) == WF_VEC_SHAPE_CMP && b2_fault_take(f, B2_FAULT_MATCH_MASK_ORDER))
    {
        m->aux = wf_ir_vec_pack(wf_ir_vec_what(m0.aux), wf_ir_vec_imm(m0.aux) ^ 1u);
        b2_fault_try(f, B2_FAULT_MATCH_MASK_ORDER, b, k, false);
        *m = m0;
    }
    const bool tests = b2_fault_shape(op, m0.aux) == WF_VEC_SHAPE_KTEST;
    if (tests && b2_fault_take(f, B2_FAULT_MATCH_MASK_QUESTION))
    {
        // The operation behind it reads the flags.
        m[1].cc_scale ^= wf_b2_mask_cc(WF_VEC_KANY) ^ wf_b2_mask_cc(WF_VEC_KALL);
        b2_fault_try(f, B2_FAULT_MATCH_MASK_QUESTION, b, k, false);
        m[1].cc_scale ^= wf_b2_mask_cc(WF_VEC_KANY) ^ wf_b2_mask_cc(WF_VEC_KALL);
    }
    if (tests && m0.v_src1 < f->out->val_count && b2_fault_take(f, B2_FAULT_MATCH_MASK_TEST))
    {
        m->v_src1 = f->out->val_count;
        b2_fault_try(f, B2_FAULT_MATCH_MASK_TEST, b, k, false);
        *m = m0;
    }
    if (tests && m0.v_src1 < f->out->val_count && m0.v_src1 != m0.v_src0 && b2_fault_take(f, B2_FAULT_MATCH_MASK_SWAP))
    {
        m->v_src0 = m0.v_src1;
        m->v_src1 = m0.v_src0;
        b2_fault_try(f, B2_FAULT_MATCH_MASK_SWAP, b, k, false);
        *m = m0;
    }
    if (op == WF_MOP2_MOV_FCONST && m0.width > 16u && b2_fault_take(f, B2_FAULT_MATCH_WIDE_CONSTANT))
    {
        m->aux ^= k % 2u == 0u ? 3u : 0u;
        m->disp ^= k % 2u == 0u ? 0 : 1;
        b2_fault_try(f, B2_FAULT_MATCH_WIDE_CONSTANT, b, k, false);
        *m = m0;
    }
    if (b2_fault_is_store(op) && b2_fault_take(f, B2_FAULT_MATCH_DROP_STORE))
    {
        const size_t tail = (size_t)out->bb_vmop_cnt[b] - k - 1u;
        memmove(m, m + 1, tail * sizeof(*m));
        out->bb_vmop_cnt[b] -= 1u;
        b2_fault_try(f, B2_FAULT_MATCH_DROP_STORE, b, k, false);
        out->bb_vmop_cnt[b] += 1u;
        memmove(m + 1, m, tail * sizeof(*m));
        *m = m0;
    }
    if (op == WF_MOP2_ADD_RR && b2_fault_take(f, B2_FAULT_MATCH_ADD_SUB))
    {
        m->op = WF_MOP2_SUB_RR;
        b2_fault_try(f, B2_FAULT_MATCH_ADD_SUB, b, k, false);
        *m = m0;
    }
    if (op == WF_MOP2_LEA_SIB && m0.v_src1 < ni && b2_fault_take(f, B2_FAULT_MATCH_LEA_SCALE))
    {
        m->cc_scale = wf_b2_pack_cc_scale(0, (uint8_t)(wf_b2_unpack_scale(m0.cc_scale) ^ 1), wf_b2_fits_i8(m0.disp));
        b2_fault_try(f, B2_FAULT_MATCH_LEA_SCALE, b, k, false);
        *m = m0;
    }
    if (op == WF_MOP2_LEA_SIB && b2_fault_take(f, B2_FAULT_MATCH_LEA_DISP))
    {
        m->disp += 1;
        b2_fault_try(f, B2_FAULT_MATCH_LEA_DISP, b, k, false);
        *m = m0;
    }
    if ((op == WF_MOP2_SHLX || op == WF_MOP2_SHRX) && (m0.cc_scale & 0x3Fu) != 0u &&
        b2_fault_take(f, B2_FAULT_MATCH_ROTATE_DIR))
    {
        const bool by_imm = (m0.flags & BUSTER_WF_VMOP_F_HAS_IMM) != 0u;
        const bool half = by_imm && (uint32_t)m0.disp * 2u == 8u * (uint32_t)m0.width;
        m->op = op == WF_MOP2_SHLX ? WF_MOP2_SHRX : WF_MOP2_SHLX;
        m->cc_scale = BUSTER_WF_B2_ROT_TW;
        b2_fault_try(f, B2_FAULT_MATCH_ROTATE_DIR, b, k, half);
        *m = m0;
    }
    if (b2_fault_reads_flags(op) && b2_fault_take(f, B2_FAULT_MATCH_CONDITION))
    {
        m->cc_scale ^= 1u;
        b2_fault_try(f, B2_FAULT_MATCH_CONDITION, b, k, false);
        *m = m0;
    }
    if (op == WF_MOP2_SUB_RR && m0.v_src0 != m0.v_src1 && b2_fault_take(f, B2_FAULT_MATCH_SUB_SWAP))
    {
        m->v_src0 = m0.v_src1;
        m->v_src1 = m0.v_src0;
        b2_fault_try(f, B2_FAULT_MATCH_SUB_SWAP, b, k, false);
        *m = m0;
    }
    if (m0.v_src0 < ni && before < ni && before != m0.v_src0 && b2_fault_take(f, B2_FAULT_MATCH_OPERAND))
    {
        m->v_src0 = before;
        b2_fault_try(f, B2_FAULT_MATCH_OPERAND, b, k, false);
        *m = m0;
    }
    if ((op == WF_MOP2_LOAD || op == WF_MOP2_STORE) && b2_fault_take(f, B2_FAULT_MATCH_DISP))
    {
        m->disp += 8;
        b2_fault_try(f, B2_FAULT_MATCH_DISP, b, k, false);
        *m = m0;
    }
    if (b2_fault_has_imm(op) && b2_fault_take(f, B2_FAULT_MATCH_IMMEDIATE))
    {
        m->disp ^= 1;
        b2_fault_try(f, B2_FAULT_MATCH_IMMEDIATE, b, k, false);
        *m = m0;
    }
    if ((op == WF_MOP2_LOAD || op == WF_MOP2_STORE) && (m0.flags & BUSTER_WF_VMOP_F_MEM_RIP) != 0u &&
        b2_fault_take(f, B2_FAULT_MATCH_SYMBOL))
    {
        m->aux ^= 1u;
        b2_fault_try(f, B2_FAULT_MATCH_SYMBOL, b, k, false);
        *m = m0;
    }
    if (op == WF_MOP2_ARG_MOV && b2_fault_take(f, B2_FAULT_MATCH_ARG_REG))
    {
        m->cc_scale ^= 1u;
        b2_fault_try(f, B2_FAULT_MATCH_ARG_REG, b, k, false);
        *m = m0;
    }
    if (op == WF_MOP2_ARG_MOV && b2_fault_take(f, B2_FAULT_MATCH_ARG_SIGN))
    {
        m->cc_scale ^= BUSTER_WF_B2_ARG_SIGNED;
        b2_fault_try(f, B2_FAULT_MATCH_ARG_SIGN, b, k, false);
        *m = m0;
    }
    if (op == WF_MOP2_CALL_REL && (m0.cc_scale & 15u) != 0u && b2_fault_take(f, B2_FAULT_MATCH_VECTOR_COUNT))
    {
        m->cc_scale += 1u;
        b2_fault_try(f, B2_FAULT_MATCH_VECTOR_COUNT, b, k, false);
        *m = m0;
    }
    const bool source = op == WF_MOP2_COPY && wf_b2_copy_frame_bytes(m0.cc_scale) != 0u;
    if (source && b2_fault_take(f, B2_FAULT_MATCH_PLACE))
    {
        m->aux += 8u;
        b2_fault_try(f, B2_FAULT_MATCH_PLACE, b, k, false);
        *m = m0;
    }
    if ((op == WF_MOP2_COPY || op == WF_MOP2_FILL || op == WF_MOP2_MEMCPY) && b2_fault_take(f, B2_FAULT_MATCH_COPY_SIZE))
    {
        if (source)
        {
            m->cc_scale += 2u;
        }
        else
        {
            m->aux += 1u;
        }
        b2_fault_try(f, B2_FAULT_MATCH_COPY_SIZE, b, k, false);
        *m = m0;
    }
    if (op == WF_MOP2_LEA_FRAME && f->fn->insts[m0.ir_id].op != WF_IR_OP_ALLOCA && b2_fault_take(f, B2_FAULT_MATCH_OBJECT))
    {
        m->disp += 16;
        b2_fault_try(f, B2_FAULT_MATCH_OBJECT, b, k, false);
        *m = m0;
    }
    if (op == WF_MOP2_RESULT && b2_fault_take(f, B2_FAULT_MATCH_RESULT_CLASS))
    {
        m->cc_scale = (m0.flags & BUSTER_WF_VMOP_F_MEM_FRAME) == 0u ? (uint8_t)(m0.cc_scale ^ 1u)
                      : m0.cc_scale == WF_IR_ABI_INT                ? (uint8_t)WF_IR_ABI_SSE
                                                                    : (uint8_t)WF_IR_ABI_INT;
        b2_fault_try(f, B2_FAULT_MATCH_RESULT_CLASS, b, k, false);
        *m = m0;
    }
    const bool member = op == WF_MOP2_LEA_FRAME && f->fn->insts[m0.ir_id].op == WF_IR_OP_PTRADD;
    const bool moves = member || op == WF_MOP2_PARAM_IN || op == WF_MOP2_RESULT || op == WF_MOP2_COPY || op == WF_MOP2_FILL ||
                       op == WF_MOP2_MEMCPY || op == WF_MOP2_ARG_MOV;
    if (moves && (m0.flags & BUSTER_WF_VMOP_F_MEM_FRAME) != 0u && b2_fault_take(f, B2_FAULT_MATCH_PLACE))
    {
        m->disp += 8;
        b2_fault_try(f, B2_FAULT_MATCH_PLACE, b, k, false);
        *m = m0;
    }
    if (op == WF_MOP2_UCOMIS_RR && m0.v_src0 != m0.v_src1 && b2_fault_take(f, B2_FAULT_MATCH_FLOAT_ORDER))
    {
        // Equality and the tests for a NaN are the same either way.
        const uint8_t cc = m[1].cc_scale & 15u;
        m->v_src0 = m0.v_src1;
        m->v_src1 = m0.v_src0;
        b2_fault_try(f, B2_FAULT_MATCH_FLOAT_ORDER, b, k, !(cc == 2u || cc == 3u || cc == 6u || cc == 7u));
        *m = m0;
    }
    if (op == WF_MOP2_WIDE && b2_fault_take(f, B2_FAULT_MATCH_WIDE))
    {
        m->aux ^= 1u;
        b2_fault_try(f, B2_FAULT_MATCH_WIDE, b, k, false);
        *m = m0;
    }
    if (op == WF_MOP2_VEC && (m0.flags & BUSTER_WF_VMOP_F_HAS_IMM) != 0u &&
        wf_ir_vec_shapes[wf_ir_vec_what(m0.aux)] == WF_VEC_SHAPE_SHIFT && b2_fault_take(f, B2_FAULT_MATCH_VEC_SHIFT_IMM))
    {
        m->aux = wf_ir_vec_pack(wf_ir_vec_what(m0.aux), wf_ir_vec_imm(m0.aux) ^ 1u);
        b2_fault_try(f, B2_FAULT_MATCH_VEC_SHIFT_IMM, b, k, false);
        *m = m0;
    }
    if (op == WF_MOP2_JCC && (uint32_t)m0.disp != m0.aux && b2_fault_take(f, B2_FAULT_MATCH_BRANCH))
    {
        m->disp = (int32_t)m0.aux;
        m->aux = (uint32_t)m0.disp;
        b2_fault_try(f, B2_FAULT_MATCH_BRANCH, b, k, false);
        *m = m0;
    }
    if (op == WF_MOP2_JMP && b2_fault_take(f, B2_FAULT_MATCH_JUMP))
    {
        m->disp = (int32_t)BUSTER_WF_IR_BB_NONE;
        b2_fault_try(f, B2_FAULT_MATCH_JUMP, b, k, false);
        *m = m0;
    }
}

// Every move of the edges out of block B dropped in turn, from the state ST at its end.
static void b2_fault_edges(B2Faults* f, uint32_t b, const B2FaultState* st, B2FaultState* walk)
{
    WfOptB2FuncOut* const out = f->out;
    const WfOptBlock* const blk = &f->fn->blocks[b];
    for (uint32_t s = 0u; s < blk->succ_count; s += 1u)
    {
        const uint32_t e = blk->succ_off + s;
        const bool back = out->rpo_num[f->fn->succs[e]] <= out->rpo_num[b];
        const uint32_t c = back ? B2_FAULT_RA_DROP_BACK_MOVE : B2_FAULT_RA_DROP_FORWARD_MOVE;
        WfOptPhysMop* const list = &out->edge_mops[out->edge_mop_off[e]];
        WfOptPhysCert* const certs = &out->edge_certs[out->edge_mop_off[e]];
        if (!f->counting && out->edge_mop_cnt[e] != 0u)
        {
            memcpy(walk->reg, st->reg, sizeof(walk->reg));
            memcpy(walk->slot, st->slot, (size_t)b2_fault_slots(out) * sizeof(uint32_t));
        }
        for (uint32_t k = 0u; k < out->edge_mop_cnt[e]; k += 1u)
        {
            if (b2_fault_take(f, c))
            {
                uint32_t v = 0u;
                const uint32_t* const to = b2_fault_move(walk, &list[k], &certs[k], &v);
                const bool same = *to == v || b2_fault_borrows(f, list, certs, k, out->edge_mop_cnt[e]);
                b2_fault_drop(f, c, b, list, certs, k, &out->edge_mop_cnt[e], same);
            }
            const bool in_slot = list[k].op == WF_MOP2_SPILL_STORE || list[k].op == WF_MOP2_RELOAD_LOAD;
            if (in_slot && list[k].width > 16u && b2_fault_take(f, B2_FAULT_RA_WIDE_EDGE))
            {
                // A register that is only lent may hold less than what is saved, or nothing.
                const uint32_t v = list[k].op == WF_MOP2_SPILL_STORE ? walk->reg[list[k].src0_reg] : walk->slot[certs[k].slot];
                const uint8_t half = list[k].width / 2u;
                const bool enough = half > 16u ? b2_fault_value_width(f, v) <= half : b2_fault_borrows(f, list, certs, k, out->edge_mop_cnt[e]);
                b2_fault_narrow(f, B2_FAULT_RA_WIDE_EDGE, b, k, &list[k], &certs[k], half, enough);
            }
            if (!f->counting)
            {
                b2_fault_step(f, &list[k], &certs[k], walk);
            }
        }
    }
}

// The faults that belong to the whole function or to one block's tables.
static void b2_fault_tables(B2Faults* f)
{
    WfOptB2FuncOut* const out = f->out;
    const uint16_t mask = out->callee_saved_mask;
    if (mask != 0u && b2_fault_take(f, B2_FAULT_RA_CALLEE_MASK))
    {
        out->callee_saved_mask = (uint16_t)(mask & (mask - 1u));
        b2_fault_try(f, B2_FAULT_RA_CALLEE_MASK, 0u, mask, false);
        out->callee_saved_mask = mask;
    }
    for (uint32_t k = 0u; k < out->bb_entry_total; k += 1u)
    {
        WfOptB2EntryLoc* const el = &out->bb_entries[k];
        if (el->reg < 16u && b2_fault_take(f, B2_FAULT_RA_ENTRY_REG))
        {
            const uint8_t was = el->reg;
            el->reg = was == BUSTER_WF_B2_GPR_RAX ? BUSTER_WF_B2_GPR_RCX : BUSTER_WF_B2_GPR_RAX;
            b2_fault_try(f, B2_FAULT_RA_ENTRY_REG, 0u, k, false);
            el->reg = was;
        }
    }
    uint32_t prev_alloca = UINT32_MAX;
    for (uint32_t i = 0u; i < f->fn->inst_count; i += 1u)
    {
        const bool live = wf_b2_bit_get(out->live_bits, i);
        if (live && b2_fault_take(f, B2_FAULT_LIVE_BIT))
        {
            out->live_bits[i >> 6] ^= UINT64_C(1) << (i & 63u);
            b2_fault_try(f, B2_FAULT_LIVE_BIT, 0u, i, false);
            out->live_bits[i >> 6] ^= UINT64_C(1) << (i & 63u);
        }
        const bool scatter = f->fn->insts[i].op == WF_IR_OP_VEC_MASK || f->fn->insts[i].op == WF_IR_OP_VEC_SCATTER;
        if (scatter && live && b2_fault_take(f, B2_FAULT_LIVE_LANES))
        {
            out->live_bits[i >> 6] ^= UINT64_C(1) << (i & 63u);
            b2_fault_try(f, B2_FAULT_LIVE_LANES, 0u, i, false);
            out->live_bits[i >> 6] ^= UINT64_C(1) << (i & 63u);
        }
        if (live && out->alloca_off != NULL && f->fn->insts[i].op == WF_IR_OP_ALLOCA &&
            f->fn->insts[i].op0 == BUSTER_WF_IR_VAL_NONE)
        {
            const uint32_t saved = out->alloca_off[i];
            if (prev_alloca == UINT32_MAX && b2_fault_take(f, B2_FAULT_MATCH_FRAME_NULL))
            {
                uint32_t* const map = out->alloca_off;
                out->alloca_off = NULL;
                b2_fault_try(f, B2_FAULT_MATCH_FRAME_NULL, 0u, i, false);
                out->alloca_off = map;
            }
            if (b2_fault_take(f, B2_FAULT_MATCH_FRAME_ALIGN))
            {
                out->alloca_off[i] = saved - 4u;
                b2_fault_try(f, B2_FAULT_MATCH_FRAME_ALIGN, 0u, i, false);
                out->alloca_off[i] = saved;
            }
            if (b2_fault_take(f, B2_FAULT_MATCH_FRAME_RANGE))
            {
                out->alloca_off[i] = out->static_alloca_bytes + 16u;
                b2_fault_try(f, B2_FAULT_MATCH_FRAME_RANGE, 0u, i, false);
                out->alloca_off[i] = saved;
            }
            if (prev_alloca != UINT32_MAX && b2_fault_take(f, B2_FAULT_MATCH_FRAME_OVERLAP))
            {
                out->alloca_off[i] = out->alloca_off[prev_alloca];
                b2_fault_try(f, B2_FAULT_MATCH_FRAME_OVERLAP, 0u, i, false);
                out->alloca_off[i] = saved;
            }
            prev_alloca = i;
        }
    }
    if (out->rpo_count > 1u && b2_fault_take(f, B2_FAULT_ORDER_COUNT))
    {
        out->rpo_count -= 1u;
        b2_fault_try(f, B2_FAULT_ORDER_COUNT, 0u, out->rpo_count, false);
        out->rpo_count += 1u;
    }
    if (out->rpo_count > 1u && b2_fault_take(f, B2_FAULT_ORDER_SWAP))
    {
        const uint32_t second = out->rpo_order[1];
        out->rpo_order[1] = 0u;
        out->rpo_order[0] = second;
        out->rpo_num[0] = 1u;
        out->rpo_num[second] = 0u;
        b2_fault_try(f, B2_FAULT_ORDER_SWAP, 0u, second, false);
        out->rpo_order[0] = 0u;
        out->rpo_order[1] = second;
        out->rpo_num[0] = 0u;
        out->rpo_num[second] = 1u;
    }
    // Without a loop the layout is the order itself.
    if (out->layout != out->rpo_order && out->rpo_count > 2u && b2_fault_take(f, B2_FAULT_LAYOUT))
    {
        const uint32_t last = out->layout[out->rpo_count - 1u];
        out->layout[out->rpo_count - 1u] = out->layout[1];
        b2_fault_try(f, B2_FAULT_LAYOUT, 0u, last, false);
        out->layout[out->rpo_count - 1u] = last;
    }
}

static void b2_fault_func(B2Faults* f, B2FaultState* st, B2FaultState* walk)
{
    WfOptB2FuncOut* const out = f->out;
    for (uint32_t ri = 0u; ri < out->rpo_count; ri += 1u)
    {
        const uint32_t b = out->rpo_order[ri];
        const bool walks = !f->counting || out->wide_bytes != 0u || out->has_masks || out->prices != NULL;
        if (walks)
        {
            b2_fault_enter(f, b, st);
        }
        for (uint32_t k = 0u; k < out->bb_pmop_cnt[b]; k += 1u)
        {
            b2_fault_pmop(f, b, k, st);
            if (walks)
            {
                b2_fault_step(f, &out->pmops[out->bb_pmop_off[b] + k], &out->pcerts[out->bb_pmop_off[b] + k], st);
            }
        }
        b2_fault_edges(f, b, st, walk);
        for (uint32_t k = 0u; k < out->bb_vmop_cnt[b]; k += 1u)
        {
            b2_fault_vmop(f, b, k);
        }
    }
    b2_fault_tables(f);
    if (out->wide_bytes != 0u)
    {
        b2_fault_wide_tables(f);
    }
    if (out->wide_bytes != 0u || out->has_masks)
    {
        b2_fault_mask_tables(f);
    }
}

// Seed every class of fault across the module, first counting the sites. EVERY_CLASS asks that each class has one that a C program
// can have. With SKIPPED, a flag for each function, only the others get faults, few of the classes that C programs have, and each
// class for wide values must have one. EVERY_SITE leaves none out.
static bool b2_run_faults(const WfOptModule* mod, const WfOptSoAModule* smod, WfOptB2Work* work, WfOptIrArena* arena,
                          const uint8_t* skipped, bool every_class, bool every_site, bool quiet)
{
    B2Faults f;
    memset(&f, 0, sizeof(f));
    f.arena = arena;
    f.mod = mod;
    f.ok = true;
    B2FaultState* const st = (B2FaultState*)malloc(sizeof(B2FaultState) * 2u);
    bool ran = st != NULL;
    for (uint32_t pass = 0u; pass < 2u && ran; pass += 1u)
    {
        f.counting = pass == 0u;
        for (uint32_t c = 0u; c < B2_FAULT_COUNT; c += 1u)
        {
            const uint32_t budget = skipped != NULL && !b2_fault_is_wide(c) ? BUSTER_B2_FAULT_WIDE_BUDGET : b2_fault_rows[c].budget;
            f.tally[c].stride = every_site ? 1u : f.tally[c].sites / budget + 1u;
        }
        for (uint32_t fi = 0u; fi < mod->func_count && ran; fi += 1u)
        {
            WfOptB2FuncOut out;
            if (skipped != NULL && skipped[fi] != 0u)
            {
                continue;
            }
            memset(&out, 0, sizeof(out));
            ran = wf_b2_soa_run_func(work, &smod->funcs[fi], fi, WF_B2_K_ALL, true, &out) &&
                  b2_fault_slots(&out) <= BUSTER_B2_FAULT_SLOTS;
            if (ran)
            {
                f.fn = &mod->funcs[fi];
                f.fi = fi;
                f.out = &out;
                b2_fault_func(&f, &st[0], &st[1]);
                // Every fault has been taken back.
                ran = b2_fault_accepts(&f, WF_B2_K_ALL);
            }
            if (!ran)
            {
                fprintf(stderr, "wf_opt_b2_test: --faults could not run on fn#%u, or did not restore its output\n", fi);
            }
        }
    }
    uint64_t tried = 0u;
    uint64_t caught = 0u;
    for (uint32_t c = 0u; c < B2_FAULT_COUNT && ran; c += 1u)
    {
        const B2FaultTally* const t = &f.tally[c];
        tried += t->tried;
        caught += t->caught;
        if (!quiet && (!b2_fault_is_wide(c) || skipped != NULL))
        {
            printf("%-66s sites=%7llu tried=%5llu caught=%5llu harmless=%4llu\n", b2_fault_rows[c].name,
                   (unsigned long long)t->sites, (unsigned long long)t->tried, (unsigned long long)t->caught,
                   (unsigned long long)t->harmless);
        }
        if ((skipped != NULL ? b2_fault_is_wide(c) : every_class && !b2_fault_is_wide(c)) && t->caught == 0u)
        {
            fprintf(stderr, "wf_opt_b2_test: no fault caught for '%s'\n", b2_fault_rows[c].name);
            f.ok = false;
        }
    }
    if (ran && f.ok)
    {
        printf("[FAULTS B2] PASS: %llu of %llu seeded faults rejected, the others changed nothing\n",
               (unsigned long long)caught, (unsigned long long)tried);
    }
    free(st);
    return ran && f.ok;
}
