// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The code records (#5003): a function's code as x86-64 instruction records with its branch columns, references and
// frame (Tier0Code), which Tier 0 (tier0.c), the assembly templates (c_check_program_asm.c) and the builtins' helpers
// (c_builtin_*_helpers.c) make and the emission adapts (emitted_code.c's emitted_from_tier0), with the records'
// builders and the frame's pieces that their producers, Tier 1 and the unwind tables' frame reader (unwind_frame.c)
// share. They were Tier 0's, and stay where Tier 0's code generation goes (#3817): nothing here generates a function's
// code.
//
// tier0.c includes this file after typed_stream.c; include it after x86_64_encoder.c, lane.c, link.c, x86_semantics.c
// and calling_convention.c. Every function in it is static.
//
// Layout, in this order:
//   - The output: Tier0Home, EmittedLiteral and Tier0Code.
//   - Registers: the callee-saved ones in the prologue's order, and the SETcc forms by condition code.
//   - Records: the record sink (Tier0Writer), tier0_instruction, the probes' constants, a local branch, the immediates'
//     form and the vector payloads' loads and stores.
//   - The frame: a preserving frame's block and moves, the realignment, and the probed reservation and alignment,
//     which the frame reader makes again to compare a prologue with.

#ifndef BUSTER_CODE_RECORDS_INCLUDED
#define BUSTER_CODE_RECORDS_INCLUDED

// ---------------------------------------------------------------------------------------------------------------------
// The output

// A local's final home, in the hole block's layout: a register, or a slot relative to its frame base.
typedef struct Tier0Home Tier0Home;
struct Tier0Home
{
    int32_t displacement;
    uint8_t reg;
    uint8_t mode;
    uint8_t is_register;
    uint8_t padding;
};

// A literal of a body's code (#2744): read-only bytes its code loads rip-relative, a constant of `width` bytes (16,
// 32 or 64), its words little-endian, those past the width zero. A reference whose target is BUSTER_EMITTED_LITERAL + k
// is to the code's literal k while the body compiles on its lane, which numbers no unit symbol: the emission's merge
// gives each distinct literal of the unit an entry of its pool (.rodata.cst16, .rodata.cst32 or .rodata.cst64, aligned
// to its width) and its symbol, and renames the references to it (check_program_emit_literals). No symbol of a unit
// reaches the tag: the merge refuses a unit of as many.
typedef struct EmittedLiteral EmittedLiteral;
struct EmittedLiteral
{
    uint64_t words[8];
    uint32_t width;
};
#define BUSTER_EMITTED_LITERAL 0x80000000u

