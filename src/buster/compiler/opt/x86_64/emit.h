// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Wavefront optimizing path K-Emit: from one function's allocated machine ops (WfOptB2FuncOut) to the encoder's stream
// (WfOptEncJob), one instruction an op (#5829, #5520 M2).
//
// It adds what B2 leaves open:
//   - The frame: -O0's prologue, which .eh_frame can describe, with pushes for callee_saved_mask, B2's locals and spill
//     slots under them, and the outgoing arguments at rsp.
//   - Layout: blocks in B2's reverse postorder, jumps to the next block dropped, each edge's moves in its only
//     predecessor or successor, on the branch's fall-through path or, last, in a stub after the function.
//   - The calling convention: a call's register arguments and the function's own parameters as parallel copies.
//   - The ops that are zero or several instructions.
//   - Which thread's: an op of B2's that names a thread-local object becomes the instructions that reach this thread's.
//
// Symbols in the ops are the module's, or BUSTER_WF_EMIT_SYM_CONSTS and _HELPER + k, which the caller resolves; with
// _GOTTPOFF, the entry of the global offset table that holds the module's symbol's distance from the thread pointer. A
// function it can't emit is refused with a reason, and none of its ops may be used.
#pragma once

#include <buster/compiler/opt/x86_64/enc.h>

// The function's own constants, WfOptEmitOut.consts, 16 bytes each and 16-byte aligned.
#define BUSTER_WF_EMIT_SYM_CONSTS UINT32_C(0x80000000)
#define BUSTER_WF_EMIT_SYM_HELPER UINT32_C(0x80000001)
#define BUSTER_WF_EMIT_SYM_GOTTPOFF UINT32_C(0x40000000)

enum WfOptEmitHelper
{
    WF_EMIT_FN_MEMCPY,
    WF_EMIT_FN_MEMMOVE,
    WF_EMIT_FN_MEMSET,
    WF_EMIT_FN_DIVTI3, // these four in the order of the IR's SDIV, UDIV, SREM and UREM
    WF_EMIT_FN_UDIVTI3,
    WF_EMIT_FN_MODTI3,
    WF_EMIT_FN_UMODTI3,
    WF_EMIT_FN_FLOATTISF, // these by float, double and long double
    WF_EMIT_FN_FLOATTIDF,
    WF_EMIT_FN_FLOATTIXF,
    WF_EMIT_FN_FLOATUNTISF,
    WF_EMIT_FN_FLOATUNTIDF,
    WF_EMIT_FN_FLOATUNTIXF,
    WF_EMIT_FN_FIXSFTI,
    WF_EMIT_FN_FIXDFTI,
    WF_EMIT_FN_FIXXFTI,
    WF_EMIT_FN_FIXUNSSFTI,
    WF_EMIT_FN_FIXUNSDFTI,
    WF_EMIT_FN_FIXUNSXFTI,
    WF_EMIT_FN_COUNT,
};

// A switch's jump table inside the code: entry K is the distance from the table's start to a label.
typedef struct WfOptEmitTable WfOptEmitTable;
struct WfOptEmitTable
{
    uint32_t label;
    uint32_t entry_first;
    uint32_t entry_count;
};

// Per-instruction .eh_frame transitions emitted by K-Emit (#6568): returns and temporary callee-saved borrows.
// Uses B2 physical GPR indices; opt/codegen.c maps them to target DWARF register numbers.
enum WfOptEmitEhKind
{
    WF_EMIT_EH_RET = 1,
    WF_EMIT_EH_REG_AT_RSP = 2,
    WF_EMIT_EH_REG_IN_REG = 3,
    WF_EMIT_EH_REG_RESTORE = 4,
};

#define BUSTER_WF_EMIT_EH_INLINE 8u

typedef struct WfOptEmitEh WfOptEmitEh;
struct WfOptEmitEh
{
    uint32_t op_idx;
    uint8_t kind;
    uint8_t reg;
    uint8_t src_reg;
    uint8_t pad;
};

typedef struct WfOptEmitOut WfOptEmitOut;
struct WfOptEmitOut
{
    WfOptPhysMop* ops;
    const uint32_t* block_label; // the label of the block or its indirect edge stub
    uint32_t* label_op; // label -> the op it stands before
    WfOptConst128* consts;
    WfOptEmitTable* tables;
    uint32_t* entries;  // the tables' labels
    uint32_t op_count;
    uint32_t label_count;
    uint32_t const_count;
    uint32_t table_count;
    uint32_t entry_count;
    const char* refused; // why the function can't be emitted, or NULL
    WfOptEmitEh* eh_events;
    uint32_t eh_event_count;
    bool no_end_ret;     // true when the function does not end with a trailing `leave; ret`
    WfOptEmitEh eh_inline[BUSTER_WF_EMIT_EH_INLINE];
};