// A function's code: `count` records (prologue, body, epilogue), the branches' record indices and targets (contract 1:
// every branch a rel8 with displacement 0, indices ascending, a target the record its label marks or the count for the
// end), and a LinkReference per symbolic field, its instruction a record index. With Tier0Function.entry_records,
// `entry_records` is each of the function's `entry_count` typed entries' first record, and one more, the epilogue's:
// ascending, an entry that emits no record (a leaf fused into its consumer) at the next entry's; with branch sizing's
// offsets, where each entry's code starts in bytes, which source rows give a debugger (debug.c, #395). Without it,
// entry_records is null and entry_count 0. With Tier0Function.choice_requests, the `choice_count` requests the form
// choice took (x86_choose_forms's): each one's record before the choice (its template's form, the row's widest
// immediate), and its row, value and context; without it they are null and 0. `deferred` counts the entries left to
// tier0_emit_deferred, and `deep` those among them whose values
// went to the deep slots (tier0_select_deep). `label_records` has a record index for each of
// Tier0Function.label_entries, label_count of them in their order (0 for a function without them): the label's first
// record. The frame is the one tier0_emit_prologue made, for its unwind tables (unwind_tier0_frame, #395): the
// callee-saved registers it pushed (Tier0Frame.saved's bits, in tier0_callee_saved's order), whether it pushed rbp
// first and pointed it at the push (a frame pointer, which a function that moves rsp as it runs has, and one whose
// frame is realigned), the bytes it reserved below the pushes, the log2 of the alignment it realigned rsp to after them
// (0 for none: `and rsp, -alignment`, a frame pointer's alone) and whether it then copied rsp into r15, the realigned
// frame's base where the body moves rsp (`frame_base`, r15 among the pushes). The prologue's pushes, the frame
// pointer's mov, the reservation, the realignment and the base's mov are the code's first records, and the epilogue's
// release (an add, or with a frame pointer the lea or mov), pops and ret its last. `tail_records` has, for each of the
// function's TAIL_CALL entries in their order, `tail_count` of them (0 for a function without them), the record of its
// jump to its callee, which the epilogue's release and pops come right before (tier0_emit_teardown), as the unwind
// tables' tail calls take them. Tier 1's code in Tier 0's place (c_check_tier1.c, #177) publishes the same frame, and
// its early returns' rets as `tail_records` after their epilogues; `frame_open` when its last record isn't its last
// epilogue's ret, every return then among `tail_records` (UnwindFunction.open). Tier 0's code ends in its epilogue.
typedef struct Tier0Code Tier0Code;
struct Tier0Code
{
    X86Instruction* records;
    uint32_t count;
    uint32_t* branches;
    uint32_t* targets;
    uint32_t branch_count;
    LinkReference* references;
    uint32_t reference_count;
    EmittedLiteral* literals;
    uint32_t literal_count;
    uint32_t* entry_records;
    uint32_t entry_count;
    // Stable body homes, retained only with source metadata. A zero mode and is_register mean unavailable.
    const Tier0Home* local_homes;
    uint32_t local_count;
    X86Instruction* choice_records;
    uint16_t* choice_rows;
    int64_t* choice_values;
    uint16_t* choice_contexts;
    uint32_t choice_count;
    uint32_t* label_records;
    uint32_t label_count;
    // The asm bodies' labels (#1839, Tier0AsmBody.labels), in the bodies' order: each one's record in the code and its
    // name, as the body has it.
    uint32_t* asm_label_records;
    const uint32_t* asm_label_names;
    uint32_t asm_label_count;
    uint32_t* tail_records;
    uint32_t tail_count;
    // Two ordered instruction boundaries per AVX-512 OpenCL call that temporarily changes the CFA register.
    uint32_t* ocl_cfa_boundaries;
    uint32_t ocl_cfa_count;
    uint8_t ocl_cfa_register;
    uint32_t deferred;
    uint32_t deep;
    uint32_t frame_saved;
    uint32_t frame_size;
    bool frame_pointer;
    bool frame_swift_async;
    uint8_t frame_alignment_log2;
    bool frame_base;
    bool frame_open;
    // Whether the prologue probes (#177, Tier0Frame.probe): its reservation and realignment are then
    // tier0_emit_probed_reservation's and tier0_emit_realignment's probed records (tier0_reservation_records and
    // tier0_realignment_records count them), which the unwind tables' reader checks.
    bool frame_probe;
    // Whether the body moves rsp (Tier0Frame.moves), which decides whether a probed prologue touches a reservation
    // under a page (tier0_probes_reservation, #1450).
    bool frame_moves;
    // Whether the frame is an eh_return function's (Tier0Frame.eh_return): rdx and rax pushed after the callee-saved
    // registers, and its tail calls' teardowns those of __builtin_eh_return (tier0_emit_tail).
    bool frame_eh_return;
    uint8_t return_pop_slots;
    bool swift_error_return;
    // A preserving function's general registers (#147, Tier0Frame.preserved): pushed after the callee-saved ones in their
    // numbers' order, with a frame pointer, and popped first. Its vector registers (`frame_preserve_vectors`, a bit per
    // register, `frame_preserve_vector_bytes` each) and its mask registers (`frame_preserve_mask_bytes`, k0 to k7, or 0):
    // stored, in that order, into the preserve block (tier0_preserve_block_bytes) the prologue reserves right below the
    // pushes, before its reservation, and loaded back right before the epilogue's release (tier0_emit_preserve).
    uint32_t frame_preserved;
    uint32_t frame_preserve_vectors;
    uint8_t frame_preserve_vector_bytes;
    uint8_t frame_preserve_mask_bytes;
    // An interrupt service routine's frame (#147, Tier0Function.interrupt): its epilogue's iretq for the ret, after an add
    // of 8 to rsp over the error code where it has one, whose frame's canonical frame address is 8 bytes further up
    // (emitted_tier0_interrupt_rows).
    uint8_t frame_interrupt;
    Tier0Error error;
    uint32_t node;
};

// ---------------------------------------------------------------------------------------------------------------------
// Registers

// The callee-saved registers, in the order the prologue pushes them and homes take them. r15, a realigned frame's base
// (Tier0Frame.based), is the last (BUSTER_TIER0_SAVED_R15, Tier0Frame.saved's bit for it; tier0_initialize checks it).
#define BUSTER_TIER0_CALLEE_SAVED 6
#define BUSTER_TIER0_SAVED_R12 2
#define BUSTER_TIER0_SAVED_R13 3
#define BUSTER_TIER0_SAVED_R14 4
#define BUSTER_TIER0_SAVED_R15 5
#define BUSTER_TIER0_OCL_SAVE_BYTES 24
static const uint8_t tier0_callee_saved[BUSTER_TIER0_CALLEE_SAVED] = {
    X86_REGISTER_RBX,
    X86_REGISTER_RBP,
    X86_REGISTER_R12,
    X86_REGISTER_R13,
    X86_REGISTER_R14,
    X86_REGISTER_R15,
};

// The SETcc forms, by the condition codes the encoder's Jcc and SETcc rows number (their 4-bit tttn field).
static const uint16_t tier0_setcc[16] = {
    X86_FORM_SETO_RM8,
    X86_FORM_SETNO_RM8,
    X86_FORM_SETB_RM8,
    X86_FORM_SETAE_RM8,
    X86_FORM_SETE_RM8,
    X86_FORM_SETNE_RM8,
    X86_FORM_SETBE_RM8,
    X86_FORM_SETA_RM8,
    X86_FORM_SETS_RM8,
    X86_FORM_SETNS_RM8,
    X86_FORM_SETP_RM8,
    X86_FORM_SETNP_RM8,
    X86_FORM_SETL_RM8,
    X86_FORM_SETGE_RM8,
    X86_FORM_SETLE_RM8,
    X86_FORM_SETG_RM8,
};

// ---------------------------------------------------------------------------------------------------------------------
// Records

// Tier 0's (tier0.c): the immediates' choice requests and its frame, which a writer points at.
typedef struct Tier0Choices Tier0Choices;
typedef struct Tier0Frame Tier0Frame;

// A record sink: writes records at `records[count]` onward (when `records` isn't 0: the function's records, `count` an
// absolute index) and counts them, and adds the calls' references and a deep entry's branch and choice request
// (tier0_emit_deep's: its branch's record and target in the code's branch columns, `branch_count` of them, and its
// request in `choices`, which emission's templates add to too; counted in `choice_count` when counting).
typedef struct Tier0Writer Tier0Writer;
struct Tier0Writer
{
    X86Instruction* records;
    uint32_t count;
    LinkReference* references;
    uint32_t reference_count;
    uint32_t* branches;
    uint32_t* targets;
    uint32_t branch_count;
    Tier0Choices* choices;
    uint32_t choice_count;
    // An interrupt service routine's red zone temporaries are its frame's, from rbp at `temporaries` (Tier0Frame's),
    // where no nested interrupt's frame lands; anyone else's are below rsp.
    bool frame_temporaries;
    int32_t temporaries;
    // The code's asm label column (Tier0Code.asm_label_records), which an asm body's call record fills (#1839).
    uint32_t* asm_labels;
    const Tier0Frame* ocl_frame;
    uint32_t* ocl_cfa_boundaries;
    uint32_t ocl_cfa_count;
};

static void tier0_put(Tier0Writer* writer, X86Instruction record)
{
    if (writer->records != 0)
    {
        writer->records[writer->count] = record;
    }
    writer->count += 1;
}

static X86Instruction tier0_instruction(uint32_t form, uint8_t reg, uint8_t rm, uint8_t mode, int32_t displacement, int32_t immediate)
{
    X86Instruction record;
    memset(&record, 0, sizeof(record));
    record.form = (uint16_t)form;
    record.reg = reg;
    record.rm = rm;
    record.mode = mode;
    record.displacement = displacement;
    record.immediate = immediate;
    return record;
}

// Stack-clash protection's probes (#177, -fstack-clash-protection, Tier0Function.probe_stack): as rsp moves down, each
// page below it is touched before rsp moves past it, so that a frame or an allocation never steps over a guard page.
// They are Tier 1's (tier1_frame_emit.c's PROBE_ALLOCATE and PROBE_ALIGN, and for ALLOCA
// tier1_emit_cfg_probed_allocation's): rsp moved a page at a time, each page touched by a byte's `or` with 0, which
// never crosses a page and changes no byte, through r11, which no parameter arrives in and no prologue or allocation
// reads otherwise. A page is 4096 bytes. They move rsp rather than touch below it: kernels before Linux 4.20 refuse an
// access more than 64 KiB below rsp where the main thread's stack must grow. A few records per frame and per
// allocation: scalar, as the rest of the prologue is.
#define BUSTER_TIER0_PAGE_BYTES 4096u
// The prologue's probed reservation's records: a loop over its pages, and its remainder's subtraction and touch.
#define BUSTER_TIER0_PROBE_LOOP_RECORDS 6u
#define BUSTER_TIER0_PROBE_REMAINDER_RECORDS 2u
// A probed realignment past a page's alignment: tier1_frame_emit_probe_align's loop.
#define BUSTER_TIER0_PROBE_ALIGN_RECORDS 12u
// The largest alignment's log2 whose gap a single touch after the and covers: a page's.
#define BUSTER_TIER0_PROBE_ALIGN_TOUCH_LOG2 12u

// A branch within the code a writer writes (a probe's loop's): its record, a rel8 of displacement 0 as every branch's,
// and its column's entry, its target's record index `target`. Returns its index in the columns.
static uint32_t tier0_put_local_branch(Tier0Writer* writer, uint32_t form, uint32_t target)
{
    const uint32_t index = writer->branch_count;
    if (writer->records != 0)
    {
        writer->branches[index] = writer->count;
        writer->targets[index] = target;
    }
    writer->branch_count += 1;
    tier0_put(writer, tier0_instruction(form, 0, 0, BUSTER_X86_REGISTER_DIRECT, 0, 0));
    return index;
}

// A probe's touch of the byte at rsp: `or byte [rsp], 0`.
static X86Instruction tier0_probe_touch(void)
{
    return tier0_instruction(X86_FORM_OR_RM8_IMM8, 0, X86_REGISTER_RSP, BUSTER_X86_MEMORY_BASE, 0, 0);
}

// Of an operation's imm8 and imm32 forms, the imm8's where its immediate keeps `value` (#221's rule,
// x86_immediate_encodes), as the emitter's own records with a constant take them: the frame's reservation, its
// realignment and ALLOCA's rounding.
static uint32_t tier0_immediate_form(uint32_t imm8, uint32_t imm32, int64_t value)
{
    return x86_immediate_encodes(imm8, value) ? imm8 : imm32;
}

// The records that load a payload of `bytes` (tier0_vector_payload) from [base + displacement] into vector register
// `reg` without reading past it: its last 8 or 16 bytes broadcast across the register (vbroadcastsd, vbroadcastf32x4),
// then the bytes before them inserted over the low lanes (vinsertf128, vinsertf32x4, vinsertf64x4, AVX's or AVX-512F's
// as the register's width asks), the register's bytes past the payload copies of its last ones. Returns how many, into
// `records` (3 at most).
static uint32_t tier0_payload_load(uint8_t reg, uint32_t bytes, uint8_t base, int32_t displacement, X86Instruction* records)
{
    const bool zmm = bytes > 32;
    const int32_t last = displacement + (int32_t)(bytes == 48 ? 32 : bytes - 8);
    const uint32_t broadcast = !zmm ? X86_FORM_VBROADCASTSD_Y_XM64 : bytes == 48 ? X86_FORM_VBROADCASTF32X4_Z_M128 : X86_FORM_VBROADCASTSD_Z_XM64;
    uint32_t count = 0;
    records[count++] = tier0_instruction(broadcast, reg, base, BUSTER_X86_MEMORY_BASE, last, 0);
    if (bytes == 56)
    {
        records[count] = tier0_instruction(X86_FORM_VINSERTF32X4_Z_Z_XM128_IMM8, reg, base, BUSTER_X86_MEMORY_BASE, displacement + 32, 2);
        records[count].vvvv = reg;
        count += 1;
    }
    records[count] = tier0_instruction(zmm ? X86_FORM_VINSERTF64X4_Z_Z_YM256_IMM8 : X86_FORM_VINSERTF128_Y_Y_XM128_IMM8, reg, base, BUSTER_X86_MEMORY_BASE, displacement, 0);
    records[count].vvvv = reg;
    count += 1;
    return count;
}

// The records that store a payload of `bytes` (tier0_vector_payload) from vector register `reg` to `rm` (`mode`'s, at
// `displacement`) without writing past it: its low 16 or 32 bytes, then 16 straight from their lane (vextractf32x4),
// and the last 8 extracted into the register's low lane (vextractf128, vextractf32x4) and stored (vmovsd), which loses
// the register's value. Returns how many, into `records` (4 at most).
static uint32_t tier0_payload_store(uint8_t reg, uint32_t bytes, uint8_t rm, uint8_t mode, int32_t displacement, X86Instruction* records)
{
    const bool zmm = bytes > 32;
    uint32_t count = 0;
    records[count++] = tier0_instruction(zmm ? X86_FORM_VMOVDQU_YM256_Y : X86_FORM_VMOVDQU_XM128_X, reg, rm, mode, displacement, 0);
    if (bytes >= 48)
    {
        records[count++] = tier0_instruction(X86_FORM_VEXTRACTF32X4_XM128_Z_IMM8, reg, rm, mode, displacement + 32, 2);
    }
    if (bytes != 48)
    {
        const uint32_t lane = bytes == 24 ? 1 : bytes == 40 ? 2 : 3;
        records[count++] = tier0_instruction(zmm ? X86_FORM_VEXTRACTF32X4_XM128_Z_IMM8 : X86_FORM_VEXTRACTF128_XM128_Y_IMM8, reg, reg, BUSTER_X86_REGISTER_DIRECT, 0,
                                             (int32_t)lane);
        records[count++] = tier0_instruction(X86_FORM_VMOVSD_M64_X, reg, rm, mode, displacement + (int32_t)bytes - 8, 0);
    }
    return count;
}

// ---------------------------------------------------------------------------------------------------------------------
// The frame

// The bytes of a preserving frame's block below its pushes (#147, tier0_emit_preserve): `vector_bytes` for each of
// `vectors` (a bit per vector register), and 8 for each mask register where `mask_bytes` isn't 0.
static uint32_t tier0_preserve_block_bytes(uint32_t vectors, uint32_t vector_bytes, uint32_t mask_bytes)
{
    return (uint32_t)__builtin_popcount(vectors) * vector_bytes + (mask_bytes != 0 ? 8 * BUSTER_TIER0_PRESERVE_MASKS : 0);
}

// How many moves tier0_emit_preserve writes for a preserving function's `vectors` (a bit per vector register) and mask
// registers (`mask_bytes` each, or none): one for each, the prologue's stores and the epilogue's loads alike.
static uint32_t tier0_preserve_moves(uint32_t vectors, uint32_t mask_bytes)
{
    return (uint32_t)__builtin_popcount(vectors) + (mask_bytes != 0 ? BUSTER_TIER0_PRESERVE_MASKS : 0);
}

// The k-th move of a preserving frame's block (#147, tier0_emit_preserve), of its `vectors` (a bit per vector register)
// of `vector_bytes` each and its mask registers of `mask_bytes` each (or none), the block at `block` bytes from rbp: with
// `store` the prologue's, else the epilogue's load back. The k-th kept vector register in its numbers' order, or past
// them mask register k less their count, in its slot: the vector registers' from the block's start, then the masks', 8
// bytes each. Exactly the record the emission writes, with no decoration (an opmask's partial store or load): the frame
// reader compares each move with it whole (unwind_tier0_frame_tails), so that only these are described as saves and
// reloads.
static X86Instruction tier0_preserve_move(uint32_t vectors, uint32_t vector_bytes, uint32_t mask_bytes, int32_t block, uint32_t k, bool store)
{
    const uint32_t vector_count = (uint32_t)__builtin_popcount(vectors);
    const bool vector = k < vector_count;
    // The k-th set bit's register: the bits below it cleared.
    uint32_t remaining = vectors;
    for (uint32_t skipped = 0; vector && skipped < k; skipped += 1)
    {
        remaining &= remaining - 1;
    }
    const uint32_t vector_form = vector_bytes == 64 ? (store ? X86_FORM_VMOVDQU64_ZM512_Z : X86_FORM_VMOVDQU64_Z_ZM512) :
                                 vector_bytes == 32 ? (store ? X86_FORM_VMOVDQU_YM256_Y : X86_FORM_VMOVDQU_Y_YM256) :
                                                      (store ? X86_FORM_MOVUPS_XM_X : X86_FORM_MOVUPS_X_XM);
    const uint32_t mask_form = mask_bytes == 8 ? (store ? X86_FORM_KMOVQ_M64_K : X86_FORM_KMOVQ_K_M64) : (store ? X86_FORM_KMOVW_M16_K : X86_FORM_KMOVW_K_M16);
    const uint32_t reg = vector ? (uint32_t)__builtin_ctz(remaining) : k - vector_count;
    const int32_t slot = block + (int32_t)(vector ? k * vector_bytes : vector_count * vector_bytes + 8 * (k - vector_count));
    return tier0_instruction(vector ? vector_form : mask_form, (uint8_t)reg, X86_REGISTER_RBP, BUSTER_X86_MEMORY_BASE, slot, 0);
}

// A realigned frame's rounding of rsp down to its alignment (Tier0Frame.alignment_log2): and rsp, -alignment, imm8 to
// 128 bytes.
static X86Instruction tier0_realignment(uint32_t alignment_log2)
{
    const int64_t mask = -(int64_t)(UINT64_C(1) << alignment_log2);
    const uint32_t form = tier0_immediate_form(X86_FORM_AND_RM64_IMM8, X86_FORM_AND_RM64_IMM32, mask);
    return tier0_instruction(form, 0, X86_REGISTER_RSP, BUSTER_X86_REGISTER_DIRECT, 0, (int32_t)mask);
}

// Whether a frame's prologue probes its reservation of `size` bytes: under stack-clash protection (`probe`), one of a page
// or more; a realigned frame's whatever its size, so that its alignment's gap starts from a touched address; and the frame
// of a body that moves rsp (`moves`, Tier0Frame.moves) whatever its size: an allocation after an unprobed reservation
// under a page could otherwise take rsp past a guard page before its first touch (LLVM's constraint: a dynamic
// allocation starts from a probed rsp). A frame pointer the options keep (#1450) isn't one: a frame under a page that
// doesn't move rsp leaves less than a page untouched, and its next call's return address is the next touch. Probing it
// made -fno-omit-frame-pointer's every call a read-modify-write of [rsp]. Tier 1's frame does the same. The unwind
// tables' reader (unwind_tier0_frame_tails) asks it of the frame Tier0Code publishes.
static bool tier0_probes_reservation(bool probe, uint32_t size, uint32_t alignment_log2, bool moves)
{
    return probe && size != 0 && (size >= BUSTER_TIER0_PAGE_BYTES || alignment_log2 != 0 || moves);
}

// The records of the prologue's reservation of `size` bytes (tier0_emit_prologue's): a sub, or probed, the pages' loop
// and the remainder's subtraction and touch.
static uint32_t tier0_reservation_records(bool probe, uint32_t size, uint32_t alignment_log2, bool moves)
{
    const uint32_t pages = size & ~(BUSTER_TIER0_PAGE_BYTES - 1);
    const uint32_t probed = (pages != 0 ? BUSTER_TIER0_PROBE_LOOP_RECORDS : 0) + (size != pages ? BUSTER_TIER0_PROBE_REMAINDER_RECORDS : 0);
    return tier0_probes_reservation(probe, size, alignment_log2, moves) ? probed : size != 0 ? 1 : 0;
}

// The records of a realigned frame's rounding (tier0_emit_realignment's, but the base's mov): its and, and probed, a
// touch after it, or past a page's alignment, tier0_emit_probed_alignment's loop.
static uint32_t tier0_realignment_records(bool probe, uint32_t alignment_log2)
{
    const uint32_t probed = alignment_log2 > BUSTER_TIER0_PROBE_ALIGN_TOUCH_LOG2 ? BUSTER_TIER0_PROBE_ALIGN_RECORDS : 2;
    return alignment_log2 == 0 ? 0 : probe ? probed : 1;
}

// The prologue's probed reservation of `size` bytes (tier1_frame_emit_probe_allocate's records): r11 set to rsp less the
// pages, rsp moved a page and the page touched until it reaches r11, then the remainder's subtraction and touch.
static __attribute__((cold, noinline)) void tier0_emit_probed_reservation(uint32_t size, Tier0Writer* writer)
{
    const uint32_t pages = size & ~(BUSTER_TIER0_PAGE_BYTES - 1);
    if (pages != 0)
    {
        tier0_put(writer, tier0_instruction(X86_FORM_MOV_R64_RM64, X86_REGISTER_R11, X86_REGISTER_RSP, BUSTER_X86_REGISTER_DIRECT, 0, 0));
        tier0_put(writer, tier0_instruction(X86_FORM_SUB_RM64_IMM32, 0, X86_REGISTER_R11, BUSTER_X86_REGISTER_DIRECT, 0, (int32_t)pages));
        const uint32_t loop = writer->count;
        tier0_put(writer, tier0_instruction(X86_FORM_SUB_RM64_IMM32, 0, X86_REGISTER_RSP, BUSTER_X86_REGISTER_DIRECT, 0, (int32_t)BUSTER_TIER0_PAGE_BYTES));
        tier0_put(writer, tier0_probe_touch());
        tier0_put(writer, tier0_instruction(X86_FORM_CMP_RM64_R64, X86_REGISTER_R11, X86_REGISTER_RSP, BUSTER_X86_REGISTER_DIRECT, 0, 0));
        tier0_put_local_branch(writer, X86_FORM_JNE_REL8, loop);
    }
    if (size != pages)
    {
        tier0_put(writer, tier0_instruction(X86_FORM_SUB_RM64_IMM32, 0, X86_REGISTER_RSP, BUSTER_X86_REGISTER_DIRECT, 0, (int32_t)(size - pages)));
        tier0_put(writer, tier0_probe_touch());
    }
}

// A probed realignment past a page's alignment (tier1_frame_emit_probe_align's records): r11 the aligned rsp plus a page;
// while rsp is at or above it, rsp moved a page and touched; then rsp the aligned address, touched. It never steps past
// its target, and covers an rsp already aligned.
static __attribute__((cold, noinline)) void tier0_emit_probed_alignment(uint32_t alignment_log2, Tier0Writer* writer)
{
    const int32_t alignment = (int32_t)(UINT32_C(1) << alignment_log2);
    tier0_put(writer, tier0_instruction(X86_FORM_MOV_R64_RM64, X86_REGISTER_R11, X86_REGISTER_RSP, BUSTER_X86_REGISTER_DIRECT, 0, 0));
    tier0_put(writer, tier0_instruction(X86_FORM_AND_RM64_IMM32, 0, X86_REGISTER_R11, BUSTER_X86_REGISTER_DIRECT, 0, -alignment));
    tier0_put(writer, tier0_instruction(X86_FORM_ADD_RM64_IMM32, 0, X86_REGISTER_R11, BUSTER_X86_REGISTER_DIRECT, 0, (int32_t)BUSTER_TIER0_PAGE_BYTES));
    tier0_put(writer, tier0_instruction(X86_FORM_CMP_RM64_R64, X86_REGISTER_R11, X86_REGISTER_RSP, BUSTER_X86_REGISTER_DIRECT, 0, 0));
    const uint32_t finish = tier0_put_local_branch(writer, X86_FORM_JB_REL8, 0);
    const uint32_t loop = writer->count;
    tier0_put(writer, tier0_instruction(X86_FORM_SUB_RM64_IMM32, 0, X86_REGISTER_RSP, BUSTER_X86_REGISTER_DIRECT, 0, (int32_t)BUSTER_TIER0_PAGE_BYTES));
    tier0_put(writer, tier0_probe_touch());
    tier0_put(writer, tier0_instruction(X86_FORM_CMP_RM64_R64, X86_REGISTER_R11, X86_REGISTER_RSP, BUSTER_X86_REGISTER_DIRECT, 0, 0));
    tier0_put_local_branch(writer, X86_FORM_JAE_REL8, loop);
    if (writer->records != 0)
    {
        writer->targets[finish] = writer->count;
    }
    tier0_put(writer, tier0_instruction(X86_FORM_SUB_RM64_IMM32, 0, X86_REGISTER_R11, BUSTER_X86_REGISTER_DIRECT, 0, (int32_t)BUSTER_TIER0_PAGE_BYTES));
    tier0_put(writer, tier0_instruction(X86_FORM_MOV_R64_RM64, X86_REGISTER_RSP, X86_REGISTER_R11, BUSTER_X86_REGISTER_DIRECT, 0, 0));
    tier0_put(writer, tier0_probe_touch());
}

// A realigned frame's records after its reservation: rsp rounded down to its alignment (`alignment_log2`, Tier0Frame's),
// and with entries that move rsp (`based`) r15 set to it, its base. Probed, a touch after the and, or past a page's alignment, tier0_emit_probed_alignment's
// loop. Out of line and cold, so that the prologue of a frame that isn't realigned keeps its code.
static __attribute__((cold, noinline)) void tier0_emit_realignment(bool probe, uint32_t alignment_log2, bool based, Tier0Writer* writer)
{
    if (probe && alignment_log2 > BUSTER_TIER0_PROBE_ALIGN_TOUCH_LOG2)
    {
        tier0_emit_probed_alignment(alignment_log2, writer);
    }
    else
    {
        tier0_put(writer, tier0_realignment(alignment_log2));
        if (probe)
        {
            tier0_put(writer, tier0_probe_touch());
        }
    }
    if (based)
    {
        tier0_put(writer, tier0_instruction(X86_FORM_MOV_RM64_R64, X86_REGISTER_RSP, X86_REGISTER_R15, BUSTER_X86_REGISTER_DIRECT, 0, 0));
    }
}

#endif
