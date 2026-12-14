// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Tier 0 (#136): a function's typed stream to x86-64 instruction records, by expanding a template per entry, with
// registers from the depth of a value stack. docs/tier0.md has the design and its 9700X measurements.
//
// The input is the typed stream (#133 produces it; typed_stream.h defines it): one entry per node of a function's body
// in evaluation order, each a kind (BUSTER_TYPED_*), a machine class (BUSTER_TYPED_CLASS_*) and a 64-bit value, with
// control flow as branch and jump entries whose values are the entries they go to, and the function's locals and calls
// beside it (Tier0Function says exactly what each entry means). Expressions are in postorder, so the stream is a stack
// machine's program: a value's register is its depth on one of two value stacks, one for integers and pointers and one
// for floating values, and the depth before each entry is a prefix sum of the entries' effects on the stacks. That
// needs no liveness analysis: the registers of the depth tables (tier0_integer_depths, tier0_floating_depths) are
// caller-saved, and a call saves the depths below its arguments, which are exactly the values live across it.
//
// The output is the function's records (X86Instruction), with every branch inside it in its rel8 form and two columns
// beside them, the branches' record indices and their targets' (contract 1 of #135, which size_branches takes), and a
// LinkReference per symbolic field (link_add_code_fixups). The prologue saves the callee-saved registers the locals
// live in and reserves the frame; the epilogue, last, undoes it.
//
// Five phases, each a pass over the entries:
//   1. Fusion. A leaf (a constant or a local) that is its consumer's last operand is the entry before it, since
//      postorder puts a node's last child last; so whether a leaf becomes an operand of its consumer's instruction (an
//      immediate, a register, a memory operand) is a property of a window of entries, as the lexer's punctuators are
//      of a window of bytes. The windows: a leaf into its consumer (the entry after it); a local and a constant into a
//      compare or a multiplication (cmp m, imm and imul r, m, imm); a pointer addition into a load or a store (its
//      addressing mode); a compare into the branch after it (cmp and jcc, with no setcc); and x = x op v into op x, v.
//      An entry a jump goes to (a label) ends every window: what comes before it isn't what a jump brings.
//   2. Depths. Each entry's effect on each stack (what it pushes less what it pops, with its group's when it absorbs
//      fused entries, which then count nothing) is a table lookup; the depths are the effects' prefix sums.
//   3. Homes. The locals each get a home, a register or a frame slot: the most referenced ones the registers no entry
//      touches, which are caller-saved ones no call clobbers and the callee-saved ones (rbx, rbp, r12 to r15), the
//      rest slots. Parameters stay where they arrive when nothing touches their registers. This, not elaborate
//      allocation, is what beats clang -O0, which loads and stores every local at every use.
//   4. Templates. Each entry's template follows from its kind, class, fusion and homes, and its records' places from
//      the prefix sum of the templates' lengths.
//   5. Expansion. Each template is a fixed run of records with holes (registers from the depths, the constant, the
//      homes), filled from the entry's 32-byte hole block: copy and patch, at the level of instruction records.
// The entries the templates don't cover (calls; division and shifts by a register, at depths where their fixed
// registers hold other values) go to tier0_emit_deferred, which computes their lengths before the prefix sum and writes
// their records at the places it reserved.
//
// tier0_compile computes the fusion, depths, templates and hole blocks 64 entries at a time in AVX-512, and its
// expansion stores a template's four records at once with one byte permute. Homes, the frame and the deferred entries
// are per function or per local, not per entry. After expansion it runs the immediates' form choice (#221's
// x86_choose_forms): every record with an immediate takes the shortest form that keeps its value and the flags its
// template reads. Its scalar twin, tier0_compile_scalar, was deleted (#2972); the tests check its records against clang
// and by running them, and pin them with frozen digests.
//
// Entry points: tier0_initialize (builds the templates; requires x86_encoder_initialize and x86_semantics_initialize)
// and tier0_compile. The stream's rules, tier0_validate, are typed_stream.c's, which this file includes. Like
// x86_encode and size_branches, the compile paths are the code generator's internal functions: they take a function
// tier0_validate accepts and check nothing about it in their loops. Files that use this one include it after
// x86_64_encoder.c, lane.c, link.c, x86_semantics.c, c_types.c and calling_convention.c; every function in it is
// static.
//
// Layout, in this order:
//   - The typed stream: typed_stream.c, with its definitions (typed_stream.h: the classes, the kinds, the locals' flags,
//     Tier0Function, Tier0Error and Tier0Check), its rules (tier0_validate) and the helpers they share with this file.
//   - The output: Tier0Code and the prototypes.
//   - Registers: the depth tables, the homes' registers and the condition codes.
//   - Templates: the sources (BUSTER_TIER0_SOURCE_*), Tier0RecordSpec, the variants (BUSTER_TIER0_VARIANT_*), Tier0Template,
//     the tables (tier0_templates, tier0_slots), the builder (tier0_template_*) and tier0_initialize.
//   - Fusion and depths: Tier0Entries (the per-entry columns the front fills, tier0_vector_front), from the kinds'
//     shapes (typed_stream.c's tier0_shapes).
//   - Homes and the frame: Tier0Frame, tier0_assign_homes, tier0_layout_frame.
//   - Holes and expansion: tier0_holes_scalar, tier0_expand_scalar.
//   - The deferred entries: tier0_emit_deferred (calls, division, shifts), with its parallel moves.
//   - The rest: the prologue and the epilogue, branch columns, references, the immediates' choice, the drivers.
//   - The vector path.

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <string.h>
#include "host_isa.h"
#include "baked.h"
#include "x87_transfer.c"
// The dirty-state scan and the VEX twins (#3335), which Tier 1 shares.
#include "x86_upper_state.c"

// OS-dependent includes
#include <sys/mman.h>

// The typed stream (Tier0Function) and its rules (tier0_validate), a unit of their own (#3817).
#include "buster/compiler/typed_stream.c"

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

// Builds the templates. Returns false if one doesn't fit its slot (a broken table). Requires x86_encoder_initialize and
// x86_semantics_initialize.
static __attribute__((unused)) bool tier0_initialize(void);
// Compiles a function that tier0_validate accepts: the vector path. The records and columns come from `output`; the
// passes' columns from the thread's scratch arenas. Returns the code, or an error with nothing kept in `output`.
static __attribute__((unused)) Tier0Code tier0_compile(const Tier0Function* function, Arena* output);
// Compiles `count` functions, codes[i] the code tier0_compile gives functions[i], each pass over a batch of them before
// the next pass (#2874). A function that fails may leave what it pushed in `output`.
static __attribute__((unused)) void tier0_compile_batch(const Tier0Function* const* functions, uint32_t count, Arena* output, Tier0Code* codes);

// ---------------------------------------------------------------------------------------------------------------------
// Registers

// The depth tables: the register of the value at each depth of each stack. The caller-saved registers first, so that
// leaf code saves nothing: rax first, so that a call's result and a function's return value are at depth 0 where they
// arrive and leave, and division's dividend and quotient are rax's at depth 0; rcx next, so that a shift's count at
// depth 1 is cl. Then, for the rare expressions deeper than that, the callee-saved ones: the prologue saves those a
// function's depths reach, and a call needn't, since its callee preserves them. Contract 6 of #135 (the order) is
// decided in docs/tier0.md. XMM registers are all caller-saved: the floating stack has the 16.
#define BUSTER_TIER0_INTEGER_DEPTHS 15
#define BUSTER_TIER0_CALLER_SAVED_DEPTHS 9
#define BUSTER_TIER0_FLOATING_DEPTHS 16
static const uint8_t tier0_integer_depths[BUSTER_TIER0_INTEGER_DEPTHS] = {
    X86_REGISTER_RAX,
    X86_REGISTER_RCX,
    X86_REGISTER_RDX,
    X86_REGISTER_RSI,
    X86_REGISTER_RDI,
    X86_REGISTER_R8,
    X86_REGISTER_R9,
    X86_REGISTER_R10,
    X86_REGISTER_R11,
    X86_REGISTER_RBX,
    X86_REGISTER_R12,
    X86_REGISTER_R13,
    X86_REGISTER_R14,
    X86_REGISTER_R15,
    X86_REGISTER_RBP,
};

// The mask stack's depths in registers (#179, BUSTER_TIER0_MASK_DEPTHS): depth d's mask in k(d + 1), k1 to k7, the
// opmask registers an EVEX form may take as its write mask; k0, which none may, is the mask entries' scratch
// (BUSTER_TIER0_MASK_SCRATCH). A deeper mask lives in its frame slot (Tier0Frame.mask_area), where a call or a row that
// names its register saves one of these too.
#define BUSTER_TIER0_MASK_SCRATCH 0

static uint8_t tier0_mask_register(uint32_t depth)
{
    return (uint8_t)(depth + 1);
}

// Whether an entry of this kind is one of the stack's, which give its function a frame pointer: those that move rsp in
// the body or read it (ALLOCA, STACK_SAVE and STACK_RESTORE), and FRAME_ADDRESS, which reads the frame pointer itself
// (or, of value 1 in a landing pad, #4701, the exception object in rax: it moves nothing, and its function's pads
// already imply a frame). A function with any of them has the frame of one whose rsp moves.
static bool tier0_moves_stack(uint32_t kind)
{
    _Static_assert(BUSTER_TYPED_FRAME_ADDRESS == BUSTER_TYPED_STACK_RESTORE + 1 && BUSTER_TYPED_STACK_RESTORE == BUSTER_TYPED_ALLOCA + 2,
                   "the stack's kinds are one range");
    return kind >= BUSTER_TYPED_ALLOCA && kind <= BUSTER_TYPED_FRAME_ADDRESS;
}

// A FENCE's records: mfence for a thread fence of seq_cst, which orders the thread's stores before its later loads, as
// x86-64 doesn't; none for the others, which order nothing the processor reorders (clang's code has none for them either).
static uint32_t tier0_fence_records(uint64_t value)
{
    return value == BUSTER_TYPED_FENCE_SEQ_CST ? 1 : 0;
}

// The integer depths a function may reach: the table's, less rbp, its last, in a function with a frame pointer (one whose
// entries move rsp, `moves`, or whose frame is `realigned`), and less r15 too, the one before it, in a realigned frame
// whose entries move rsp, which r15 then addresses (Tier0Frame.based).
static int32_t tier0_integer_depth_count(bool realigned, bool moves)
{
    _Static_assert(BUSTER_TIER0_INTEGER_DEPTHS == 15, "rbp is the depth table's last register, and r15 the one before it");
    return BUSTER_TIER0_INTEGER_DEPTHS - (realigned ? 1 : 0) - (moves ? 1 : 0);
}

// Whether one of a function's asm bodies returns from it (#1839, Tier0AsmBody.leaves).
static bool tier0_asm_leaves(const Tier0Function* function)
{
    bool leaves = false;
    for (uint32_t b = 0; !leaves && b < function->asm_body_count && function->asm_bodies != 0; b += 1)
    {
        leaves = function->asm_bodies[b].leaves;
    }
    return leaves;
}

// Whether one of a function's asm bodies moves an input into rsp (#1846, Tier0AsmBody.stack).
static __attribute__((unused)) bool tier0_asm_stack(const Tier0Function* function)
{
    bool stack = false;
    for (uint32_t b = 0; !stack && b < function->asm_body_count && function->asm_bodies != 0; b += 1)
    {
        stack = function->asm_bodies[b].stack;
    }
    return stack;
}

// Whether a function keeps its callee-saved registers free of its own values: one that calls __builtin_setjmp
// (Tier0Function.returns_twice), and one with an asm body whose template returns (#1839, Tier0AsmBody.leaves).
static bool tier0_leaves_callee_saved(const Tier0Function* function)
{
    return function->returns_twice || tier0_asm_leaves(function);
}

// The integer depths a function that keeps its callee-saved registers free (tier0_leaves_callee_saved) may reach: the
// caller-saved registers' alone, whose values its calls save in the frame and reload after, a return of setjmp's second
// time included; any other function's `count`.
static int32_t tier0_returns_twice_depths(const Tier0Function* function, int32_t count)
{
    return tier0_leaves_callee_saved(function) && count > BUSTER_TIER0_CALLER_SAVED_DEPTHS ? BUSTER_TIER0_CALLER_SAVED_DEPTHS : count;
}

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

// Whether the function keeps registers for its caller past System V's callee-saved ones (Tier0Function.preserve_general).
static bool tier0_preserving(const Tier0Function* function)
{
    return function->preserve_general != 0 || function->preserve_vectors != 0 || function->preserve_mask_bytes != 0;
}

// The condition codes, as the encoder's Jcc and SETcc rows number them (their 4-bit tttn field).
#define BUSTER_TIER0_CC_B 2
#define BUSTER_TIER0_CC_AE 3
#define BUSTER_TIER0_CC_E 4
#define BUSTER_TIER0_CC_NE 5
#define BUSTER_TIER0_CC_BE 6
#define BUSTER_TIER0_CC_A 7
#define BUSTER_TIER0_CC_L 12
#define BUSTER_TIER0_CC_GE 13
#define BUSTER_TIER0_CC_LE 14
#define BUSTER_TIER0_CC_G 15
static const uint16_t tier0_jcc_rel8[16] = {
    X86_FORM_JO_REL8,
    X86_FORM_JNO_REL8,
    X86_FORM_JB_REL8,
    X86_FORM_JAE_REL8,
    X86_FORM_JE_REL8,
    X86_FORM_JNE_REL8,
    X86_FORM_JBE_REL8,
    X86_FORM_JA_REL8,
    X86_FORM_JS_REL8,
    X86_FORM_JNS_REL8,
    X86_FORM_JP_REL8,
    X86_FORM_JNP_REL8,
    X86_FORM_JL_REL8,
    X86_FORM_JGE_REL8,
    X86_FORM_JLE_REL8,
    X86_FORM_JG_REL8,
};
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
// The status flags a condition reads (BUSTER_X86_FLAG_*), which stay live from the compare to the jcc or setcc.
static const uint8_t tier0_condition_flags[16] = {
    BUSTER_X86_FLAG_OF,
    BUSTER_X86_FLAG_OF,
    BUSTER_X86_FLAG_CF,
    BUSTER_X86_FLAG_CF,
    BUSTER_X86_FLAG_ZF,
    BUSTER_X86_FLAG_ZF,
    BUSTER_X86_FLAG_CF | BUSTER_X86_FLAG_ZF,
    BUSTER_X86_FLAG_CF | BUSTER_X86_FLAG_ZF,
    BUSTER_X86_FLAG_SF,
    BUSTER_X86_FLAG_SF,
    BUSTER_X86_FLAG_PF,
    BUSTER_X86_FLAG_PF,
    BUSTER_X86_FLAG_SF | BUSTER_X86_FLAG_OF,
    BUSTER_X86_FLAG_SF | BUSTER_X86_FLAG_OF,
    BUSTER_X86_FLAG_ZF | BUSTER_X86_FLAG_SF | BUSTER_X86_FLAG_OF,
    BUSTER_X86_FLAG_ZF | BUSTER_X86_FLAG_SF | BUSTER_X86_FLAG_OF,
};

static bool tier0_class_signed(uint32_t class)
{
    return class == BUSTER_TYPED_CLASS_I8 || class == BUSTER_TYPED_CLASS_I16 || class == BUSTER_TYPED_CLASS_I32 || class == BUSTER_TYPED_CLASS_I64;
}

// ---------------------------------------------------------------------------------------------------------------------
// Aggregates in registers

// A part of an aggregate passed or returned in a register (#137): eightbyte `offset` (0 or 8) and its `bytes` (1 to 8,
// or an aggregate's only part in a vector register, its payload: abi_vector_payload_bytes), in `reg` (Tier 0's
// numbering: a general register, or BUSTER_TIER0_XMM's), or in a stack slot (BUSTER_TIER0_PART_STACK: a SPLIT location's
// other part, or the high eightbyte alone on the stack), and how it loads from the aggregate's bytes without reading past
// them (`load`):
//   - EXACT: one load of its width, a general register's 1, 2, 4 or 8 bytes (zero-extended) or an XMM one's 4, 8 or 16
//     (and a YMM or ZMM register's 32 or 64), or a payload that no register is as wide as, in pieces (#2113,
//     tier0_vector_payload);
//   - OVERLAP: a general register's high part of 3, 5, 6 or 7 bytes, as the 8 bytes that end where it ends, shifted
//     right past the ones before it;
//   - TEMPORARY: the rest (a general register's only part of 3, 5, 6 or 7 bytes, an XMM register's of 1, 2, 3, 5, 6 or
//     7, which only halves make), through an 8-byte temporary in the red zone that its bytes are copied into first.
// A store from a register (a parameter's arrival, a call's result) writes the register's width, 8 bytes or 16, which an
// object's frame space, its size rounded up to 8, has room for, or a vector register's payload, in pieces past what a
// register is as wide as.
#define BUSTER_TIER0_PART_EXACT 0
#define BUSTER_TIER0_PART_OVERLAP 1
#define BUSTER_TIER0_PART_TEMPORARY 2
#define BUSTER_TIER0_PART_STACK 0xff
// The red zone's temporaries, 8 bytes each below rsp: a call's argument setup writes and reads them before the call
// instruction's push, and the epilogue's result loads before it returns. A call has at most 14 (a part per argument
// register), so the red zone's 128 bytes hold them.
#define BUSTER_TIER0_TEMPORARIES 16

typedef struct Tier0Part Tier0Part;
struct Tier0Part
{
    uint16_t offset;
    uint8_t reg;
    uint8_t bytes;
    uint8_t load;
    uint8_t stack;
};

// The registers the function's result returns in, in Tier 0's register set: rax for one through a hidden pointer, whose
// address it returns there, and each register part's but an x87 register's.
static uint32_t tier0_result_set(const Tier0Function* function)
{
    const AbiReturn result = function->result;
    uint32_t set = result.kind == BUSTER_ABI_RESULT_MEMORY ? 1u << X86_REGISTER_RAX : 0;
    for (uint32_t k = 0; result.kind == BUSTER_ABI_RESULT_REGISTERS && k < BUSTER_ABI_RESULT_PARTS; k += 1)
    {
        const uint8_t reg = result.registers[k];
        // BUSTER_ABI_REGISTER_NONE has the x87 bit too.
        set |= (reg & BUSTER_ABI_REGISTER_X87) == 0 ? 1u << tier0_abi_register(reg) : 0;
    }
    return set;
}

// The general registers a preserving function pushes for its caller (Tier0Function.preserve_general): all but its result's.
static uint32_t tier0_preserved_general(const Tier0Function* function)
{
    return function->preserve_general != 0 ? function->preserve_general & ~tier0_result_set(function) : 0;
}

// The vector registers a preserving function stores for its caller (Tier0Function.preserve_vectors), a bit per register
// (0 to 31): all but its result's.
static uint32_t tier0_preserved_vectors(const Tier0Function* function)
{
    const uint32_t vectors = function->preserve_vectors;
    return vectors != 0 ? vectors & ~(tier0_result_set(function) >> BUSTER_TIER0_XMM(0)) : 0;
}

// The bytes of a preserving frame's block below its pushes (#147, tier0_emit_preserve): `vector_bytes` for each of
// `vectors` (a bit per vector register), and 8 for each mask register where `mask_bytes` isn't 0.
static uint32_t tier0_preserve_block_bytes(uint32_t vectors, uint32_t vector_bytes, uint32_t mask_bytes)
{
    return (uint32_t)__builtin_popcount(vectors) * vector_bytes + (mask_bytes != 0 ? 8 * BUSTER_TIER0_PRESERVE_MASKS : 0);
}

// The parts of an aggregate of `size` bytes in two registers (a location's, or a result's first two), registers[k]
// holding eightbyte k, or with `high` the only part, eightbyte 1, and with `low` the only part, eightbyte 0;
// BUSTER_ABI_REGISTER_NONE is no part, or with `split` (a SPLIT location, or a STACK one of the high or the low eightbyte
// alone) the part in the stack slot. Returns how many, into `parts`.
static uint32_t tier0_parts_of(const uint8_t* registers, bool high, bool low, bool split, uint32_t size, Tier0Part* parts)
{
    uint32_t count = 0;
    for (uint32_t k = 0; k < (high || low ? 1u : 2u); k += 1)
    {
        const uint8_t reg = registers[k];
        if (reg != BUSTER_ABI_REGISTER_NONE || split)
        {
            const uint32_t offset = high ? 8 : 8 * k;
            const bool xmm = reg != BUSTER_ABI_REGISTER_NONE && (reg & BUSTER_ABI_REGISTER_VECTOR) != 0;
            const bool only = !split && registers[1 - k] == BUSTER_ABI_REGISTER_NONE;
            const uint32_t left = size > offset ? size - offset : 0;
            // A vector register alone holds its payload (#2113): the aggregate's 16, 32 or 64 bytes, or a record's <size /
            // 8 x double>, its first 16 bytes from 17 to 23 and past them its size rounded down to 8.
            const uint32_t whole = abi_vector_payload_bytes(size);
            const uint32_t bytes = xmm && only && !high && size >= 16 ? whole : left < 8 ? left : 8;
            const bool exact = xmm ? bytes == 4 || bytes == 8 || bytes >= 16 : bytes == 1 || bytes == 2 || bytes == 4 || bytes == 8;
            parts[count] = (Tier0Part){
                .reg = reg != BUSTER_ABI_REGISTER_NONE ? tier0_abi_register(reg) : BUSTER_TIER0_PART_STACK,
                .offset = (uint8_t)offset,
                .bytes = (uint8_t)bytes,
                .load = reg == BUSTER_ABI_REGISTER_NONE || exact ? BUSTER_TIER0_PART_EXACT : !xmm && offset >= 8 ? BUSTER_TIER0_PART_OVERLAP : BUSTER_TIER0_PART_TEMPORARY,
            };
            count += 1;
        }
    }
    return count;
}

// The bytes a copy of an aggregate of `size` bytes on the stack whole at `location` moves: its size, or at a PAYLOAD
// location its vector payload alone (#2113, a record's <size / 8 x double> that LLVM put on the stack), or at a FIRST one
// its first 16 bytes (tier0_location_size).
static uint32_t tier0_whole_bytes(AbiLocation location, uint32_t size)
{
    size = tier0_location_size(location, size);
    return (abi_location_flags(location) & BUSTER_ABI_FLAG_PAYLOAD) != 0 ? abi_vector_payload_bytes(size) :
           tier0_argument_slot(location) == 4 && size > 4 ? 4 : size;
}

// Two four-byte Swift components occupy separate machine locations. Their stack slots are eight
// bytes apart when both spill, while their C object offsets stay zero and four.
static void tier0_swift_pair_parts(const uint8_t* registers, bool stacked, Tier0Part* parts)
{
    for (uint32_t k = 0; k < 2; k += 1)
    {
        const uint8_t reg = stacked ? BUSTER_ABI_REGISTER_NONE : registers[k];
        parts[k] = (Tier0Part){
            .reg = reg != BUSTER_ABI_REGISTER_NONE ? tier0_abi_register(reg) : BUSTER_TIER0_PART_STACK,
            .offset = (uint8_t)(4 * k),
            .bytes = 4,
            .stack = stacked ? (uint8_t)(BUSTER_ABI_SLOT_BYTES * k) : 0,
            .load = BUSTER_TIER0_PART_EXACT,
        };
    }
}

// The parts of an aggregate argument or parameter of `size` bytes at `location` (none on the stack whole or ignored).
static uint32_t tier0_location_parts(AbiLocation location, uint32_t size, Tier0Part* parts)
{
    if (abi_swift_direct_location(location))
    {
        const uint32_t count = abi_swift_components_valid(location, size) ? abi_swift_part_count(location) : 0;
        for (uint32_t k = 0; k < count; k += 1)
        {
            const uint8_t reg = abi_swift_component_register(location, k);
            parts[k] = (Tier0Part){ .reg = reg != BUSTER_ABI_REGISTER_NONE ? tier0_abi_register(reg) : BUSTER_TIER0_PART_STACK,
                .offset = abi_swift_part_offset(location, k), .bytes = abi_swift_part_bytes(location, k), .load = BUSTER_TIER0_PART_EXACT,
                .stack = reg != BUSTER_ABI_REGISTER_NONE ? 0 : (uint8_t)(abi_swift_stack_position(location, k) - location.stack_offset) };
        }
        return count;
    }
    size = tier0_location_size(location, size);
    const uint8_t flags = abi_location_flags(location);
    if (flags == BUSTER_ABI_FLAG_SWIFT_PAIR)
    {
        tier0_swift_pair_parts(location.registers, location.kind == BUSTER_ABI_LOCATION_STACK_PARTS, parts);
        return 2;
    }
    if (location.kind == BUSTER_ABI_LOCATION_STACK_PARTS)
    {
        parts[0] = (Tier0Part){ .reg = BUSTER_TIER0_PART_STACK, .bytes = (flags & BUSTER_ABI_FLAG_LOW) != 0 ? 4 : 8 };
        parts[1] = (Tier0Part){ .reg = BUSTER_TIER0_PART_STACK, .offset = 8, .bytes = (flags & BUSTER_ABI_FLAG_HIGH) != 0 ? 4 : 8,
                                .stack = location.registers[0] };
        return 2;
    }
    const bool high = (flags & BUSTER_ABI_FLAG_HIGH) != 0;
    const bool low = location.kind == BUSTER_ABI_LOCATION_STACK && (flags & BUSTER_ABI_FLAG_LOW) != 0;
    const bool registers = location.kind == BUSTER_ABI_LOCATION_REGISTERS || location.kind == BUSTER_ABI_LOCATION_SPLIT;
    const bool slot = location.kind == BUSTER_ABI_LOCATION_STACK && (high || low);
    const uint32_t count = registers || slot ? tier0_parts_of(location.registers, high, low, location.kind != BUSTER_ABI_LOCATION_REGISTERS, size, parts) : 0;
    if (tier0_argument_slot(location) == 4)
    {
        for (uint32_t k = 0; k < count; k += 1)
        {
            if (parts[k].reg == BUSTER_TIER0_PART_STACK)
            {
                parts[k].bytes = parts[k].bytes < 4 ? parts[k].bytes : 4;
            }
        }
    }
    return count;
}

// Whether parameter `p` keeps its incoming stack bytes as its home: a value on the stack, or an aggregate on the stack
// whole at a multiple of its alignment, to 16 (the incoming area starts at a multiple of 16). The prologue copies the
// others' slots into their objects: the high eightbyte alone, two eightbytes that LLVM put in slots of 8 bytes each when
// it had no register left for them, whatever the aggregate's alignment, and an object aligned past 16, whose caller
// aligns its slot only as far as its type's own alignment goes (an aligned typedef passes as its base: AbiCall's
// stack_alignment_log2), into the realigned frame.
static bool tier0_parameter_in_place(const Tier0Function* function, uint32_t p)
{
    const AbiLocation location = function->parameters[p];
    const uint32_t alignment_log2 = tier0_is_object(function, p) ? function->local_alignments[p] : 0;
    const bool aligned = alignment_log2 <= BUSTER_TIER0_FRAME_ALIGNMENT_LOG2 && location.stack_offset % (1u << alignment_log2) == 0;
    // A PAYLOAD slot (#2113) holds the payload alone, which may end before the object's size: its bytes are copied.
    // So does a FIRST one (#1844), of the object's first 16 bytes alone.
    const bool payload = (abi_location_flags(location) & (BUSTER_ABI_FLAG_PAYLOAD | BUSTER_ABI_FLAG_FIRST)) != 0 ||
                         (location.flags & BUSTER_ABI_FLAG_PREFIX) != 0 ||
                         (tier0_argument_slot(location) == 4 && tier0_is_object(function, p) && function->local_sizes[p] > 4);
    return tier0_is_object(function, p) ? tier0_aggregate_whole(location) && aligned && !payload : location.kind == BUSTER_ABI_LOCATION_STACK;
}

// Whether a result's elements are three doubles, the third in st0 (tier0_element_parts), which an fld and an fstp of
// its 8 bytes move.
static bool tier0_element_x87(AbiReturn result)
{
    return tier0_element_parts(result, 32) != 0 && result.registers[2] == BUSTER_ABI_REGISTER_X87;
}

// The parts of an aggregate result of `size` bytes returned in registers (none otherwise): three elements' general or
// vector registers (tier0_element_parts, but st0's, which tier0_element_x87 takes), a split vector's whole registers
// (tier0_vector_result_parts), or as eightbytes.
static uint32_t tier0_result_parts(AbiReturn result, uint32_t size, Tier0Part* parts)
{
    if (abi_swift_direct_result(result))
    {
        const uint32_t count = abi_swift_result_components(result);
        uint32_t placed = 0;
        for (uint32_t k = 0; k < count; k += 1)
        {
            if (abi_x87_register(result.registers[k]))
            {
                continue;
            }
            parts[placed++] = (Tier0Part){ .reg = tier0_abi_register(result.registers[k]), .offset = abi_swift_result_offset(result, k),
                                     .bytes = abi_swift_result_width(result, k), .load = BUSTER_TIER0_PART_EXACT };
        }
        return placed;
    }
    if (result.flags == BUSTER_ABI_FLAG_SWIFT_PAIR)
    {
        tier0_swift_pair_parts(result.registers, false, parts);
        return 2;
    }
    const uint32_t elements = tier0_element_parts(result, size) != 0 ? (tier0_element_x87(result) ? 2u : 3u) : 0u;
    for (uint32_t k = 0; k < elements; k += 1)
    {
        parts[k] = (Tier0Part){
            .reg = tier0_abi_register(result.registers[k]),
            .offset = (uint8_t)(8 * k),
            .bytes = 8,
            .load = BUSTER_TIER0_PART_EXACT,
        };
    }
    const uint32_t split = elements == 0 ? tier0_vector_result_parts(result) : 0;
    for (uint32_t k = 0; k < split; k += 1)
    {
        parts[k] = (Tier0Part){
            .reg = tier0_abi_register(result.registers[k]),
            .offset = (uint8_t)(k * result.part_bytes),
            .bytes = result.part_bytes,
            .load = BUSTER_TIER0_PART_EXACT,
        };
    }
    const bool eightbytes = elements == 0 && split == 0 && result.kind == BUSTER_ABI_RESULT_REGISTERS;
    return eightbytes ? tier0_parts_of(result.registers, (result.flags & BUSTER_ABI_FLAG_HIGH) != 0, false, false, size, parts) : elements != 0 ? elements : split;
}

// Whether one of `parts` is a vector register's part wider than its xmm register (#3335): a whole ymm's or zmm's, whose
// bits above 127 a vzeroupper would zero.
static bool tier0_parts_wide(const Tier0Part* parts, uint32_t count)
{
    bool wide = false;
    for (uint32_t k = 0; k < count; k += 1)
    {
        wide = wide || (parts[k].reg >= BUSTER_TIER0_XMM(0) && parts[k].reg < BUSTER_TIER0_XMM(32) && parts[k].bytes > 16);
    }
    return wide;
}

// Whether call `call` passes an argument wider than 16 bytes in a vector register (#3335): an aggregate's (a vector's)
// whole ymm or zmm part, live in its register at the call, which no vzeroupper may then precede.
static bool tier0_call_wide(const Tier0Function* function, uint32_t call)
{
    const uint32_t first = function->call_first[call];
    bool wide = false;
    for (uint32_t a = 0; function->argument_sizes != 0 && a < function->call_argument_counts[call]; a += 1)
    {
        const uint32_t size = function->argument_sizes[first + a];
        Tier0Part parts[BUSTER_ABI_SWIFT_MAX_PARTS];
        const uint32_t count = size != 0 ? tier0_location_parts(function->argument_locations[first + a], size, parts) : 0;
        wide = wide || tier0_parts_wide(parts, count);
    }
    return wide;
}

// Whether a parameter arrives wider than 16 bytes in a vector register (#3335): its musttail calls, whose arguments are its
// own parameters' (tier0_tail_call_valid), pass it so, and no vzeroupper may precede their jumps.
static bool tier0_parameters_wide(const Tier0Function* function)
{
    bool wide = false;
    for (uint32_t p = 0; function->local_sizes != 0 && p < function->parameter_count; p += 1)
    {
        Tier0Part parts[BUSTER_ABI_SWIFT_MAX_PARTS];
        const uint32_t count = function->local_sizes[p] != 0 ? tier0_location_parts(function->parameters[p], function->local_sizes[p], parts) : 0;
        wide = wide || tier0_parts_wide(parts, count);
    }
    return wide;
}

// Whether the function returns a part wider than 16 bytes in a vector register (#3335): a vector's whole ymm or zmm
// register, live at its ret, which no vzeroupper may then precede.
static bool tier0_result_wide(const Tier0Function* function)
{
    Tier0Part parts[BUSTER_ABI_RESULT_PARTS];
    const uint32_t count = function->result_size != 0 ? tier0_result_parts(function->result, function->result_size, parts) : 0;
    return tier0_parts_wide(parts, count);
}

// The bytes each register of an aggregate result in registers stores whole (tier0_store_part's): a vector register's
// part's 16, 32 or 64 or its payload (#2113), or an eightbyte's 8.
static uint32_t tier0_result_part_bytes(AbiReturn result, uint32_t k)
{
    return abi_swift_direct_result(result) ? abi_swift_result_width(result, k) : result.flags == BUSTER_ABI_FLAG_SWIFT_PAIR || result.part_bytes >= 16 ? result.part_bytes : 8;
}

// The AVX-512 OpenCL convention keeps rbx and r14. Leave r14 available for a Swift async context argument.
static uint8_t tier0_ocl_cfa_register(const Tier0Function* function)
{
    return (function->context_call_registers & (1u << X86_REGISTER_R14)) != 0 ? X86_REGISTER_RBX : X86_REGISTER_R14;
}

// ---------------------------------------------------------------------------------------------------------------------
// Templates

// The hole block: the 32 bytes of an entry that its template's holes take, in this order.
//   - K, the constant (8 bytes): a fused constant's value, an element's size, or their product.
//   - A, the home of the fused local (8 bytes): its displacement (4), register (1) and addressing mode (1).
//   - B, the home of the entry's own local, likewise.
//   - The registers of the depths around the entry: the integer stack's at its depth less 2, less 1 and at it (R2, R1,
//     R0), and the floating stack's (X2, X1, X0). An operand pushed last is at depth less 1; depth itself is free.
#define BUSTER_TIER0_HOLE_BYTES 32
#define BUSTER_TIER0_HOLE_K 0
#define BUSTER_TIER0_HOLE_A 8
#define BUSTER_TIER0_HOLE_B 16
#define BUSTER_TIER0_HOLE_DISPLACEMENT 0
#define BUSTER_TIER0_HOLE_REGISTER 4
#define BUSTER_TIER0_HOLE_MODE 5
#define BUSTER_TIER0_HOLE_REGISTERS 24

// Where a register field comes from: a depth's register (R2 ... X0, in the hole block's order), a home's register (A or
// B, for a template that knows the home is a register), or a fixed register (FIXED plus its number).
#define BUSTER_TIER0_SOURCE_NONE 0
#define BUSTER_TIER0_SOURCE_R2 1
#define BUSTER_TIER0_SOURCE_R1 2
#define BUSTER_TIER0_SOURCE_R0 3
#define BUSTER_TIER0_SOURCE_X2 4
#define BUSTER_TIER0_SOURCE_X1 5
#define BUSTER_TIER0_SOURCE_X0 6
#define BUSTER_TIER0_SOURCE_A 7
#define BUSTER_TIER0_SOURCE_B 8
#define BUSTER_TIER0_SOURCE_FIXED 0x10
#define BUSTER_TIER0_FIXED(r) (BUSTER_TIER0_SOURCE_FIXED | (r))

// What the rm operand is: none; a register (from `rm`, a source); a home (A or B: a register, or [rsp + disp]); memory at
// a register (`rm`), at a register plus K, or at a register plus another (`index`) times 2^`scale`; RIP-relative, a
// symbolic displacement (the entry's SymbolId, through a fixup); or an absolute 32-bit address, the spec's displacement
// (a thread-local's offset through a fixup, or fs:[0]).
#define BUSTER_TIER0_RM_NONE 0
#define BUSTER_TIER0_RM_REGISTER 1
#define BUSTER_TIER0_RM_HOME_A 2
#define BUSTER_TIER0_RM_HOME_B 3
#define BUSTER_TIER0_RM_BASE 4
#define BUSTER_TIER0_RM_BASE_K 5
#define BUSTER_TIER0_RM_BASE_INDEX 6
#define BUSTER_TIER0_RM_RIP 7
#define BUSTER_TIER0_RM_ABSOLUTE 8

// What the immediate is: none, the spec's own (with its displacement for a 64-bit one), or K's low 32 bits.
#define BUSTER_TIER0_IMMEDIATE_NONE 0
#define BUSTER_TIER0_IMMEDIATE_STATIC 1
#define BUSTER_TIER0_IMMEDIATE_K 2

// A record's role besides its fields: a branch to the entry's target (its value) or to the function's end (a return's
// jump to the epilogue); a symbolic field (the entry's SymbolId through a fixup of `fixup_kind`, PC32 when 0, in the
// field `fixup_field`); an immediate whose form the choice pass makes the shortest that keeps it (with `live`, the status
// flags the template reads after the record).
#define BUSTER_TIER0_RECORD_BRANCH 0x01
#define BUSTER_TIER0_RECORD_END 0x02
#define BUSTER_TIER0_RECORD_FIXUP 0x04
#define BUSTER_TIER0_RECORD_CHOICE 0x08

typedef struct Tier0RecordSpec Tier0RecordSpec;
struct Tier0RecordSpec
{
    uint16_t form;
    uint8_t reg;
    uint8_t rm_kind;
    uint8_t rm;
    uint8_t index;
    uint8_t scale;
    uint8_t immediate_kind;
    int32_t immediate;
    int32_t displacement;
    uint8_t flags;
    uint8_t live;
    // A CHOICE record's row (x86_choice_row of its form's operation and width), which tier0_end fills in.
    uint16_t row;
    // A FIXUP record's BUSTER_LINK_FIXUP_* (0 for PC32) and X86FixupField.
    uint8_t fixup_kind;
    uint8_t fixup_field;
};

// The variants: which operands an entry absorbs, and how. The key of a template is (kind, class, variant), where for a
// branch that absorbs a compare the kind and class are the compare's (and its operands' class), for x = x op v the
// operation's, and for CONVERT the variant is the source class (plus BUSTER_TIER0_VARIANT_CONVERT_HOME from a home).
//   - PLAIN: every operand on the stack. CONST: the last operand is a constant (K). HOME: the last is a local (A).
//     HOME_CONST: the first operand is a local (A) and the last a constant (K). HOME_HOME (a compare's): both operands
//     are locals (the first B, the last A). For a floating constant, CONST is its zero (xorps).
//   - INDEX(s): a load's address (or a pointer addition's lea) is [R2 + R1 * 2^s]; OFFSET: [R1 + K].
//   - BRANCH_FALSE and BRANCH_TRUE, plus the compare's PLAIN to HOME_HOME: a branch with its compare.
//   - FLAGS, plus the compare's PLAIN to HOME_HOME: a compare whose value only a branch reads, behind tests of it
//     against zero (the compare, CONST 0, NE or EQ, once or twice, and the branch: how the lowering writes a condition,
//     a negated one, or a macro's `!= 0` before it, #2877). The compare's record alone: the flags are its value.
//   - JUMP_FALSE and JUMP_TRUE: that branch, keyed by its compare's kind and class, with the tests between: the jump
//     alone, where the compare doesn't hold or where it does.
//   - RMW_CONST and RMW_HOME: x = x op v as op x, v (SET_LOCAL's).
//   - INDEX_CONST(s), INDEX_HOME(s), OFFSET_HOME: a store's address [R2 + R1 * 2^s] (or [R1 + K]) and its value a
//     constant (K) or a local (A).
//   - LAST: a return that is the function's last entry, without the jump to the epilogue.
//   - ATOMIC: a seq_cst STORE or SET, memory xchg with its operands on the stack and the old value discarded.
//   - WIDE_SCALE: a pointer addition whose element size is past imul's sign-extended imm32, materialized in R0.
#define BUSTER_TIER0_VARIANT_PLAIN 0
#define BUSTER_TIER0_VARIANT_CONST 1
#define BUSTER_TIER0_VARIANT_HOME 2
#define BUSTER_TIER0_VARIANT_HOME_CONST 3
// A compare's alone, so it shares its number with a load's INDEX(0).
#define BUSTER_TIER0_VARIANT_HOME_HOME 4
#define BUSTER_TIER0_VARIANT_INDEX(s) (4 + (s))
#define BUSTER_TIER0_VARIANT_OFFSET 8
#define BUSTER_TIER0_VARIANT_BRANCH_FALSE 9
#define BUSTER_TIER0_VARIANT_BRANCH_TRUE 14
#define BUSTER_TIER0_VARIANT_RMW_CONST 19
#define BUSTER_TIER0_VARIANT_RMW_HOME 20
#define BUSTER_TIER0_VARIANT_INDEX_CONST(s) (21 + (s))
#define BUSTER_TIER0_VARIANT_INDEX_HOME(s) (25 + (s))
#define BUSTER_TIER0_VARIANT_OFFSET_HOME 29
#define BUSTER_TIER0_VARIANT_LAST 30
// STORE and SET share RETURN's otherwise unused variant number.
#define BUSTER_TIER0_VARIANT_ATOMIC 30
#define BUSTER_TIER0_VARIANT_WIDE_SCALE 31
// A VECTOR LOAD, unary X86 row and SET sharing the row's register (#2815).
#define BUSTER_TIER0_VARIANT_VECTOR_REGISTER 31
#define BUSTER_TIER0_VARIANT_CONVERT_HOME 16
// CONVERT to U32/U64 from F32/F64 on an AVX-512F target, source class less F32 plus the base. These slots otherwise
// name homes of memory classes, vectors and masks, which never fuse (tier0_vector_convert_home).
#define BUSTER_TIER0_VARIANT_UNSIGNED_FLOAT 28
#define BUSTER_TIER0_VARIANT_UNSIGNED_FLOAT_HOME 30
// A compare's alone, so they share their numbers with a store's INDEX_CONST to OFFSET_HOME.
#define BUSTER_TIER0_VARIANT_FLAGS 21
#define BUSTER_TIER0_VARIANT_JUMP_FALSE 26
#define BUSTER_TIER0_VARIANT_JUMP_TRUE 27
// The furthest an absorbed entry is from the entry that takes it at last: the constant of the first of two tests that a
// branch takes, one before the test and three more before the branch.
#define BUSTER_TIER0_ABSORB_REACH 4
#define BUSTER_TIER0_VARIANTS 32

// A template: up to four records, as specifications (for the deep entries' expansion and the passes after expansion)
// and compiled (for the vector expansion: the records' static bytes, each byte's hole in the hole block, and which
// bytes take their hole). Its holes: K is the value of entry `k_offset` back (BUSTER_TIER0_NO_OFFSET: none), times the
// value of entry `k_scale` back when there is one (a pointer addition's element size); A is the home of the local entry
// `a_offset` back reads, and B the home of entry `b_offset` back's (without one, the entry's own local's).
// `required_depth` is the integer depth its fixed registers need (BUSTER_TIER0_ANY_DEPTH: any); at another, the entry
// goes to tier0_emit_deferred. `reach` is how far above the entry's depth its registers go on each stack (3 for R0 or
// X0, 2 for R1, 1 for R2, 0 for none), and `clobbers` the fixed registers it writes.
#define BUSTER_TIER0_TEMPLATE_RECORDS 4
#define BUSTER_TIER0_NO_OFFSET 0xff
#define BUSTER_TIER0_ANY_DEPTH 0xff
typedef struct Tier0Template Tier0Template;
struct Tier0Template
{
    _Alignas(64) uint8_t bytes[64];
    uint8_t holes[64];
    uint64_t mask;
    Tier0RecordSpec specs[BUSTER_TIER0_TEMPLATE_RECORDS];
    uint8_t length;
    uint8_t k_offset;
    uint8_t k_scale;
    uint8_t a_offset;
    uint8_t b_offset;
    uint8_t required_depth;
    uint8_t integer_reach;
    uint8_t floating_reach;
    uint32_t clobbers;
};

// The template table and the slots that find a key's template: slot_bases[kind * 16 + class] is the first of the key's
// 32 slots (one per variant), or the unsupported block's. A slot holds a template's index, with HOME_DEPENDENT when four
// templates follow for its homes (A and B each a register or memory: the index plus A's bit plus twice B's), or
// DEFERRED (tier0_emit_deferred's), or UNSUPPORTED.
#define BUSTER_TIER0_TEMPLATE_CAPACITY 2304
#define BUSTER_TIER0_SLOT_CAPACITY (512 * BUSTER_TIER0_VARIANTS)
#define BUSTER_TIER0_SLOT_UNSUPPORTED 0xffff
#define BUSTER_TIER0_SLOT_DEFERRED 0xfffe
#define BUSTER_TIER0_SLOT_HOME_DEPENDENT 0x8000
#define BUSTER_TIER0_SLOT_TEMPLATE 0x7fff
// An entry's template column: a template's index, or an absorbed entry's (no records) or a deferred one's.
#define BUSTER_TIER0_ENTRY_ABSORBED 0xffff
#define BUSTER_TIER0_ENTRY_DEFERRED 0xfffe

static BUSTER_BAKED_UNIT Tier0Template tier0_templates[BUSTER_TIER0_TEMPLATE_CAPACITY];
static BUSTER_BAKED_UNIT uint32_t tier0_template_count;

// What the passes after selection read of a template, in 32 bytes (the templates themselves are 270): its length, its
// branch record (0xff: none) and whether it goes to the function's end, its symbolic record (0xff: none) with its fixup's
// kind and field, its choice record (0xff: none) with its row, live flags and immediate, its holes' offsets, its required
// depth, its slot's reach (the most of a home-dependent slot's cases', for the frame's touches, read before the homes are
// known) and its fixed clobbers. Every template has at most one record of each role (tier0_end checks).
typedef struct Tier0TemplateInfo Tier0TemplateInfo;
struct Tier0TemplateInfo
{
    uint8_t length;
    uint8_t branch;
    uint8_t end;
    uint8_t fixup;
    uint8_t choice;
    uint8_t choice_live;
    uint16_t choice_row;
    uint8_t k_offset;
    uint8_t k_scale;
    uint8_t a_offset;
    uint8_t b_offset;
    uint8_t required_depth;
    uint8_t integer_reach;
    uint8_t floating_reach;
    uint8_t choice_static;
    // B is the entry's own local's home (LOCAL, LOCAL_ADDRESS, STORE_LOCAL and SET_LOCAL's templates, x = x op v's).
    uint8_t b_own;
    // The symbolic record's BUSTER_LINK_FIXUP_* and X86FixupField.
    uint8_t fixup_kind;
    uint8_t fixup_field;
    // How far below the entry's depth its registers read on each stack (2 for R2, 1 for R1, 0 for neither; the floating
    // stack's from bit 2), the most of a home-dependent slot's cases', as its reach: a deep entry's window
    // (tier0_select_deep).
    uint8_t window;
    int32_t choice_immediate;
    uint32_t clobbers;
    // Which bytes of the compiled records take their hole (tier0_compiled).
    uint64_t mask;
};
_Static_assert(sizeof(Tier0TemplateInfo) == 40, "a template's summary");

static BUSTER_BAKED_UNIT Tier0TemplateInfo tier0_template_infos[BUSTER_TIER0_TEMPLATE_CAPACITY];

// Each template's four records compiled into one cache line, for the vector expansion: a byte the template fixes is
// that byte, and a hole's is its index in the hole block (below 32), which vpermb reads from its low bits; the
// summary's mask says which are holes, so that one load gives vpermb its indices and the blend its static bytes.
typedef struct Tier0Compiled Tier0Compiled;
struct Tier0Compiled
{
    _Alignas(64) uint8_t bytes[64];
};

static BUSTER_BAKED_UNIT Tier0Compiled tier0_compiled[BUSTER_TIER0_TEMPLATE_CAPACITY];

// The vector path's per-entry word: everything the passes after fusion read of an entry's template, in 64 bits, so that
// selection gathers it, 8 entries at a time, and measuring and emission read it from the entries' column rather than a
// template's summary. A template's word is tier0_template_words'; a slot's (tier0_slot_words, by kind << 9 | class << 5
// | variant) is its first template's, and a home-dependent slot's says so, and whether its four cases' words differ in
// the index alone (HOME_UNIFORM: measuring adds the case to the index rather than gathering the case's word). A B from
// the entry's own local is the B of offset 0.
#define BUSTER_TIER0_WORD_TEMPLATE 0xfffull
#define BUSTER_TIER0_WORD_HOME_DEPENDENT (1ull << 12)
#define BUSTER_TIER0_WORD_DEFERRED (1ull << 13)
#define BUSTER_TIER0_WORD_UNSUPPORTED (1ull << 14)
#define BUSTER_TIER0_WORD_DEPTH_SHIFT 15
#define BUSTER_TIER0_WORD_ANY_DEPTH 15ull
#define BUSTER_TIER0_WORD_INTEGER_REACH_SHIFT 19
#define BUSTER_TIER0_WORD_FLOATING_REACH_SHIFT 21
#define BUSTER_TIER0_WORD_CLOBBERS_RDX (1ull << 23)
#define BUSTER_TIER0_WORD_LENGTH_SHIFT 24
#define BUSTER_TIER0_WORD_BRANCH (1ull << 27)
#define BUSTER_TIER0_WORD_FIXUP (1ull << 28)
#define BUSTER_TIER0_WORD_CHOICE (1ull << 29)
#define BUSTER_TIER0_WORD_BRANCH_SHIFT 30
#define BUSTER_TIER0_WORD_FIXUP_SHIFT 32
#define BUSTER_TIER0_WORD_CHOICE_SHIFT 34
#define BUSTER_TIER0_WORD_END (1ull << 36)
#define BUSTER_TIER0_WORD_CHOICE_STATIC (1ull << 37)
#define BUSTER_TIER0_WORD_LIVE_SHIFT 38
#define BUSTER_TIER0_WORD_K_SHIFT 44
#define BUSTER_TIER0_WORD_K_SCALE_SHIFT 47
#define BUSTER_TIER0_WORD_A_SHIFT 50
#define BUSTER_TIER0_WORD_B_SHIFT 53
#define BUSTER_TIER0_WORD_NO_OFFSET 7ull
// A word without holes (an absorbed entry's, a deferred slot's), whose lane emission expands and later records
// overwrite: no K or its scale, and no A or B, so that the lane looks no home up by a value that isn't a local's (with
// more than 32 locals, a gather from the homes at that value).
#define BUSTER_TIER0_WORD_NO_HOLES \
    (BUSTER_TIER0_WORD_NO_OFFSET << BUSTER_TIER0_WORD_K_SHIFT | BUSTER_TIER0_WORD_NO_OFFSET << BUSTER_TIER0_WORD_K_SCALE_SHIFT | \
     BUSTER_TIER0_WORD_NO_OFFSET << BUSTER_TIER0_WORD_A_SHIFT | BUSTER_TIER0_WORD_NO_OFFSET << BUSTER_TIER0_WORD_B_SHIFT)
#define BUSTER_TIER0_WORD_HOME_UNIFORM (1ull << 56)
#define BUSTER_TIER0_WORD_ABSORBED (1ull << 57)
#define BUSTER_TIER0_WORD_ROW_SHIFT 58
// The fields the passes after selection read: two words equal in these give the same records but for the template.
#define BUSTER_TIER0_WORD_EMISSION \
    (~(BUSTER_TIER0_WORD_TEMPLATE | BUSTER_TIER0_WORD_HOME_DEPENDENT | BUSTER_TIER0_WORD_HOME_UNIFORM | 0xffull << BUSTER_TIER0_WORD_DEPTH_SHIFT | BUSTER_TIER0_WORD_CLOBBERS_RDX))
#define BUSTER_TIER0_SLOT_WORDS (BUSTER_TYPED_KIND_LIMIT * BUSTER_TYPED_CLASS_LIMIT * BUSTER_TIER0_VARIANTS)

static BUSTER_BAKED_UNIT uint64_t tier0_slot_words[BUSTER_TIER0_SLOT_WORDS];
static BUSTER_BAKED_UNIT uint64_t tier0_template_words[BUSTER_TIER0_TEMPLATE_CAPACITY];
// Per form, what x86_choice_instruction does with it as a chosen form: its immediate's bytes, and whether it takes no
// operands (the accumulator's and push's forms) or its destination twice (a zero idiom, test r, r).
#define BUSTER_TIER0_SHAPE_BYTES 0x0f
#define BUSTER_TIER0_SHAPE_CLEAR 0x10
#define BUSTER_TIER0_SHAPE_TWICE 0x20
static BUSTER_BAKED_UNIT uint8_t tier0_choice_shapes[X86_FORM_COUNT];
// Per template: its compiled records' hole mask, for emission.
static BUSTER_BAKED_UNIT uint64_t tier0_masks[BUSTER_TIER0_TEMPLATE_CAPACITY];
static BUSTER_BAKED_UNIT uint16_t tier0_slot_bases[BUSTER_TYPED_KIND_LIMIT * BUSTER_TYPED_CLASS_LIMIT];
static BUSTER_BAKED_UNIT uint16_t tier0_slots[BUSTER_TIER0_SLOT_CAPACITY];
static BUSTER_BAKED_UNIT uint32_t tier0_slot_count;
static BUSTER_BAKED_UNIT bool tier0_initialized;

// The template the builder is making, its key, and whether everything fit.
typedef struct Tier0Builder Tier0Builder;
struct Tier0Builder
{
    Tier0Template current;
    bool valid;
};

static BUSTER_BAKED_UNIT Tier0Builder tier0_builder;

static void tier0_build_windows(void);
static bool tier0_build_vector_tables(void);
static bool tier0_build_words(void);
static bool tier0_build_choice_shapes(void);

static Tier0RecordSpec tier0_spec(uint32_t form)
{
    Tier0RecordSpec spec = {
        .form = (uint16_t)form,
        .reg = BUSTER_TIER0_SOURCE_NONE,
        .rm_kind = BUSTER_TIER0_RM_NONE,
        .rm = BUSTER_TIER0_SOURCE_NONE,
        .index = BUSTER_TIER0_SOURCE_NONE,
        .scale = 0,
        .immediate_kind = BUSTER_TIER0_IMMEDIATE_NONE,
        .immediate = 0,
        .displacement = 0,
        .flags = 0,
        .live = 0,
        .row = BUSTER_X86_CHOICE_NO_ROW,
    };
    return spec;
}

// form reg, rm (both registers).
static Tier0RecordSpec tier0_rr(uint32_t form, uint8_t reg, uint8_t rm)
{
    Tier0RecordSpec spec = tier0_spec(form);
    spec.reg = reg;
    spec.rm_kind = BUSTER_TIER0_RM_REGISTER;
    spec.rm = rm;
    return spec;
}

// form reg, home (or form home, reg: the syntax decides, not the fields).
static Tier0RecordSpec tier0_rh(uint32_t form, uint8_t reg, uint8_t home)
{
    Tier0RecordSpec spec = tier0_spec(form);
    spec.reg = reg;
    spec.rm_kind = home;
    return spec;
}

// form reg, [base] (or [base + K], or [base + index * 2^scale]).
static Tier0RecordSpec tier0_rmem(uint32_t form, uint8_t reg, uint8_t rm_kind, uint8_t base, uint8_t index, uint32_t scale)
{
    Tier0RecordSpec spec = tier0_spec(form);
    spec.reg = reg;
    spec.rm_kind = rm_kind;
    spec.rm = base;
    spec.index = index;
    spec.scale = (uint8_t)scale;
    return spec;
}

// form reg, [rip + symbol].
static Tier0RecordSpec tier0_rrip(uint32_t form, uint8_t reg)
{
    Tier0RecordSpec spec = tier0_spec(form);
    spec.reg = reg;
    spec.rm_kind = BUSTER_TIER0_RM_RIP;
    spec.flags = BUSTER_TIER0_RECORD_FIXUP;
    return spec;
}

// mov reg, [rip + the symbol's GOT slot]: its address (`kind` LOAD_GOT) or a thread-local's offset (GOTTPOFF), whose
// instruction is the mov r64 the linkers rewrite.
static Tier0RecordSpec tier0_rslot(uint8_t reg, uint8_t kind)
{
    Tier0RecordSpec spec = tier0_rrip(X86_FORM_MOV_R64_RM64, reg);
    spec.fixup_kind = kind;
    return spec;
}

// form reg, fs:[the symbol's offset from the thread pointer] (local-exec: a TPOFF32 in the absolute address).
static Tier0RecordSpec tier0_rtls(uint32_t form, uint8_t reg)
{
    Tier0RecordSpec spec = tier0_spec(form + BUSTER_X86_FORM_FS);
    spec.reg = reg;
    spec.rm_kind = BUSTER_TIER0_RM_ABSOLUTE;
    spec.flags = BUSTER_TIER0_RECORD_FIXUP;
    spec.fixup_kind = BUSTER_LINK_FIXUP_TPOFF32;
    return spec;
}

// form reg, fs:[0] (the thread pointer, at its own address) or fs:[base]: a thread-local's address or its bytes.
static Tier0RecordSpec tier0_rfs(uint32_t form, uint8_t reg, uint8_t rm_kind, uint8_t base)
{
    Tier0RecordSpec spec = tier0_rmem(form + BUSTER_X86_FORM_FS, reg, rm_kind, base, 0, 0);
    return spec;
}

// An immediate: K's low bits, which the choice pass makes the shortest form for (with the flags live after it).
static Tier0RecordSpec tier0_with_k(Tier0RecordSpec spec, uint8_t live)
{
    spec.immediate_kind = BUSTER_TIER0_IMMEDIATE_K;
    spec.flags |= BUSTER_TIER0_RECORD_CHOICE;
    spec.live = live;
    return spec;
}

// A fixed immediate (and displacement, the high half of a 64-bit one).
static Tier0RecordSpec tier0_with_immediate(Tier0RecordSpec spec, int32_t immediate, int32_t high)
{
    spec.immediate_kind = BUSTER_TIER0_IMMEDIATE_STATIC;
    spec.immediate = immediate;
    spec.displacement = high;
    return spec;
}

// rm as a register (for the forms that name it alone: neg rm, setcc rm, push r).
static Tier0RecordSpec tier0_r(uint32_t form, uint8_t rm)
{
    return tier0_rr(form, BUSTER_TIER0_SOURCE_NONE, rm);
}

static Tier0RecordSpec tier0_branch(uint32_t form, uint8_t flags)
{
    Tier0RecordSpec spec = tier0_spec(form);
    spec.flags = flags;
    return spec;
}

static void tier0_begin(void)
{
    memset(&tier0_builder.current, 0, sizeof(tier0_builder.current));
    tier0_builder.current.k_offset = BUSTER_TIER0_NO_OFFSET;
    tier0_builder.current.k_scale = BUSTER_TIER0_NO_OFFSET;
    tier0_builder.current.a_offset = BUSTER_TIER0_NO_OFFSET;
    tier0_builder.current.b_offset = BUSTER_TIER0_NO_OFFSET;
    tier0_builder.current.required_depth = BUSTER_TIER0_ANY_DEPTH;
}

static void tier0_add(Tier0RecordSpec spec)
{
    Tier0Template* template = &tier0_builder.current;
    if (template->length < BUSTER_TIER0_TEMPLATE_RECORDS)
    {
        template->specs[template->length] = spec;
        template->length += 1;
    }
    else
    {
        tier0_builder.valid = false;
    }
}

// The hole-block byte of a register source, or 0xff for a fixed register or none.
static uint32_t tier0_source_hole(uint8_t source)
{
    uint32_t hole = 0xff;
    if (source >= BUSTER_TIER0_SOURCE_R2 && source <= BUSTER_TIER0_SOURCE_X0)
    {
        hole = BUSTER_TIER0_HOLE_REGISTERS + (uint32_t)(source - BUSTER_TIER0_SOURCE_R2);
    }
    else if (source == BUSTER_TIER0_SOURCE_A)
    {
        hole = BUSTER_TIER0_HOLE_A + BUSTER_TIER0_HOLE_REGISTER;
    }
    else if (source == BUSTER_TIER0_SOURCE_B)
    {
        hole = BUSTER_TIER0_HOLE_B + BUSTER_TIER0_HOLE_REGISTER;
    }
    return hole;
}

// How far above the depth a source reaches on its stack (BUSTER_TIER0_SOURCE_R2 ... X0), as Tier0Template.reach counts.
static void tier0_note_reach(Tier0Template* template, uint8_t source)
{
    if (source >= BUSTER_TIER0_SOURCE_R2 && source <= BUSTER_TIER0_SOURCE_R0)
    {
        const uint8_t reach = (uint8_t)(source - BUSTER_TIER0_SOURCE_R2 + 1);
        template->integer_reach = reach > template->integer_reach ? reach : template->integer_reach;
    }
    else if (source >= BUSTER_TIER0_SOURCE_X2 && source <= BUSTER_TIER0_SOURCE_X0)
    {
        const uint8_t reach = (uint8_t)(source - BUSTER_TIER0_SOURCE_X2 + 1);
        template->floating_reach = reach > template->floating_reach ? reach : template->floating_reach;
    }
}

// How far below the depth a source reads on its stack (BUSTER_TIER0_SOURCE_R2 and R1, X2 and X1), as
// Tier0TemplateInfo.window keeps it: the integer stack's in bits 0 and 1, the floating stack's in bits 2 and 3.
static uint32_t tier0_source_window(uint8_t source)
{
    uint32_t window = 0;
    if (source == BUSTER_TIER0_SOURCE_R2 || source == BUSTER_TIER0_SOURCE_R1)
    {
        window = source == BUSTER_TIER0_SOURCE_R2 ? 2 : 1;
    }
    else if (source == BUSTER_TIER0_SOURCE_X2 || source == BUSTER_TIER0_SOURCE_X1)
    {
        window = (source == BUSTER_TIER0_SOURCE_X2 ? 2u : 1u) << 2;
    }
    return window;
}

// The deeper of two windows, stack by stack.
static uint8_t tier0_window_max(uint32_t a, uint32_t b)
{
    const uint32_t integer = (a & 3) > (b & 3) ? a & 3 : b & 3;
    const uint32_t floating = (a >> 2 & 3) > (b >> 2 & 3) ? a >> 2 & 3 : b >> 2 & 3;
    return (uint8_t)(integer | floating << 2);
}

// Sets one byte of a compiled record: a static byte, or a hole's.
static void tier0_compile_byte(Tier0Template* template, uint32_t record, uint32_t offset, uint32_t hole, uint8_t value)
{
    const uint32_t at = record * sizeof(X86Instruction) + offset;
    if (hole != 0xff)
    {
        template->holes[at] = (uint8_t)hole;
        template->mask |= 1ull << at;
    }
    else
    {
        template->bytes[at] = value;
    }
}

// A register field's byte: its hole, or the fixed register.
static void tier0_compile_register(Tier0Template* template, uint32_t record, uint32_t offset, uint8_t source)
{
    const uint8_t fixed = (source & BUSTER_TIER0_SOURCE_FIXED) != 0 ? (uint8_t)(source & ~BUSTER_TIER0_SOURCE_FIXED) : 0;
    tier0_compile_byte(template, record, offset, tier0_source_hole(source), fixed);
    tier0_note_reach(template, source);
}

// A home's operand bytes: register, mode and displacement from the home's part of the hole block.
static void tier0_compile_home(Tier0Template* template, uint32_t record, uint32_t home)
{
    tier0_compile_byte(template, record, offsetof(X86Instruction, rm), home + BUSTER_TIER0_HOLE_REGISTER, 0);
    tier0_compile_byte(template, record, offsetof(X86Instruction, mode), home + BUSTER_TIER0_HOLE_MODE, 0);
    for (uint32_t b = 0; b < 4; b += 1)
    {
        tier0_compile_byte(template, record, offsetof(X86Instruction, displacement) + b, home + BUSTER_TIER0_HOLE_DISPLACEMENT + b, 0);
    }
}

// Compiles the template's specifications into its bytes, holes and mask (the vector expansion's form of them).
static void tier0_compile_template(Tier0Template* template)
{
    for (uint32_t r = 0; r < template->length; r += 1)
    {
        const Tier0RecordSpec* spec = &template->specs[r];
        X86Instruction fixed = { 0 };
        fixed.form = (uint16_t)(spec->form | ((spec->flags & BUSTER_TIER0_RECORD_FIXUP) != 0 ? BUSTER_X86_FORM_FIXUP : 0));
        if (spec->immediate_kind == BUSTER_TIER0_IMMEDIATE_STATIC)
        {
            fixed.immediate = spec->immediate;
            fixed.displacement = spec->displacement;
        }
        if (spec->rm_kind == BUSTER_TIER0_RM_BASE || spec->rm_kind == BUSTER_TIER0_RM_BASE_K)
        {
            fixed.mode = BUSTER_X86_MEMORY_BASE;
        }
        else if (spec->rm_kind == BUSTER_TIER0_RM_BASE_INDEX)
        {
            fixed.mode = (uint8_t)BUSTER_X86_MEMORY_BASE_INDEX(spec->scale);
        }
        else if (spec->rm_kind == BUSTER_TIER0_RM_RIP)
        {
            fixed.mode = BUSTER_X86_MEMORY_RIP;
        }
        else if (spec->rm_kind == BUSTER_TIER0_RM_ABSOLUTE)
        {
            fixed.mode = BUSTER_X86_MEMORY_ABSOLUTE;
            fixed.displacement = spec->displacement;
        }
        memcpy(template->bytes + r * sizeof(X86Instruction), &fixed, sizeof(fixed));
        if (spec->reg != BUSTER_TIER0_SOURCE_NONE)
        {
            tier0_compile_register(template, r, offsetof(X86Instruction, reg), spec->reg);
        }
        if (spec->rm_kind == BUSTER_TIER0_RM_REGISTER || spec->rm_kind == BUSTER_TIER0_RM_BASE || spec->rm_kind == BUSTER_TIER0_RM_BASE_K ||
            spec->rm_kind == BUSTER_TIER0_RM_BASE_INDEX)
        {
            tier0_compile_register(template, r, offsetof(X86Instruction, rm), spec->rm);
        }
        if (spec->rm_kind == BUSTER_TIER0_RM_BASE_INDEX)
        {
            tier0_compile_register(template, r, offsetof(X86Instruction, index), spec->index);
        }
        if (spec->rm_kind == BUSTER_TIER0_RM_HOME_A || spec->rm_kind == BUSTER_TIER0_RM_HOME_B)
        {
            tier0_compile_home(template, r, spec->rm_kind == BUSTER_TIER0_RM_HOME_A ? BUSTER_TIER0_HOLE_A : BUSTER_TIER0_HOLE_B);
        }
        if (spec->rm_kind == BUSTER_TIER0_RM_BASE_K)
        {
            for (uint32_t b = 0; b < 4; b += 1)
            {
                tier0_compile_byte(template, r, offsetof(X86Instruction, displacement) + b, BUSTER_TIER0_HOLE_K + b, 0);
            }
        }
        if (spec->immediate_kind == BUSTER_TIER0_IMMEDIATE_K)
        {
            for (uint32_t b = 0; b < 4; b += 1)
            {
                tier0_compile_byte(template, r, offsetof(X86Instruction, immediate) + b, BUSTER_TIER0_HOLE_K + b, 0);
            }
        }
    }
}

// Ends the template being built and puts it in the slot of (kind, class, variant): `home_part` is 0 for a plain slot,
// or 1 to 4 for the four templates of a home-dependent one, in order (A memory and B memory, A register, B register,
// both registers); the first of those makes the slot.
static void tier0_end(uint32_t kind, uint32_t class, uint32_t variant, uint32_t home_part)
{
    Tier0Template* template = &tier0_builder.current;
    const uint32_t key = kind * BUSTER_TYPED_CLASS_LIMIT + class;
    if (tier0_template_count >= BUSTER_TIER0_TEMPLATE_CAPACITY || variant >= BUSTER_TIER0_VARIANTS || kind >= BUSTER_TYPED_KIND_LIMIT ||
        class >= BUSTER_TYPED_CLASS_LIMIT)
    {
        tier0_builder.valid = false;
    }
    else
    {
        if (tier0_slot_bases[key] == 0)
        {
            if (tier0_slot_count + BUSTER_TIER0_VARIANTS <= BUSTER_TIER0_SLOT_CAPACITY)
            {
                tier0_slot_bases[key] = (uint16_t)tier0_slot_count;
                for (uint32_t v = 0; v < BUSTER_TIER0_VARIANTS; v += 1)
                {
                    tier0_slots[tier0_slot_count + v] = BUSTER_TIER0_SLOT_UNSUPPORTED;
                }
                tier0_slot_count += BUSTER_TIER0_VARIANTS;
            }
            else
            {
                tier0_builder.valid = false;
            }
        }
        const uint32_t slot = tier0_slot_bases[key] + variant;
        for (uint32_t r = 0; r < template->length; r += 1)
        {
            Tier0RecordSpec* spec = &template->specs[r];
            if ((spec->flags & BUSTER_TIER0_RECORD_CHOICE) != 0)
            {
                const X86Effects* effects = x86_effects(spec->form);
                spec->row = (uint16_t)x86_choice_row((X86Operation)effects->operation, effects->width);
                tier0_builder.valid &= spec->row != BUSTER_X86_CHOICE_NO_ROW;
            }
        }
        tier0_compile_template(template);
        const uint32_t index = tier0_template_count;
        tier0_templates[index] = *template;
        tier0_template_count += 1;
        Tier0TemplateInfo info;
        memset(&info, 0, sizeof(info));
        info.length = template->length;
        info.branch = 0xff;
        info.fixup = 0xff;
        info.choice = 0xff;
        info.choice_row = BUSTER_X86_CHOICE_NO_ROW;
        info.k_offset = template->k_offset;
        info.k_scale = template->k_scale;
        info.a_offset = template->a_offset;
        info.b_offset = template->b_offset;
        info.required_depth = template->required_depth;
        info.integer_reach = template->integer_reach;
        info.floating_reach = template->floating_reach;
        for (uint32_t r = 0; r < template->length; r += 1)
        {
            const Tier0RecordSpec* spec = &template->specs[r];
            const bool rm = spec->rm_kind == BUSTER_TIER0_RM_REGISTER || spec->rm_kind == BUSTER_TIER0_RM_BASE || spec->rm_kind == BUSTER_TIER0_RM_BASE_K ||
                            spec->rm_kind == BUSTER_TIER0_RM_BASE_INDEX;
            info.window = tier0_window_max(info.window, tier0_source_window(spec->reg));
            info.window = tier0_window_max(info.window, rm ? tier0_source_window(spec->rm) : 0);
            info.window = tier0_window_max(info.window, spec->rm_kind == BUSTER_TIER0_RM_BASE_INDEX ? tier0_source_window(spec->index) : 0);
        }
        // A template for one depth reads the values below it through its fixed registers too (division's dividend in rax).
        info.window = tier0_window_max(info.window, template->required_depth != BUSTER_TIER0_ANY_DEPTH ? template->required_depth : 0);
        info.clobbers = template->clobbers;
        info.mask = template->mask;
        info.b_own = template->b_offset == BUSTER_TIER0_NO_OFFSET &&
                             (kind == BUSTER_TYPED_LOCAL || kind == BUSTER_TYPED_LOCAL_ADDRESS || kind == BUSTER_TYPED_STORE_LOCAL || kind == BUSTER_TYPED_SET_LOCAL ||
                              variant == BUSTER_TIER0_VARIANT_RMW_CONST || variant == BUSTER_TIER0_VARIANT_RMW_HOME)
                         ? 1
                         : 0;
        for (uint32_t b = 0; b < 64; b += 1)
        {
            tier0_compiled[index].bytes[b] = ((template->mask >> b) & 1) != 0 ? template->holes[b] : template->bytes[b];
        }
        for (uint32_t r = 0; r < template->length; r += 1)
        {
            const Tier0RecordSpec* spec = &template->specs[r];
            if ((spec->flags & (BUSTER_TIER0_RECORD_BRANCH | BUSTER_TIER0_RECORD_END)) != 0)
            {
                tier0_builder.valid &= info.branch == 0xff;
                info.branch = (uint8_t)r;
                info.end = (spec->flags & BUSTER_TIER0_RECORD_END) != 0 ? 1 : 0;
            }
            if ((spec->flags & BUSTER_TIER0_RECORD_FIXUP) != 0)
            {
                tier0_builder.valid &= info.fixup == 0xff;
                info.fixup = (uint8_t)r;
                info.fixup_kind = spec->fixup_kind != 0 ? spec->fixup_kind : BUSTER_LINK_FIXUP_PC32;
                info.fixup_field = spec->fixup_field;
            }
            if ((spec->flags & BUSTER_TIER0_RECORD_CHOICE) != 0)
            {
                tier0_builder.valid &= info.choice == 0xff;
                info.choice = (uint8_t)r;
                info.choice_row = spec->row;
                info.choice_live = spec->live;
                info.choice_static = spec->immediate_kind == BUSTER_TIER0_IMMEDIATE_STATIC ? 1 : 0;
                info.choice_immediate = spec->immediate;
            }
        }
        tier0_template_infos[index] = info;
        if (home_part <= 1 && tier0_builder.valid)
        {
            // A slot is made once: a second template for it is a broken table.
            tier0_builder.valid = tier0_slots[slot] == BUSTER_TIER0_SLOT_UNSUPPORTED;
            tier0_slots[slot] = (uint16_t)(index | (home_part == 1 ? BUSTER_TIER0_SLOT_HOME_DEPENDENT : 0));
        }
    }
}

// The slot of (kind, class, variant) as deferred: tier0_emit_deferred makes its records.
static void tier0_defer(uint32_t kind, uint32_t class, uint32_t variant)
{
    tier0_begin();
    tier0_end(kind, class, variant, 0);
    const uint32_t slot = tier0_slot_bases[kind * BUSTER_TYPED_CLASS_LIMIT + class] + variant;
    tier0_template_count -= 1;
    tier0_slots[slot] = BUSTER_TIER0_SLOT_DEFERRED;
}

// Forms by an integer class's width: the 32-bit form for 1 to 4 bytes (C computes in int and wider), the 64-bit one
// for 8, and for the forms that move a class's own bytes, the 8-, 16-, 32- or 64-bit one.
static uint32_t tier0_wide(uint32_t class, uint32_t form32, uint32_t form64)
{
    return tier0_class_bytes(class) == 8 ? form64 : form32;
}

static uint32_t tier0_sized(uint32_t class, uint32_t form8, uint32_t form16, uint32_t form32, uint32_t form64)
{
    const uint32_t bytes = tier0_class_bytes(class);
    return bytes == 1 ? form8 : bytes == 2 ? form16 : bytes == 4 ? form32 : form64;
}

// A register load of an integer class from r/m: sign- or zero-extending a narrow one to 32 bits.
static uint32_t tier0_load_form(uint32_t class)
{
    uint32_t form = X86_FORM_MOV_R64_RM64;
    switch (class)
    {
    case BUSTER_TYPED_CLASS_I8:
        form = X86_FORM_MOVSX_R32_RM8;
        break;
    case BUSTER_TYPED_CLASS_U8:
        form = X86_FORM_MOVZX_R32_RM8;
        break;
    case BUSTER_TYPED_CLASS_I16:
        form = X86_FORM_MOVSX_R32_RM16;
        break;
    case BUSTER_TYPED_CLASS_U16:
        form = X86_FORM_MOVZX_R32_RM16;
        break;
    case BUSTER_TYPED_CLASS_I32:
    case BUSTER_TYPED_CLASS_U32:
        form = X86_FORM_MOV_R32_RM32;
        break;
    default:
        break;
    }
    return form;
}

// The integer operations that take the arithmetic group's forms (and their choice rows' operations).
typedef struct Tier0Arithmetic Tier0Arithmetic;
struct Tier0Arithmetic
{
    uint8_t kind;
    uint8_t operation;
    uint16_t r_rm[2];
    uint16_t rm_r[2];
    uint16_t rm_imm[2];
};

static const Tier0Arithmetic tier0_arithmetic[5] = {
    {
        .kind = BUSTER_TYPED_ADD,
        .operation = X86_OPERATION_ADD,
        .r_rm = { X86_FORM_ADD_R32_RM32, X86_FORM_ADD_R64_RM64 },
        .rm_r = { X86_FORM_ADD_RM32_R32, X86_FORM_ADD_RM64_R64 },
        .rm_imm = { X86_FORM_ADD_RM32_IMM32, X86_FORM_ADD_RM64_IMM32 },
    },
    {
        .kind = BUSTER_TYPED_SUB,
        .operation = X86_OPERATION_SUB,
        .r_rm = { X86_FORM_SUB_R32_RM32, X86_FORM_SUB_R64_RM64 },
        .rm_r = { X86_FORM_SUB_RM32_R32, X86_FORM_SUB_RM64_R64 },
        .rm_imm = { X86_FORM_SUB_RM32_IMM32, X86_FORM_SUB_RM64_IMM32 },
    },
    {
        .kind = BUSTER_TYPED_AND,
        .operation = X86_OPERATION_AND,
        .r_rm = { X86_FORM_AND_R32_RM32, X86_FORM_AND_R64_RM64 },
        .rm_r = { X86_FORM_AND_RM32_R32, X86_FORM_AND_RM64_R64 },
        .rm_imm = { X86_FORM_AND_RM32_IMM32, X86_FORM_AND_RM64_IMM32 },
    },
    {
        .kind = BUSTER_TYPED_OR,
        .operation = X86_OPERATION_OR,
        .r_rm = { X86_FORM_OR_R32_RM32, X86_FORM_OR_R64_RM64 },
        .rm_r = { X86_FORM_OR_RM32_R32, X86_FORM_OR_RM64_R64 },
        .rm_imm = { X86_FORM_OR_RM32_IMM32, X86_FORM_OR_RM64_IMM32 },
    },
    {
        .kind = BUSTER_TYPED_XOR,
        .operation = X86_OPERATION_XOR,
        .r_rm = { X86_FORM_XOR_R32_RM32, X86_FORM_XOR_R64_RM64 },
        .rm_r = { X86_FORM_XOR_RM32_R32, X86_FORM_XOR_RM64_R64 },
        .rm_imm = { X86_FORM_XOR_RM32_IMM32, X86_FORM_XOR_RM64_IMM32 },
    },
};

// The classes arithmetic is done in (C promotes narrower ones), and every integer class.
static const uint8_t tier0_arithmetic_classes[4] = {
    BUSTER_TYPED_CLASS_I32,
    BUSTER_TYPED_CLASS_U32,
    BUSTER_TYPED_CLASS_I64,
    BUSTER_TYPED_CLASS_U64,
};

// A compare's condition code by kind (EQ to GE) and signedness.
static uint32_t tier0_condition(uint32_t kind, bool is_signed)
{
    static const uint8_t signed_codes[6] = { BUSTER_TIER0_CC_E, BUSTER_TIER0_CC_NE, BUSTER_TIER0_CC_L, BUSTER_TIER0_CC_LE, BUSTER_TIER0_CC_G, BUSTER_TIER0_CC_GE };
    static const uint8_t unsigned_codes[6] = { BUSTER_TIER0_CC_E, BUSTER_TIER0_CC_NE, BUSTER_TIER0_CC_B, BUSTER_TIER0_CC_BE, BUSTER_TIER0_CC_A, BUSTER_TIER0_CC_AE };
    const uint32_t index = kind - BUSTER_TYPED_EQ;
    return is_signed ? signed_codes[index] : unsigned_codes[index];
}

// The template's K and A: K is the value of entry k_offset back (times entry k_scale back's), A the home of entry
// a_offset back's local.
static void tier0_holes_from(uint32_t k_offset, uint32_t k_scale, uint32_t a_offset)
{
    tier0_builder.current.k_offset = (uint8_t)k_offset;
    tier0_builder.current.k_scale = (uint8_t)k_scale;
    tier0_builder.current.a_offset = (uint8_t)a_offset;
}

// A compare's record (cmp) for one of its variants, with the flags its condition reads live after it; `shift` is how
// far after the compare the template's entry is (1 for a branch that absorbs it).
static Tier0RecordSpec tier0_compare_record(uint32_t class, uint32_t variant, uint8_t live)
{
    const uint32_t cmp_r_rm = tier0_wide(class, X86_FORM_CMP_R32_RM32, X86_FORM_CMP_R64_RM64);
    const uint32_t cmp_rm_imm = tier0_wide(class, X86_FORM_CMP_RM32_IMM32, X86_FORM_CMP_RM64_IMM32);
    Tier0RecordSpec spec = tier0_rr(cmp_r_rm, BUSTER_TIER0_SOURCE_R2, BUSTER_TIER0_SOURCE_R1);
    if (variant == BUSTER_TIER0_VARIANT_CONST)
    {
        spec = tier0_with_k(tier0_r(cmp_rm_imm, BUSTER_TIER0_SOURCE_R1), live);
    }
    else if (variant == BUSTER_TIER0_VARIANT_HOME)
    {
        spec = tier0_rh(cmp_r_rm, BUSTER_TIER0_SOURCE_R1, BUSTER_TIER0_RM_HOME_A);
    }
    else if (variant == BUSTER_TIER0_VARIANT_HOME_CONST)
    {
        spec = tier0_with_k(tier0_rh(cmp_rm_imm, BUSTER_TIER0_SOURCE_NONE, BUSTER_TIER0_RM_HOME_A), live);
    }
    spec.live = live;
    return spec;
}

// K and A of a compare's variant, `shift` entries further back.
static void tier0_compare_holes(uint32_t variant, uint32_t shift)
{
    if (variant == BUSTER_TIER0_VARIANT_CONST)
    {
        tier0_holes_from(1 + shift, BUSTER_TIER0_NO_OFFSET, BUSTER_TIER0_NO_OFFSET);
    }
    else if (variant == BUSTER_TIER0_VARIANT_HOME)
    {
        tier0_holes_from(BUSTER_TIER0_NO_OFFSET, BUSTER_TIER0_NO_OFFSET, 1 + shift);
    }
    else if (variant == BUSTER_TIER0_VARIANT_HOME_CONST)
    {
        tier0_holes_from(1 + shift, BUSTER_TIER0_NO_OFFSET, 2 + shift);
    }
}

// The four templates of a home-dependent slot, in tier0_end's order. `make` adds the records for one case.
#define BUSTER_TIER0_HOME_CASES(kind, class, variant, k_offset, a_offset, make)                                        \
    for (uint32_t home_case = 0; home_case < 4; home_case += 1)                                                       \
    {                                                                                                                  \
        const bool a_register = (home_case & 1) != 0;                                                                  \
        const bool b_register = (home_case & 2) != 0;                                                                  \
        (void)a_register;                                                                                              \
        (void)b_register;                                                                                              \
        tier0_begin();                                                                                                 \
        tier0_holes_from(k_offset, BUSTER_TIER0_NO_OFFSET, a_offset);                                                  \
        make;                                                                                                          \
        tier0_end(kind, class, variant, home_case + 1);                                                                \
    }

// A value's move between a home and a register of its stack, for the copies: integer loads and stores by the class's
// width, floating ones as movss or movsd from or to memory and movaps between registers.
static uint32_t tier0_store_form(uint32_t class)
{
    uint32_t form = tier0_sized(class, X86_FORM_MOV_RM8_R8, X86_FORM_MOV_RM16_R16, X86_FORM_MOV_RM32_R32, X86_FORM_MOV_RM64_R64);
    if (class == BUSTER_TYPED_CLASS_F32)
    {
        form = X86_FORM_MOVSS_XM32_X;
    }
    else if (class == BUSTER_TYPED_CLASS_F64)
    {
        form = X86_FORM_MOVSD_XM64_X;
    }
    return form;
}

static uint32_t tier0_value_load_form(uint32_t class)
{
    uint32_t form = tier0_load_form(class);
    if (class == BUSTER_TYPED_CLASS_F32)
    {
        form = X86_FORM_MOVSS_X_XM32;
    }
    else if (class == BUSTER_TYPED_CLASS_F64)
    {
        form = X86_FORM_MOVSD_X_XM64;
    }
    return form;
}

// The SSE forms of a floating operation by class.
static uint32_t tier0_sse(uint32_t class, uint32_t single, uint32_t double_)
{
    return class == BUSTER_TYPED_CLASS_F32 ? single : double_;
}

// home <- value register (`value` a source of the class's stack): a store into memory, or a register move.
static Tier0RecordSpec tier0_home_store(uint32_t class, uint8_t home, bool home_register, uint8_t value)
{
    Tier0RecordSpec spec = tier0_rh(tier0_store_form(class), value, home);
    if (tier0_class_floating(class) && home_register)
    {
        spec = tier0_rh(X86_FORM_MOVAPS_X_XM, (uint8_t)(home == BUSTER_TIER0_RM_HOME_A ? BUSTER_TIER0_SOURCE_A : BUSTER_TIER0_SOURCE_B),
                        BUSTER_TIER0_RM_NONE);
        spec.rm_kind = BUSTER_TIER0_RM_REGISTER;
        spec.rm = value;
    }
    return spec;
}

// value register <- home: a load from memory or a register move (movaps between XMM registers).
static Tier0RecordSpec tier0_home_load(uint32_t class, uint8_t value, uint8_t home, bool home_register)
{
    Tier0RecordSpec spec = tier0_rh(tier0_value_load_form(class), value, home);
    if (tier0_class_floating(class) && home_register)
    {
        spec = tier0_rh(X86_FORM_MOVAPS_X_XM, value, home);
    }
    return spec;
}

// The conversion of a value from one class to another in place (`from` its source register, `to` its destination's),
// as records; a conversion that keeps the low bits needs none. Returns false for one between U64 and a floating class,
// which has a deferred emitter of its own (tier0_emit_u64_convert).
static bool tier0_convert_records(uint32_t to, uint32_t from, uint8_t to_register, uint8_t from_register, uint8_t from_kind)
{
    bool supported = true;
    const bool to_floating = tier0_class_floating(to);
    const bool from_floating = tier0_class_floating(from);
    const uint32_t to_bytes = tier0_class_bytes(to);
    const uint32_t from_bytes = tier0_class_bytes(from);
    const bool from_home = from_kind == BUSTER_TIER0_RM_HOME_A;
    // The source as an rm operand: the register, or the home.
    Tier0RecordSpec source = tier0_rr(0, to_register, from_register);
    if (from_home)
    {
        source = tier0_rh(0, to_register, BUSTER_TIER0_RM_HOME_A);
    }
    if (!to_floating && !from_floating)
    {
        uint32_t form = X86_FORM_NONE;
        if (to_bytes > from_bytes)
        {
            if (from_bytes == 4)
            {
                form = tier0_class_signed(from) ? X86_FORM_MOVSXD_R64_RM32 : X86_FORM_MOV_R32_RM32;
            }
            else if (tier0_class_signed(from))
            {
                form = from_bytes == 1 ? (to_bytes == 8 ? X86_FORM_MOVSX_R64_RM8 : X86_FORM_MOVSX_R32_RM8)
                                       : (to_bytes == 8 ? X86_FORM_MOVSX_R64_RM16 : X86_FORM_MOVSX_R32_RM16);
            }
            else
            {
                form = from_bytes == 1 ? X86_FORM_MOVZX_R32_RM8 : X86_FORM_MOVZX_R32_RM16;
            }
        }
        else if (from_home)
        {
            // A narrowing (or same-width) conversion of a home: a load of the narrower width.
            form = to_bytes == 8 ? X86_FORM_MOV_R64_RM64 : to_bytes == 4 ? X86_FORM_MOV_R32_RM32 : to_bytes == 2 ? X86_FORM_MOVZX_R32_RM16 : X86_FORM_MOVZX_R32_RM8;
        }
        if (form != X86_FORM_NONE)
        {
            source.form = (uint16_t)form;
            tier0_add(source);
        }
    }
    else if (to_floating && !from_floating)
    {
        // Narrow integers and U32 widen first, into the source register (or the scratch, from a home), then convert as
        // I32 or I64.
        uint8_t widened = from_register;
        uint32_t as = from;
        if (from_bytes < 4 || from == BUSTER_TYPED_CLASS_U32)
        {
            Tier0RecordSpec widen = source;
            widen.reg = from_home ? BUSTER_TIER0_SOURCE_R0 : from_register;
            widen.form = (uint16_t)(from == BUSTER_TYPED_CLASS_U32 ? X86_FORM_MOV_R32_RM32 : tier0_load_form(from));
            tier0_add(widen);
            widened = widen.reg;
            as = from == BUSTER_TYPED_CLASS_U32 ? BUSTER_TYPED_CLASS_I64 : BUSTER_TYPED_CLASS_I32;
            source = tier0_rr(0, to_register, widened);
        }
        supported = from != BUSTER_TYPED_CLASS_U64;
        const bool wide = tier0_class_bytes(as) == 8;
        const uint32_t form = to == BUSTER_TYPED_CLASS_F32 ? (wide ? X86_FORM_CVTSI2SS_X_RM64 : X86_FORM_CVTSI2SS_X_RM32)
                                                           : (wide ? X86_FORM_CVTSI2SD_X_RM64 : X86_FORM_CVTSI2SD_X_RM32);
        // Legacy cvtsi2ss/sd write the low lane alone and keep the rest, so they wait on the register's last value: its
        // zero (xorps) breaks that dependency (#3308), as tier0_emit_u64_convert's and Tier 1's do.
        tier0_add(tier0_rr(X86_FORM_XORPS_X_XM128, to_register, to_register));
        source.form = (uint16_t)form;
        tier0_add(source);
    }
    else if (!to_floating && from_floating)
    {
        supported = to != BUSTER_TYPED_CLASS_U64;
        const bool wide = to_bytes == 8 || to == BUSTER_TYPED_CLASS_U32;
        const uint32_t form = from == BUSTER_TYPED_CLASS_F32 ? (wide ? X86_FORM_CVTTSS2SI_R64_XM32 : X86_FORM_CVTTSS2SI_R32_XM32)
                                                             : (wide ? X86_FORM_CVTTSD2SI_R64_XM64 : X86_FORM_CVTTSD2SI_R32_XM64);
        source.form = (uint16_t)form;
        tier0_add(source);
    }
    else if (to != from)
    {
        // cvtss2sd and cvtsd2ss merge into their destination as cvtsi2ss/sd do: a home's operand zeroes it first (#3308).
        // In place (the operand's own register) the dependency is the operand's, so needs no break, and the zero would
        // clobber it.
        if (from_home || to_register != from_register)
        {
            tier0_add(tier0_rr(X86_FORM_XORPS_X_XM128, to_register, to_register));
        }
        source.form = (uint16_t)(from == BUSTER_TYPED_CLASS_F32 ? X86_FORM_CVTSS2SD_X_XM32 : X86_FORM_CVTSD2SS_X_XM64);
        tier0_add(source);
    }
    else if (from_home)
    {
        source.form = (uint16_t)tier0_value_load_form(from);
        tier0_add(source);
    }
    return supported;
}

// Every template, by kind.
static void tier0_define_templates(void)
{
    const uint8_t no = BUSTER_TIER0_NO_OFFSET;
    // Leaves and their copies, by class (long double's are at the end).
    for (uint32_t class = BUSTER_TYPED_CLASS_I8; class <= BUSTER_TYPED_CLASS_F64; class += 1)
    {
        const bool floating = tier0_class_floating(class);
        const uint8_t top = floating ? BUSTER_TIER0_SOURCE_X0 : BUSTER_TIER0_SOURCE_R0;
        const uint8_t last = floating ? BUSTER_TIER0_SOURCE_X1 : BUSTER_TIER0_SOURCE_R1;
        // CONST: mov r, imm (the choice pass shortens it); a floating one through a general register, or xorps for +0.
        tier0_begin();
        tier0_holes_from(0, no, no);
        if (!floating)
        {
            const uint32_t form = tier0_wide(class, X86_FORM_MOV_RM32_IMM32, X86_FORM_MOV_RM64_IMM32);
            tier0_add(tier0_with_k(tier0_r(form, BUSTER_TIER0_SOURCE_R0), 0));
        }
        else
        {
            const uint32_t mov = class == BUSTER_TYPED_CLASS_F32 ? X86_FORM_MOV_RM32_IMM32 : X86_FORM_MOV_RM64_IMM32;
            tier0_add(tier0_with_k(tier0_r(mov, BUSTER_TIER0_SOURCE_R0), 0));
            tier0_add(tier0_rr(class == BUSTER_TYPED_CLASS_F32 ? X86_FORM_MOVD_X_RM32 : X86_FORM_MOVQ_X_RM64, BUSTER_TIER0_SOURCE_X0, BUSTER_TIER0_SOURCE_R0));
        }
        tier0_end(BUSTER_TYPED_CONST, class, BUSTER_TIER0_VARIANT_PLAIN, 0);
        if (floating)
        {
            tier0_begin();
            tier0_add(tier0_rr(X86_FORM_XORPS_X_XM128, BUSTER_TIER0_SOURCE_X0, BUSTER_TIER0_SOURCE_X0));
            tier0_end(BUSTER_TYPED_CONST, class, BUSTER_TIER0_VARIANT_CONST, 0);
        }
        // LOCAL: a load of its home (movaps from an XMM home).
        BUSTER_TIER0_HOME_CASES(BUSTER_TYPED_LOCAL, class, BUSTER_TIER0_VARIANT_PLAIN, no, no,
                                tier0_add(tier0_home_load(class, top, BUSTER_TIER0_RM_HOME_B, b_register)));
        // GLOBAL: a RIP-relative load.
        tier0_begin();
        tier0_add(tier0_rrip(tier0_value_load_form(class), top));
        tier0_end(BUSTER_TYPED_GLOBAL, class, BUSTER_TIER0_VARIANT_PLAIN, 0);
        // DUP: a copy of the top.
        tier0_begin();
        tier0_add(floating ? tier0_rr(X86_FORM_MOVAPS_X_XM, top, last) : tier0_rr(X86_FORM_MOV_R64_RM64, top, last));
        tier0_end(BUSTER_TYPED_DUP, class, BUSTER_TIER0_VARIANT_PLAIN, 0);
        // LOAD: [R1], [R2 + R1 * 2^s] or [R1 + K]; an integer replaces its pointer, a floating value goes to its stack.
        const uint8_t load_to = floating ? BUSTER_TIER0_SOURCE_X0 : BUSTER_TIER0_SOURCE_R1;
        const uint32_t load = tier0_value_load_form(class);
        tier0_begin();
        tier0_add(tier0_rmem(load, load_to, BUSTER_TIER0_RM_BASE, BUSTER_TIER0_SOURCE_R1, 0, 0));
        tier0_end(BUSTER_TYPED_LOAD, class, BUSTER_TIER0_VARIANT_PLAIN, 0);
        for (uint32_t s = 0; s < 4; s += 1)
        {
            tier0_begin();
            tier0_add(tier0_rmem(load, floating ? BUSTER_TIER0_SOURCE_X0 : BUSTER_TIER0_SOURCE_R2, BUSTER_TIER0_RM_BASE_INDEX, BUSTER_TIER0_SOURCE_R2,
                                 BUSTER_TIER0_SOURCE_R1, s));
            tier0_end(BUSTER_TYPED_LOAD, class, BUSTER_TIER0_VARIANT_INDEX(s), 0);
        }
        tier0_begin();
        tier0_holes_from(2, 1, no);
        tier0_add(tier0_rmem(load, load_to, BUSTER_TIER0_RM_BASE_K, BUSTER_TIER0_SOURCE_R1, 0, 0));
        tier0_end(BUSTER_TYPED_LOAD, class, BUSTER_TIER0_VARIANT_OFFSET, 0);
        // STORE: [R2] = R1, the value moved down to the result's place; a floating value stays where it is.
        tier0_begin();
        if (floating)
        {
            tier0_add(tier0_rmem(tier0_store_form(class), BUSTER_TIER0_SOURCE_X1, BUSTER_TIER0_RM_BASE, BUSTER_TIER0_SOURCE_R1, 0, 0));
        }
        else
        {
            tier0_add(tier0_rmem(tier0_store_form(class), BUSTER_TIER0_SOURCE_R1, BUSTER_TIER0_RM_BASE, BUSTER_TIER0_SOURCE_R2, 0, 0));
            tier0_add(tier0_rr(X86_FORM_MOV_R64_RM64, BUSTER_TIER0_SOURCE_R2, BUSTER_TIER0_SOURCE_R1));
        }
        tier0_end(BUSTER_TYPED_STORE, class, BUSTER_TIER0_VARIANT_PLAIN, 0);
        // SET: [address] = value, from a register, a constant or a home; the address [R2] (or [R1] for a floating value),
        // [R2 + R1 * 2^s] or [R1 + K].
        tier0_begin();
        tier0_add(floating ? tier0_rmem(tier0_store_form(class), BUSTER_TIER0_SOURCE_X1, BUSTER_TIER0_RM_BASE, BUSTER_TIER0_SOURCE_R1, 0, 0)
                           : tier0_rmem(tier0_store_form(class), BUSTER_TIER0_SOURCE_R1, BUSTER_TIER0_RM_BASE, BUSTER_TIER0_SOURCE_R2, 0, 0));
        tier0_end(BUSTER_TYPED_SET, class, BUSTER_TIER0_VARIANT_PLAIN, 0);
        if (!floating)
        {
            // Xchg overwrites its value register. SET consumes both operands, while STORE keeps the desired value
            // in a scratch until the address register becomes its result. Neither may take a local's home directly.
            const uint32_t exchange = tier0_sized(class, X86_FORM_XCHG_RM8_R8, X86_FORM_XCHG_RM16_R16, X86_FORM_XCHG_RM32_R32, X86_FORM_XCHG_RM64_R64);
            tier0_begin();
            tier0_add(tier0_rmem(exchange, BUSTER_TIER0_SOURCE_R1, BUSTER_TIER0_RM_BASE, BUSTER_TIER0_SOURCE_R2, 0, 0));
            tier0_end(BUSTER_TYPED_SET, class, BUSTER_TIER0_VARIANT_ATOMIC, 0);
            tier0_begin();
            tier0_add(tier0_rr(X86_FORM_MOV_R64_RM64, BUSTER_TIER0_SOURCE_R0, BUSTER_TIER0_SOURCE_R1));
            tier0_add(tier0_rmem(exchange, BUSTER_TIER0_SOURCE_R1, BUSTER_TIER0_RM_BASE, BUSTER_TIER0_SOURCE_R2, 0, 0));
            tier0_add(tier0_rr(X86_FORM_MOV_R64_RM64, BUSTER_TIER0_SOURCE_R2, BUSTER_TIER0_SOURCE_R0));
            tier0_end(BUSTER_TYPED_STORE, class, BUSTER_TIER0_VARIANT_ATOMIC, 0);
        }
        const uint32_t store_imm = tier0_sized(class, X86_FORM_MOV_RM8_IMM8, X86_FORM_MOV_RM16_IMM16, X86_FORM_MOV_RM32_IMM32, X86_FORM_MOV_RM64_IMM32);
        if (!floating)
        {
            tier0_begin();
            tier0_holes_from(1, no, no);
            tier0_add(tier0_with_k(tier0_rmem(store_imm, BUSTER_TIER0_SOURCE_NONE, BUSTER_TIER0_RM_BASE, BUSTER_TIER0_SOURCE_R1, 0, 0), 0));
            tier0_end(BUSTER_TYPED_SET, class, BUSTER_TIER0_VARIANT_CONST, 0);
            for (uint32_t s = 0; s < 4; s += 1)
            {
                tier0_begin();
                tier0_holes_from(1, no, no);
                tier0_add(tier0_with_k(tier0_rmem(store_imm, BUSTER_TIER0_SOURCE_NONE, BUSTER_TIER0_RM_BASE_INDEX, BUSTER_TIER0_SOURCE_R2, BUSTER_TIER0_SOURCE_R1, s), 0));
                tier0_end(BUSTER_TYPED_SET, class, BUSTER_TIER0_VARIANT_INDEX_CONST(s), 0);
            }
        }
        // A home's value into memory: straight from an XMM or general register home, or through the scratch.
        const uint8_t scratch = floating ? BUSTER_TIER0_SOURCE_X0 : BUSTER_TIER0_SOURCE_R0;
        for (uint32_t address = 0; address < 6; address += 1)
        {
            // 0: [R1]; 1 to 4: [R2 + R1 * 2^(address - 1)]; 5: [R1 + K].
            const uint32_t variant = address == 0 ? BUSTER_TIER0_VARIANT_HOME : address == 5 ? BUSTER_TIER0_VARIANT_OFFSET_HOME : BUSTER_TIER0_VARIANT_INDEX_HOME(address - 1);
            const uint8_t rm_kind = address == 0 ? BUSTER_TIER0_RM_BASE : address == 5 ? BUSTER_TIER0_RM_BASE_K : BUSTER_TIER0_RM_BASE_INDEX;
            const uint8_t base = address == 0 || address == 5 ? BUSTER_TIER0_SOURCE_R1 : BUSTER_TIER0_SOURCE_R2;
            const uint32_t k_offset = address == 5 ? 3 : no;
            BUSTER_TIER0_HOME_CASES(BUSTER_TYPED_SET, class, variant, k_offset, 1, {
                (void)b_register;
                if (address == 5)
                {
                    tier0_builder.current.k_scale = 2;
                }
                if (!a_register)
                {
                    tier0_add(tier0_home_load(class, scratch, BUSTER_TIER0_RM_HOME_A, false));
                }
                tier0_add(tier0_rmem(tier0_store_form(class), a_register ? BUSTER_TIER0_SOURCE_A : scratch, rm_kind, base, BUSTER_TIER0_SOURCE_R1,
                                     address >= 1 && address <= 4 ? address - 1 : 0));
            });
        }
        // STORE_LOCAL and SET_LOCAL: the value into the local's home, from a register, a constant or another home.
        BUSTER_TIER0_HOME_CASES(BUSTER_TYPED_STORE_LOCAL, class, BUSTER_TIER0_VARIANT_PLAIN, no, no, {
            (void)a_register;
            tier0_add(tier0_home_store(class, BUSTER_TIER0_RM_HOME_B, b_register, last));
        });
        BUSTER_TIER0_HOME_CASES(BUSTER_TYPED_SET_LOCAL, class, BUSTER_TIER0_VARIANT_PLAIN, no, no, {
            (void)a_register;
            tier0_add(tier0_home_store(class, BUSTER_TIER0_RM_HOME_B, b_register, last));
        });
        if (!floating)
        {
            tier0_begin();
            tier0_holes_from(1, no, no);
            tier0_add(tier0_with_k(tier0_r(tier0_wide(class, X86_FORM_MOV_RM32_IMM32, X86_FORM_MOV_RM64_IMM32), BUSTER_TIER0_SOURCE_R0), 0));
            tier0_add(tier0_rh(tier0_store_form(class), BUSTER_TIER0_SOURCE_R0, BUSTER_TIER0_RM_HOME_B));
            tier0_end(BUSTER_TYPED_STORE_LOCAL, class, BUSTER_TIER0_VARIANT_CONST, 0);
            tier0_begin();
            tier0_holes_from(1, no, no);
            tier0_add(tier0_with_k(tier0_rh(store_imm, BUSTER_TIER0_SOURCE_NONE, BUSTER_TIER0_RM_HOME_B), 0));
            tier0_end(BUSTER_TYPED_SET_LOCAL, class, BUSTER_TIER0_VARIANT_CONST, 0);
        }
        BUSTER_TIER0_HOME_CASES(BUSTER_TYPED_STORE_LOCAL, class, BUSTER_TIER0_VARIANT_HOME, no, 1, {
            tier0_add(tier0_home_load(class, top, BUSTER_TIER0_RM_HOME_A, a_register));
            tier0_add(tier0_home_store(class, BUSTER_TIER0_RM_HOME_B, b_register, top));
        });
        BUSTER_TIER0_HOME_CASES(BUSTER_TYPED_SET_LOCAL, class, BUSTER_TIER0_VARIANT_HOME, no, 1, {
            if (b_register)
            {
                Tier0RecordSpec copy = tier0_home_load(class, BUSTER_TIER0_SOURCE_B, BUSTER_TIER0_RM_HOME_A, a_register);
                tier0_add(copy);
            }
            else if (a_register)
            {
                tier0_add(tier0_home_store(class, BUSTER_TIER0_RM_HOME_B, false, BUSTER_TIER0_SOURCE_A));
            }
            else
            {
                tier0_add(tier0_home_load(class, top, BUSTER_TIER0_RM_HOME_A, false));
                tier0_add(tier0_home_store(class, BUSTER_TIER0_RM_HOME_B, false, top));
            }
        });
        // STORE_GLOBAL and SET_GLOBAL: the same into [rip + symbol].
        tier0_begin();
        tier0_add(tier0_rrip(tier0_store_form(class), last));
        tier0_end(BUSTER_TYPED_STORE_GLOBAL, class, BUSTER_TIER0_VARIANT_PLAIN, 0);
        tier0_begin();
        tier0_add(tier0_rrip(tier0_store_form(class), last));
        tier0_end(BUSTER_TYPED_SET_GLOBAL, class, BUSTER_TIER0_VARIANT_PLAIN, 0);
        if (!floating)
        {
            tier0_begin();
            tier0_holes_from(1, no, no);
            tier0_add(tier0_with_k(tier0_r(tier0_wide(class, X86_FORM_MOV_RM32_IMM32, X86_FORM_MOV_RM64_IMM32), BUSTER_TIER0_SOURCE_R0), 0));
            tier0_add(tier0_rrip(tier0_store_form(class), BUSTER_TIER0_SOURCE_R0));
            tier0_end(BUSTER_TYPED_STORE_GLOBAL, class, BUSTER_TIER0_VARIANT_CONST, 0);
            tier0_begin();
            tier0_holes_from(1, no, no);
            tier0_add(tier0_with_k(tier0_rrip(store_imm, BUSTER_TIER0_SOURCE_NONE), 0));
            tier0_end(BUSTER_TYPED_SET_GLOBAL, class, BUSTER_TIER0_VARIANT_CONST, 0);
        }
        BUSTER_TIER0_HOME_CASES(BUSTER_TYPED_SET_GLOBAL, class, BUSTER_TIER0_VARIANT_HOME, no, 1, {
            (void)b_register;
            if (!a_register)
            {
                tier0_add(tier0_home_load(class, top, BUSTER_TIER0_RM_HOME_A, false));
            }
            tier0_add(tier0_rrip(tier0_store_form(class), a_register ? BUSTER_TIER0_SOURCE_A : top));
        });
        BUSTER_TIER0_HOME_CASES(BUSTER_TYPED_STORE_GLOBAL, class, BUSTER_TIER0_VARIANT_HOME, no, 1, {
            (void)b_register;
            tier0_add(tier0_home_load(class, top, BUSTER_TIER0_RM_HOME_A, a_register));
            tier0_add(tier0_rrip(tier0_store_form(class), top));
        });
        // GLOBAL, STORE_GLOBAL and SET_GLOBAL of a symbol the access column reaches otherwise: through its GOT slot, its
        // address into R0 and the access through it; a thread-local of the image's at fs:[its offset]; and one through
        // its GOT slot, its offset into R0 and the access at fs:[R0]. R0 is free above the operand, as it is beside a
        // floating one. They take no fused local or constant, whose value would need a register besides R0. A constant
        // stored through the GOT as an immediate would, but its properties would be a row past the vector fusion's
        // sixteen (tier0_build_vector_tables), which every function's lookups would pay for.
        tier0_begin();
        tier0_add(tier0_rslot(BUSTER_TIER0_SOURCE_R0, BUSTER_LINK_FIXUP_LOAD_GOT));
        tier0_add(tier0_rmem(tier0_value_load_form(class), top, BUSTER_TIER0_RM_BASE, BUSTER_TIER0_SOURCE_R0, 0, 0));
        tier0_end(BUSTER_TIER0_KIND_GOT, class, BUSTER_TIER0_VARIANT_PLAIN, 0);
        tier0_begin();
        tier0_add(tier0_rtls(tier0_value_load_form(class), top));
        tier0_end(BUSTER_TIER0_KIND_LOCAL_EXEC, class, BUSTER_TIER0_VARIANT_PLAIN, 0);
        tier0_begin();
        tier0_add(tier0_rslot(BUSTER_TIER0_SOURCE_R0, BUSTER_LINK_FIXUP_GOTTPOFF));
        tier0_add(tier0_rfs(tier0_value_load_form(class), top, BUSTER_TIER0_RM_BASE, BUSTER_TIER0_SOURCE_R0));
        tier0_end(BUSTER_TIER0_KIND_INITIAL_EXEC, class, BUSTER_TIER0_VARIANT_PLAIN, 0);
        for (uint32_t store = 2; store < 4; store += 1)
        {
            tier0_begin();
            tier0_add(tier0_rslot(BUSTER_TIER0_SOURCE_R0, BUSTER_LINK_FIXUP_LOAD_GOT));
            tier0_add(tier0_rmem(tier0_store_form(class), last, BUSTER_TIER0_RM_BASE, BUSTER_TIER0_SOURCE_R0, 0, 0));
            tier0_end(BUSTER_TIER0_KIND_GOT + store, class, BUSTER_TIER0_VARIANT_PLAIN, 0);
            tier0_begin();
            tier0_add(tier0_rtls(tier0_store_form(class), last));
            tier0_end(BUSTER_TIER0_KIND_LOCAL_EXEC + store, class, BUSTER_TIER0_VARIANT_PLAIN, 0);
            tier0_begin();
            tier0_add(tier0_rslot(BUSTER_TIER0_SOURCE_R0, BUSTER_LINK_FIXUP_GOTTPOFF));
            tier0_add(tier0_rfs(tier0_store_form(class), last, BUSTER_TIER0_RM_BASE, BUSTER_TIER0_SOURCE_R0));
            tier0_end(BUSTER_TIER0_KIND_INITIAL_EXEC + store, class, BUSTER_TIER0_VARIANT_PLAIN, 0);
        }
        // CALL: tier0_emit_deferred's.
        tier0_defer(BUSTER_TYPED_CALL, class, BUSTER_TIER0_VARIANT_PLAIN);
        // DISCARD: nothing, whatever it discards.
        for (uint32_t variant = BUSTER_TIER0_VARIANT_PLAIN; variant <= BUSTER_TIER0_VARIANT_HOME; variant += 1)
        {
            tier0_begin();
            tier0_end(BUSTER_TYPED_DISCARD, class, variant, 0);
        }
        // JUMP_VALUE: the value stays where the target's arm leaves its own.
        tier0_begin();
        tier0_add(tier0_branch(X86_FORM_JMP_REL8, BUSTER_TIER0_RECORD_BRANCH));
        tier0_end(BUSTER_TYPED_JUMP_VALUE, class, BUSTER_TIER0_VARIANT_PLAIN, 0);
        // RETURN: the value is at depth 0 (rax or xmm0); a narrow integer is extended to 32 bits, as the convention
        // has the callee do. Then the jump to the epilogue, but from the last entry.
        for (uint32_t last_entry = 0; last_entry < 2; last_entry += 1)
        {
            tier0_begin();
            if (!floating && tier0_class_bytes(class) < 4)
            {
                tier0_add(tier0_rr(tier0_load_form(class), BUSTER_TIER0_SOURCE_R1, BUSTER_TIER0_SOURCE_R1));
            }
            if (last_entry == 0)
            {
                tier0_add(tier0_branch(X86_FORM_JMP_REL8, BUSTER_TIER0_RECORD_END));
            }
            tier0_end(BUSTER_TYPED_RETURN, class, last_entry != 0 ? BUSTER_TIER0_VARIANT_LAST : BUSTER_TIER0_VARIANT_PLAIN, 0);
        }
        // Conversions to this class from every class but long double.
        for (uint32_t from = BUSTER_TYPED_CLASS_I8; from <= BUSTER_TYPED_CLASS_F64; from += 1)
        {
            for (uint32_t home = 0; home < 2; home += 1)
            {
                const bool to_floating = floating;
                const bool from_floating = tier0_class_floating(from);
                // In place on one stack; across stacks, from the operand's register (or a home) to the free one.
                uint8_t to_register = top;
                uint8_t from_register = from_floating ? BUSTER_TIER0_SOURCE_X1 : BUSTER_TIER0_SOURCE_R1;
                if (to_floating == from_floating && home == 0)
                {
                    to_register = from_register;
                }
                tier0_begin();
                tier0_holes_from(no, no, home != 0 ? 1 : no);
                const bool supported = tier0_convert_records(class, from, to_register, from_register, home != 0 ? BUSTER_TIER0_RM_HOME_A : BUSTER_TIER0_RM_REGISTER);
                if (supported)
                {
                    tier0_end(BUSTER_TYPED_CONVERT, class, from | (home != 0 ? BUSTER_TIER0_VARIANT_CONVERT_HOME : 0), 0);
                }
                if ((class == BUSTER_TYPED_CLASS_U32 || class == BUSTER_TYPED_CLASS_U64) && from_floating)
                {
                    // The native unsigned width raises invalid for every out-of-range integral part (#4271); a
                    // signed 64-bit truncation followed by narrowing does not. Selected only with AVX-512F.
                    const bool wide = class == BUSTER_TYPED_CLASS_U64;
                    const uint32_t form = from == BUSTER_TYPED_CLASS_F32 ? (wide ? X86_FORM_VCVTTSS2USI_R64_XM32 : X86_FORM_VCVTTSS2USI_R32_XM32)
                                                                       : (wide ? X86_FORM_VCVTTSD2USI_R64_XM64 : X86_FORM_VCVTTSD2USI_R32_XM64);
                    tier0_begin();
                    tier0_holes_from(no, no, home != 0 ? 1 : no);
                    tier0_add(home != 0 ? tier0_rh(form, to_register, BUSTER_TIER0_RM_HOME_A) : tier0_rr(form, to_register, from_register));
                    const uint32_t base = home != 0 ? BUSTER_TIER0_VARIANT_UNSIGNED_FLOAT_HOME : BUSTER_TIER0_VARIANT_UNSIGNED_FLOAT;
                    tier0_end(BUSTER_TYPED_CONVERT, class, base + from - BUSTER_TYPED_CLASS_F32, 0);
                }
            }
        }
    }
    // The addresses: lea from the frame or RIP-relative.
    tier0_begin();
    tier0_add(tier0_rh(X86_FORM_LEA_R64_M, BUSTER_TIER0_SOURCE_R0, BUSTER_TIER0_RM_HOME_B));
    tier0_end(BUSTER_TYPED_LOCAL_ADDRESS, BUSTER_TYPED_CLASS_U64, BUSTER_TIER0_VARIANT_PLAIN, 0);
    tier0_begin();
    tier0_add(tier0_rrip(X86_FORM_LEA_R64_M, BUSTER_TIER0_SOURCE_R0));
    tier0_end(BUSTER_TYPED_GLOBAL_ADDRESS, BUSTER_TYPED_CLASS_U64, BUSTER_TIER0_VARIANT_PLAIN, 0);
    // A symbol's address from its GOT slot; a thread-local's, the thread pointer (which fs:[0] holds) plus its offset, as
    // a TPOFF32 immediate or from its GOT slot.
    tier0_begin();
    tier0_add(tier0_rslot(BUSTER_TIER0_SOURCE_R0, BUSTER_LINK_FIXUP_LOAD_GOT));
    tier0_end(BUSTER_TIER0_KIND_GOT + 1, BUSTER_TYPED_CLASS_U64, BUSTER_TIER0_VARIANT_PLAIN, 0);
    tier0_begin();
    tier0_add(tier0_rfs(X86_FORM_MOV_R64_RM64, BUSTER_TIER0_SOURCE_R0, BUSTER_TIER0_RM_ABSOLUTE, BUSTER_TIER0_SOURCE_NONE));
    Tier0RecordSpec offset = tier0_with_immediate(tier0_r(X86_FORM_ADD_RM64_IMM32, BUSTER_TIER0_SOURCE_R0), 0, 0);
    offset.flags |= BUSTER_TIER0_RECORD_FIXUP;
    offset.fixup_kind = BUSTER_LINK_FIXUP_TPOFF32;
    offset.fixup_field = X86_FIXUP_IMMEDIATE;
    tier0_add(offset);
    tier0_end(BUSTER_TIER0_KIND_LOCAL_EXEC + 1, BUSTER_TYPED_CLASS_U64, BUSTER_TIER0_VARIANT_PLAIN, 0);
    tier0_begin();
    tier0_add(tier0_rslot(BUSTER_TIER0_SOURCE_R0, BUSTER_LINK_FIXUP_GOTTPOFF));
    tier0_add(tier0_rfs(X86_FORM_ADD_R64_RM64, BUSTER_TIER0_SOURCE_R0, BUSTER_TIER0_RM_ABSOLUTE, BUSTER_TIER0_SOURCE_NONE));
    tier0_end(BUSTER_TIER0_KIND_INITIAL_EXEC + 1, BUSTER_TYPED_CLASS_U64, BUSTER_TIER0_VARIANT_PLAIN, 0);
    // JUMP.
    tier0_begin();
    tier0_add(tier0_branch(X86_FORM_JMP_REL8, BUSTER_TIER0_RECORD_BRANCH));
    tier0_end(BUSTER_TYPED_JUMP, BUSTER_TYPED_CLASS_VOID, BUSTER_TIER0_VARIANT_PLAIN, 0);
    // JUMP_INDIRECT: to the address in the operand's register, without a fused operand, which would make it a jump through
    // memory.
    tier0_begin();
    tier0_add(tier0_r(X86_FORM_JMP_RM64, BUSTER_TIER0_SOURCE_R1));
    tier0_end(BUSTER_TYPED_JUMP_INDIRECT, BUSTER_TYPED_CLASS_U64, BUSTER_TIER0_VARIANT_PLAIN, 0);
    // RETURN of nothing.
    tier0_begin();
    tier0_add(tier0_branch(X86_FORM_JMP_REL8, BUSTER_TIER0_RECORD_END));
    tier0_end(BUSTER_TYPED_RETURN, BUSTER_TYPED_CLASS_VOID, BUSTER_TIER0_VARIANT_PLAIN, 0);
    tier0_begin();
    tier0_end(BUSTER_TYPED_RETURN, BUSTER_TYPED_CLASS_VOID, BUSTER_TIER0_VARIANT_LAST, 0);
    tier0_defer(BUSTER_TYPED_CALL, BUSTER_TYPED_CLASS_VOID, BUSTER_TIER0_VARIANT_PLAIN);
    // TAIL_CALL: tier0_emit_deferred's, a call's moves and then the epilogue's release and pops, and a jump.
    tier0_defer(BUSTER_TYPED_TAIL_CALL, BUSTER_TYPED_CLASS_VOID, BUSTER_TIER0_VARIANT_PLAIN);
    // COPY: tier0_emit_deferred's, its moves by its size.
    tier0_defer(BUSTER_TYPED_COPY, BUSTER_TYPED_CLASS_VOID, BUSTER_TIER0_VARIANT_PLAIN);
    // ALLOCA, STACK_SAVE, STACK_RESTORE and FRAME_ADDRESS: tier0_emit_deferred's, which read the frame's outgoing area.
    tier0_defer(BUSTER_TYPED_ALLOCA, BUSTER_TYPED_CLASS_U64, BUSTER_TIER0_VARIANT_PLAIN);
    tier0_defer(BUSTER_TYPED_STACK_SAVE, BUSTER_TYPED_CLASS_U64, BUSTER_TIER0_VARIANT_PLAIN);
    tier0_defer(BUSTER_TYPED_STACK_RESTORE, BUSTER_TYPED_CLASS_U64, BUSTER_TIER0_VARIANT_PLAIN);
    tier0_defer(BUSTER_TYPED_FRAME_ADDRESS, BUSTER_TYPED_CLASS_U64, BUSTER_TIER0_VARIANT_PLAIN);
    // FENCE: tier0_emit_deferred's, mfence or nothing by its value (tier0_fence_records).
    tier0_defer(BUSTER_TYPED_FENCE, BUSTER_TYPED_CLASS_VOID, BUSTER_TIER0_VARIANT_PLAIN);
    // ATOMIC_RMW and ATOMIC_CAS: tier0_emit_deferred's, of each integer class (tier0_emit_atomic_rmw, tier0_emit_atomic_cas).
    for (uint32_t class = BUSTER_TYPED_CLASS_I8; class <= BUSTER_TYPED_CLASS_U64; class += 1)
    {
        tier0_defer(BUSTER_TYPED_ATOMIC_RMW, class, BUSTER_TIER0_VARIANT_PLAIN);
        tier0_defer(BUSTER_TYPED_ATOMIC_CAS, class, BUSTER_TIER0_VARIANT_PLAIN);
    }
    // Integer arithmetic, by the class it is done in.
    for (uint32_t c = 0; c < BUSTER_ARRAY_LENGTH(tier0_arithmetic_classes); c += 1)
    {
        const uint32_t class = tier0_arithmetic_classes[c];
        const uint32_t w = tier0_class_bytes(class) == 8 ? 1 : 0;
        const bool is_signed = tier0_class_signed(class);
        for (uint32_t a = 0; a < BUSTER_ARRAY_LENGTH(tier0_arithmetic); a += 1)
        {
            const Tier0Arithmetic* op = &tier0_arithmetic[a];
            tier0_begin();
            tier0_add(tier0_rr(op->r_rm[w], BUSTER_TIER0_SOURCE_R2, BUSTER_TIER0_SOURCE_R1));
            tier0_end(op->kind, class, BUSTER_TIER0_VARIANT_PLAIN, 0);
            tier0_begin();
            tier0_holes_from(1, no, no);
            tier0_add(tier0_with_k(tier0_r(op->rm_imm[w], BUSTER_TIER0_SOURCE_R1), 0));
            tier0_end(op->kind, class, BUSTER_TIER0_VARIANT_CONST, 0);
            tier0_begin();
            tier0_holes_from(no, no, 1);
            tier0_add(tier0_rh(op->r_rm[w], BUSTER_TIER0_SOURCE_R1, BUSTER_TIER0_RM_HOME_A));
            tier0_end(op->kind, class, BUSTER_TIER0_VARIANT_HOME, 0);
            // x = x op v, into the home: op x, K; or op x, v from a register home (straight), or through the scratch.
            tier0_begin();
            tier0_holes_from(2, no, no);
            tier0_add(tier0_with_k(tier0_rh(op->rm_imm[w], BUSTER_TIER0_SOURCE_NONE, BUSTER_TIER0_RM_HOME_B), 0));
            tier0_end(op->kind, class, BUSTER_TIER0_VARIANT_RMW_CONST, 0);
            BUSTER_TIER0_HOME_CASES(op->kind, class, BUSTER_TIER0_VARIANT_RMW_HOME, no, 2, {
                if (b_register)
                {
                    tier0_add(tier0_rh(op->r_rm[w], BUSTER_TIER0_SOURCE_B, BUSTER_TIER0_RM_HOME_A));
                }
                else if (a_register)
                {
                    tier0_add(tier0_rh(op->rm_r[w], BUSTER_TIER0_SOURCE_A, BUSTER_TIER0_RM_HOME_B));
                }
                else
                {
                    tier0_add(tier0_rh(tier0_wide(class, X86_FORM_MOV_R32_RM32, X86_FORM_MOV_R64_RM64), BUSTER_TIER0_SOURCE_R0, BUSTER_TIER0_RM_HOME_A));
                    tier0_add(tier0_rh(op->rm_r[w], BUSTER_TIER0_SOURCE_R0, BUSTER_TIER0_RM_HOME_B));
                }
            });
        }
        // MUL: imul r, rm; imul r, rm, imm (from a register or a home).
        const uint32_t imul = tier0_wide(class, X86_FORM_IMUL_R32_RM32, X86_FORM_IMUL_R64_RM64);
        const uint32_t imul_imm = tier0_wide(class, X86_FORM_IMUL_R32_RM32_IMM32, X86_FORM_IMUL_R64_RM64_IMM32);
        tier0_begin();
        tier0_add(tier0_rr(imul, BUSTER_TIER0_SOURCE_R2, BUSTER_TIER0_SOURCE_R1));
        tier0_end(BUSTER_TYPED_MUL, class, BUSTER_TIER0_VARIANT_PLAIN, 0);
        tier0_begin();
        tier0_holes_from(1, no, no);
        tier0_add(tier0_with_k(tier0_rr(imul_imm, BUSTER_TIER0_SOURCE_R1, BUSTER_TIER0_SOURCE_R1), 0));
        tier0_end(BUSTER_TYPED_MUL, class, BUSTER_TIER0_VARIANT_CONST, 0);
        tier0_begin();
        tier0_holes_from(no, no, 1);
        tier0_add(tier0_rh(imul, BUSTER_TIER0_SOURCE_R1, BUSTER_TIER0_RM_HOME_A));
        tier0_end(BUSTER_TYPED_MUL, class, BUSTER_TIER0_VARIANT_HOME, 0);
        tier0_begin();
        tier0_holes_from(1, no, 2);
        tier0_add(tier0_with_k(tier0_rh(imul_imm, BUSTER_TIER0_SOURCE_R0, BUSTER_TIER0_RM_HOME_A), 0));
        tier0_end(BUSTER_TYPED_MUL, class, BUSTER_TIER0_VARIANT_HOME_CONST, 0);
        // DIV and MOD: the dividend in rax (depth 0), the divisor in rcx (depth 1) or a home; rdx extended from rax (or
        // zeroed). Elsewhere, tier0_emit_deferred's.
        for (uint32_t mod = 0; mod < 2; mod += 1)
        {
            for (uint32_t home = 0; home < 2; home += 1)
            {
                tier0_begin();
                tier0_holes_from(no, no, home != 0 ? 1 : no);
                tier0_builder.current.required_depth = home != 0 ? 1 : 2;
                tier0_builder.current.clobbers = 1u << X86_REGISTER_RDX;
                if (is_signed)
                {
                    tier0_add(tier0_spec(w != 0 ? X86_FORM_CQO : X86_FORM_CDQ));
                }
                else
                {
                    tier0_add(tier0_rr(X86_FORM_XOR_R32_RM32, BUSTER_TIER0_FIXED(X86_REGISTER_RDX), BUSTER_TIER0_FIXED(X86_REGISTER_RDX)));
                }
                const uint32_t divide = is_signed ? tier0_wide(class, X86_FORM_IDIV_RM32, X86_FORM_IDIV_RM64) : tier0_wide(class, X86_FORM_DIV_RM32, X86_FORM_DIV_RM64);
                tier0_add(home != 0 ? tier0_rh(divide, BUSTER_TIER0_SOURCE_NONE, BUSTER_TIER0_RM_HOME_A) : tier0_r(divide, BUSTER_TIER0_SOURCE_R1));
                if (mod != 0)
                {
                    tier0_add(tier0_rr(tier0_wide(class, X86_FORM_MOV_R32_RM32, X86_FORM_MOV_R64_RM64), home != 0 ? BUSTER_TIER0_SOURCE_R1 : BUSTER_TIER0_SOURCE_R2,
                                       BUSTER_TIER0_FIXED(X86_REGISTER_RDX)));
                }
                tier0_end(mod != 0 ? BUSTER_TYPED_MOD : BUSTER_TYPED_DIV, class, home != 0 ? BUSTER_TIER0_VARIANT_HOME : BUSTER_TIER0_VARIANT_PLAIN, 0);
            }
        }
        // Shifts: by a constant anywhere; by cl from depth 2 (the count at depth 1, rcx), elsewhere deferred.
        for (uint32_t right = 0; right < 2; right += 1)
        {
            const uint32_t kind = right != 0 ? BUSTER_TYPED_SHR : BUSTER_TYPED_SHL;
            const uint32_t by_imm = right == 0 ? tier0_wide(class, X86_FORM_SHL_RM32_IMM8, X86_FORM_SHL_RM64_IMM8)
                                    : is_signed ? tier0_wide(class, X86_FORM_SAR_RM32_IMM8, X86_FORM_SAR_RM64_IMM8)
                                                : tier0_wide(class, X86_FORM_SHR_RM32_IMM8, X86_FORM_SHR_RM64_IMM8);
            const uint32_t by_cl = right == 0 ? tier0_wide(class, X86_FORM_SHL_RM32_CL, X86_FORM_SHL_RM64_CL)
                                   : is_signed ? tier0_wide(class, X86_FORM_SAR_RM32_CL, X86_FORM_SAR_RM64_CL)
                                               : tier0_wide(class, X86_FORM_SHR_RM32_CL, X86_FORM_SHR_RM64_CL);
            tier0_begin();
            tier0_holes_from(1, no, no);
            tier0_add(tier0_with_k(tier0_r(by_imm, BUSTER_TIER0_SOURCE_R1), 0));
            tier0_end(kind, class, BUSTER_TIER0_VARIANT_CONST, 0);
            tier0_begin();
            tier0_builder.current.required_depth = 2;
            tier0_add(tier0_r(by_cl, BUSTER_TIER0_SOURCE_R2));
            tier0_end(kind, class, BUSTER_TIER0_VARIANT_PLAIN, 0);
            tier0_begin();
            tier0_holes_from(2, no, no);
            tier0_add(tier0_with_k(tier0_rh(by_imm, BUSTER_TIER0_SOURCE_NONE, BUSTER_TIER0_RM_HOME_B), 0));
            tier0_end(kind, class, BUSTER_TIER0_VARIANT_RMW_CONST, 0);
        }
        // NEG and NOT, in place.
        tier0_begin();
        tier0_add(tier0_r(tier0_wide(class, X86_FORM_NEG_RM32, X86_FORM_NEG_RM64), BUSTER_TIER0_SOURCE_R1));
        tier0_end(BUSTER_TYPED_NEG, class, BUSTER_TIER0_VARIANT_PLAIN, 0);
        tier0_begin();
        tier0_add(tier0_r(tier0_wide(class, X86_FORM_NOT_RM32, X86_FORM_NOT_RM64), BUSTER_TIER0_SOURCE_R1));
        tier0_end(BUSTER_TYPED_NOT, class, BUSTER_TIER0_VARIANT_PLAIN, 0);
        // Compares, as a value (cmp, setcc, movzx) and as a branch's condition (cmp, jcc).
        for (uint32_t kind = BUSTER_TYPED_EQ; kind <= BUSTER_TYPED_GE; kind += 1)
        {
            const uint32_t cc = tier0_condition(kind, is_signed);
            const uint8_t live = tier0_condition_flags[cc];
            for (uint32_t variant = BUSTER_TIER0_VARIANT_PLAIN; variant <= BUSTER_TIER0_VARIANT_HOME_CONST; variant += 1)
            {
                const uint8_t result = variant == BUSTER_TIER0_VARIANT_PLAIN ? BUSTER_TIER0_SOURCE_R2
                                       : variant == BUSTER_TIER0_VARIANT_HOME_CONST ? BUSTER_TIER0_SOURCE_R0
                                                                                     : BUSTER_TIER0_SOURCE_R1;
                tier0_begin();
                tier0_compare_holes(variant, 0);
                tier0_add(tier0_compare_record(class, variant, live));
                tier0_add(tier0_r(tier0_setcc[cc], result));
                tier0_add(tier0_rr(X86_FORM_MOVZX_R32_RM8, result, result));
                tier0_end(kind, class, variant, 0);
                // As a branch's condition, right before the branch.
                for (uint32_t when = 0; when < 2; when += 1)
                {
                    tier0_begin();
                    tier0_compare_holes(variant, 1);
                    tier0_add(tier0_compare_record(class, variant, live));
                    tier0_add(tier0_branch(tier0_jcc_rel8[when != 0 ? cc : cc ^ 1], BUSTER_TIER0_RECORD_BRANCH));
                    tier0_end(kind, class, (when != 0 ? BUSTER_TIER0_VARIANT_BRANCH_TRUE : BUSTER_TIER0_VARIANT_BRANCH_FALSE) + variant, 0);
                }
                // As a branch's condition behind its tests against zero (#2877): the flags alone.
                tier0_begin();
                tier0_compare_holes(variant, 0);
                tier0_add(tier0_compare_record(class, variant, live));
                tier0_end(kind, class, BUSTER_TIER0_VARIANT_FLAGS + variant, 0);
            }
            const uint32_t cmp_r_rm = tier0_wide(class, X86_FORM_CMP_R32_RM32, X86_FORM_CMP_R64_RM64);
            const uint32_t cmp_rm_r = tier0_wide(class, X86_FORM_CMP_RM32_R32, X86_FORM_CMP_RM64_R64);
            const uint32_t load = tier0_wide(class, X86_FORM_MOV_R32_RM32, X86_FORM_MOV_R64_RM64);
            // Two locals: cmp x, y with x (B) or y (A) a register, or through the scratch, as a value, as a branch and as
            // the flags alone.
            for (uint32_t context = 0; context < 4; context += 1)
            {
                const uint32_t shift = context == 1 || context == 2 ? 1 : 0;
                const bool when = context == 2;
                const uint32_t variant = context == 0 ? BUSTER_TIER0_VARIANT_HOME_HOME
                                         : context == 1 ? BUSTER_TIER0_VARIANT_BRANCH_FALSE + BUSTER_TIER0_VARIANT_HOME_HOME
                                         : context == 2 ? BUSTER_TIER0_VARIANT_BRANCH_TRUE + BUSTER_TIER0_VARIANT_HOME_HOME
                                                        : BUSTER_TIER0_VARIANT_FLAGS + BUSTER_TIER0_VARIANT_HOME_HOME;
                BUSTER_TIER0_HOME_CASES(kind, class, variant, no, 1 + shift, {
                    tier0_builder.current.b_offset = (uint8_t)(2 + shift);
                    Tier0RecordSpec compare = tier0_rh(cmp_r_rm, BUSTER_TIER0_SOURCE_B, BUSTER_TIER0_RM_HOME_A);
                    if (!b_register && a_register)
                    {
                        compare = tier0_rh(cmp_rm_r, BUSTER_TIER0_SOURCE_A, BUSTER_TIER0_RM_HOME_B);
                    }
                    else if (!b_register)
                    {
                        tier0_add(tier0_rh(load, BUSTER_TIER0_SOURCE_R0, BUSTER_TIER0_RM_HOME_B));
                        compare = tier0_rh(cmp_r_rm, BUSTER_TIER0_SOURCE_R0, BUSTER_TIER0_RM_HOME_A);
                    }
                    compare.live = live;
                    tier0_add(compare);
                    if (context == 0)
                    {
                        tier0_add(tier0_r(tier0_setcc[cc], BUSTER_TIER0_SOURCE_R0));
                        tier0_add(tier0_rr(X86_FORM_MOVZX_R32_RM8, BUSTER_TIER0_SOURCE_R0, BUSTER_TIER0_SOURCE_R0));
                    }
                    else if (context != 3)
                    {
                        tier0_add(tier0_branch(tier0_jcc_rel8[when ? cc : cc ^ 1], BUSTER_TIER0_RECORD_BRANCH));
                    }
                });
            }
            // The branch behind the tests of a compare that left the flags: the jump alone.
            for (uint32_t when = 0; when < 2; when += 1)
            {
                tier0_begin();
                tier0_add(tier0_branch(tier0_jcc_rel8[when != 0 ? cc : cc ^ 1], BUSTER_TIER0_RECORD_BRANCH));
                tier0_end(kind, class, when != 0 ? BUSTER_TIER0_VARIANT_JUMP_TRUE : BUSTER_TIER0_VARIANT_JUMP_FALSE, 0);
            }
        }
    }
    // Branches on a value: test it (or compare a home with 0), then je or jne.
    for (uint32_t class = BUSTER_TYPED_CLASS_I8; class <= BUSTER_TYPED_CLASS_U64; class += 1)
    {
        const uint32_t test = tier0_sized(class, X86_FORM_TEST_RM8_R8, X86_FORM_TEST_RM16_R16, X86_FORM_TEST_RM32_R32, X86_FORM_TEST_RM64_R64);
        const uint32_t compare = tier0_sized(class, X86_FORM_CMP_RM8_IMM8, X86_FORM_CMP_RM16_IMM16, X86_FORM_CMP_RM32_IMM32, X86_FORM_CMP_RM64_IMM32);
        for (uint32_t when = 0; when < 2; when += 1)
        {
            const uint32_t kind = when != 0 ? BUSTER_TYPED_BRANCH_TRUE : BUSTER_TYPED_BRANCH_FALSE;
            const uint32_t jump = when != 0 ? X86_FORM_JNE_REL8 : X86_FORM_JE_REL8;
            tier0_begin();
            tier0_add(tier0_rr(test, BUSTER_TIER0_SOURCE_R1, BUSTER_TIER0_SOURCE_R1));
            tier0_add(tier0_branch(jump, BUSTER_TIER0_RECORD_BRANCH));
            tier0_end(kind, class, BUSTER_TIER0_VARIANT_PLAIN, 0);
            tier0_begin();
            tier0_holes_from(no, no, 1);
            Tier0RecordSpec zero = tier0_with_immediate(tier0_rh(compare, BUSTER_TIER0_SOURCE_NONE, BUSTER_TIER0_RM_HOME_A), 0, 0);
            zero.flags |= BUSTER_TIER0_RECORD_CHOICE;
            zero.live = BUSTER_X86_FLAG_ZF;
            tier0_add(zero);
            tier0_add(tier0_branch(jump, BUSTER_TIER0_RECORD_BRANCH));
            tier0_end(kind, class, BUSTER_TIER0_VARIANT_HOME, 0);
        }
    }
    // Pointer addition: lea for the four SIB scales, imul and add for another, add for a constant index.
    for (uint32_t s = 0; s < 4; s += 1)
    {
        tier0_begin();
        tier0_add(tier0_rmem(X86_FORM_LEA_R64_M, BUSTER_TIER0_SOURCE_R2, BUSTER_TIER0_RM_BASE_INDEX, BUSTER_TIER0_SOURCE_R2, BUSTER_TIER0_SOURCE_R1, s));
        tier0_end(BUSTER_TYPED_PTR_ADD, BUSTER_TYPED_CLASS_U64, BUSTER_TIER0_VARIANT_INDEX(s), 0);
    }
    tier0_begin();
    tier0_holes_from(0, no, no);
    tier0_add(tier0_with_k(tier0_rr(X86_FORM_IMUL_R64_RM64_IMM32, BUSTER_TIER0_SOURCE_R1, BUSTER_TIER0_SOURCE_R1), 0));
    tier0_add(tier0_rr(X86_FORM_ADD_R64_RM64, BUSTER_TIER0_SOURCE_R2, BUSTER_TIER0_SOURCE_R1));
    tier0_end(BUSTER_TYPED_PTR_ADD, BUSTER_TYPED_CLASS_U64, BUSTER_TIER0_VARIANT_PLAIN, 0);
    // A size past the imm32 (which imul sign-extends): in R0, as a constant is (the choice pass shortens the mov), then
    // the 64-bit imul.
    tier0_begin();
    tier0_holes_from(0, no, no);
    tier0_add(tier0_with_k(tier0_r(X86_FORM_MOV_RM64_IMM32, BUSTER_TIER0_SOURCE_R0), 0));
    tier0_add(tier0_rr(X86_FORM_IMUL_R64_RM64, BUSTER_TIER0_SOURCE_R1, BUSTER_TIER0_SOURCE_R0));
    tier0_add(tier0_rr(X86_FORM_ADD_R64_RM64, BUSTER_TIER0_SOURCE_R2, BUSTER_TIER0_SOURCE_R1));
    tier0_end(BUSTER_TYPED_PTR_ADD, BUSTER_TYPED_CLASS_U64, BUSTER_TIER0_VARIANT_WIDE_SCALE, 0);
    tier0_begin();
    tier0_holes_from(1, 0, no);
    tier0_add(tier0_with_k(tier0_r(X86_FORM_ADD_RM64_IMM32, BUSTER_TIER0_SOURCE_R1), 0));
    tier0_end(BUSTER_TYPED_PTR_ADD, BUSTER_TYPED_CLASS_U64, BUSTER_TIER0_VARIANT_CONST, 0);
    // Floating arithmetic, compares as values (cmpsd's predicate, its mask's low bit), NEG.
    for (uint32_t class = BUSTER_TYPED_CLASS_F32; class <= BUSTER_TYPED_CLASS_F64; class += 1)
    {
        static const uint8_t kinds[4] = { BUSTER_TYPED_ADD, BUSTER_TYPED_SUB, BUSTER_TYPED_MUL, BUSTER_TYPED_DIV };
        const uint32_t singles[4] = { X86_FORM_ADDSS_X_XM32, X86_FORM_SUBSS_X_XM32, X86_FORM_MULSS_X_XM32, X86_FORM_DIVSS_X_XM32 };
        const uint32_t doubles[4] = { X86_FORM_ADDSD_X_XM64, X86_FORM_SUBSD_X_XM64, X86_FORM_MULSD_X_XM64, X86_FORM_DIVSD_X_XM64 };
        for (uint32_t k = 0; k < 4; k += 1)
        {
            const uint32_t form = tier0_sse(class, singles[k], doubles[k]);
            tier0_begin();
            tier0_add(tier0_rr(form, BUSTER_TIER0_SOURCE_X2, BUSTER_TIER0_SOURCE_X1));
            tier0_end(kinds[k], class, BUSTER_TIER0_VARIANT_PLAIN, 0);
            tier0_begin();
            tier0_holes_from(no, no, 1);
            tier0_add(tier0_rh(form, BUSTER_TIER0_SOURCE_X1, BUSTER_TIER0_RM_HOME_A));
            tier0_end(kinds[k], class, BUSTER_TIER0_VARIANT_HOME, 0);
        }
        const uint32_t cmp = tier0_sse(class, X86_FORM_CMPSS_X_XM32_IMM8, X86_FORM_CMPSD_X_XM64_IMM8);
        for (uint32_t kind = BUSTER_TYPED_EQ; kind <= BUSTER_TYPED_GE; kind += 1)
        {
            // EQ_OQ, NEQ_UQ, LT_OS and LE_OS; GT and GE as LT and LE with the operands swapped.
            static const uint8_t predicates[6] = { 0, 4, 1, 2, 1, 2 };
            const bool swapped = kind == BUSTER_TYPED_GT || kind == BUSTER_TYPED_GE;
            const uint8_t into = swapped ? BUSTER_TIER0_SOURCE_X1 : BUSTER_TIER0_SOURCE_X2;
            tier0_begin();
            tier0_add(tier0_with_immediate(tier0_rr(cmp, into, swapped ? BUSTER_TIER0_SOURCE_X2 : BUSTER_TIER0_SOURCE_X1), predicates[kind - BUSTER_TYPED_EQ], 0));
            tier0_add(tier0_rr(X86_FORM_MOVD_RM32_X, into, BUSTER_TIER0_SOURCE_R0));
            tier0_add(tier0_with_immediate(tier0_r(X86_FORM_AND_RM32_IMM8, BUSTER_TIER0_SOURCE_R0), 1, 0));
            tier0_end(kind, class, BUSTER_TIER0_VARIANT_PLAIN, 0);
            if (!swapped)
            {
                tier0_begin();
                tier0_holes_from(no, no, 1);
                tier0_add(tier0_with_immediate(tier0_rh(cmp, BUSTER_TIER0_SOURCE_X1, BUSTER_TIER0_RM_HOME_A), predicates[kind - BUSTER_TYPED_EQ], 0));
                tier0_add(tier0_rr(X86_FORM_MOVD_RM32_X, BUSTER_TIER0_SOURCE_X1, BUSTER_TIER0_SOURCE_R0));
                tier0_add(tier0_with_immediate(tier0_r(X86_FORM_AND_RM32_IMM8, BUSTER_TIER0_SOURCE_R0), 1, 0));
                tier0_end(kind, class, BUSTER_TIER0_VARIANT_HOME, 0);
            }
        }
        // NEG flips the sign bit: the mask through a general register into the free XMM register, then xorps.
        tier0_begin();
        if (class == BUSTER_TYPED_CLASS_F32)
        {
            tier0_add(tier0_with_immediate(tier0_r(X86_FORM_MOV_R32_IMM32, BUSTER_TIER0_SOURCE_R0), INT32_MIN, 0));
            tier0_add(tier0_rr(X86_FORM_MOVD_X_RM32, BUSTER_TIER0_SOURCE_X0, BUSTER_TIER0_SOURCE_R0));
        }
        else
        {
            tier0_add(tier0_with_immediate(tier0_r(X86_FORM_MOV_R64_IMM64, BUSTER_TIER0_SOURCE_R0), 0, INT32_MIN));
            tier0_add(tier0_rr(X86_FORM_MOVQ_X_RM64, BUSTER_TIER0_SOURCE_X0, BUSTER_TIER0_SOURCE_R0));
        }
        tier0_add(tier0_rr(X86_FORM_XORPS_X_XM128, BUSTER_TIER0_SOURCE_X1, BUSTER_TIER0_SOURCE_X0));
        tier0_end(BUSTER_TYPED_NEG, class, BUSTER_TIER0_VARIANT_PLAIN, 0);
    }
    // Conversions between U64 and the floating classes: tier0_emit_u64_convert's, from the operand's register alone (no
    // home's variant, so that no local fuses into one).
    tier0_defer(BUSTER_TYPED_CONVERT, BUSTER_TYPED_CLASS_F32, BUSTER_TYPED_CLASS_U64);
    tier0_defer(BUSTER_TYPED_CONVERT, BUSTER_TYPED_CLASS_F64, BUSTER_TYPED_CLASS_U64);
    tier0_defer(BUSTER_TYPED_CONVERT, BUSTER_TYPED_CLASS_U64, BUSTER_TYPED_CLASS_F32);
    tier0_defer(BUSTER_TYPED_CONVERT, BUSTER_TYPED_CLASS_U64, BUSTER_TYPED_CLASS_F64);
    // Long double: every entry tier0_emit_x87's, its values in their depths' slots, but those that make no records of
    // their own: DISCARD (nothing), JUMP_VALUE (the value stays in its slot, which the target's depth names too) and
    // RETURN (the epilogue loads st0 from slot 0). Each is its key's plain variant alone, so that no entry fuses into
    // one and the vector fusion's property rows stay as they are.
    static const uint8_t x87_kinds[] = {
        BUSTER_TYPED_CONST, BUSTER_TYPED_DUP, BUSTER_TYPED_NEG, BUSTER_TYPED_LOAD, BUSTER_TYPED_STORE, BUSTER_TYPED_SET, BUSTER_TYPED_ADD,
        BUSTER_TYPED_SUB,   BUSTER_TYPED_MUL, BUSTER_TYPED_DIV, BUSTER_TYPED_EQ,   BUSTER_TYPED_NE,    BUSTER_TYPED_LT,  BUSTER_TYPED_LE,
        BUSTER_TYPED_GT,    BUSTER_TYPED_GE,  BUSTER_TYPED_CALL,
        BUSTER_TYPED_LOCAL, BUSTER_TYPED_STORE_LOCAL, BUSTER_TYPED_SET_LOCAL,
    };
    for (uint32_t k = 0; k < BUSTER_ARRAY_LENGTH(x87_kinds); k += 1)
    {
        tier0_defer(x87_kinds[k], BUSTER_TYPED_CLASS_F80, BUSTER_TIER0_VARIANT_PLAIN);
    }
    for (uint32_t other = BUSTER_TYPED_CLASS_I8; other <= BUSTER_TYPED_CLASS_F80; other += 1)
    {
        tier0_defer(BUSTER_TYPED_CONVERT, BUSTER_TYPED_CLASS_F80, other);
        if (other != BUSTER_TYPED_CLASS_F80)
        {
            tier0_defer(BUSTER_TYPED_CONVERT, other, BUSTER_TYPED_CLASS_F80);
        }
    }
    tier0_begin();
    tier0_end(BUSTER_TYPED_DISCARD, BUSTER_TYPED_CLASS_F80, BUSTER_TIER0_VARIANT_PLAIN, 0);
    tier0_begin();
    tier0_add(tier0_branch(X86_FORM_JMP_REL8, BUSTER_TIER0_RECORD_BRANCH));
    tier0_end(BUSTER_TYPED_JUMP_VALUE, BUSTER_TYPED_CLASS_F80, BUSTER_TIER0_VARIANT_PLAIN, 0);
    tier0_begin();
    tier0_add(tier0_branch(X86_FORM_JMP_REL8, BUSTER_TIER0_RECORD_END));
    tier0_end(BUSTER_TYPED_RETURN, BUSTER_TYPED_CLASS_F80, BUSTER_TIER0_VARIANT_PLAIN, 0);
    tier0_begin();
    tier0_end(BUSTER_TYPED_RETURN, BUSTER_TYPED_CLASS_F80, BUSTER_TIER0_VARIANT_LAST, 0);
    // The 128-bit integers: every entry tier0_emit_int128's, as long double's are, but DISCARD and JUMP_VALUE, whose
    // values stay in their slots. Each is its key's plain variant alone, but the shifts, which take a constant count: no
    // other constant or local fuses into one.
    static const uint8_t int128_kinds[] = {
        BUSTER_TYPED_CONST, BUSTER_TYPED_DUP, BUSTER_TYPED_NEG, BUSTER_TYPED_NOT, BUSTER_TYPED_LOAD, BUSTER_TYPED_STORE, BUSTER_TYPED_SET,
        BUSTER_TYPED_ADD,   BUSTER_TYPED_SUB, BUSTER_TYPED_MUL, BUSTER_TYPED_AND, BUSTER_TYPED_OR,   BUSTER_TYPED_XOR,   BUSTER_TYPED_SHL,
        BUSTER_TYPED_SHR,   BUSTER_TYPED_EQ,  BUSTER_TYPED_NE,  BUSTER_TYPED_LT,  BUSTER_TYPED_LE,   BUSTER_TYPED_GT,    BUSTER_TYPED_GE,
        BUSTER_TYPED_LOCAL, BUSTER_TYPED_STORE_LOCAL, BUSTER_TYPED_SET_LOCAL,
    };
    for (uint32_t class = BUSTER_TYPED_CLASS_I128; class <= BUSTER_TYPED_CLASS_U128; class += 1)
    {
        for (uint32_t k = 0; k < BUSTER_ARRAY_LENGTH(int128_kinds); k += 1)
        {
            tier0_defer(int128_kinds[k], class, BUSTER_TIER0_VARIANT_PLAIN);
        }
        for (uint32_t other = BUSTER_TYPED_CLASS_I8; other <= BUSTER_TYPED_CLASS_U64; other += 1)
        {
            tier0_defer(BUSTER_TYPED_CONVERT, class, other);
            tier0_defer(BUSTER_TYPED_CONVERT, other, class);
        }
        tier0_defer(BUSTER_TYPED_CONVERT, class, BUSTER_TYPED_CLASS_I128);
        tier0_defer(BUSTER_TYPED_CONVERT, class, BUSTER_TYPED_CLASS_U128);
        // A shift by a constant count (#1397): the count's CONST absorbed, its value the shifts' immediate.
        tier0_defer(BUSTER_TYPED_SHL, class, BUSTER_TIER0_VARIANT_CONST);
        tier0_defer(BUSTER_TYPED_SHR, class, BUSTER_TIER0_VARIANT_CONST);
        tier0_begin();
        tier0_end(BUSTER_TYPED_DISCARD, class, BUSTER_TIER0_VARIANT_PLAIN, 0);
        tier0_begin();
        tier0_add(tier0_branch(X86_FORM_JMP_REL8, BUSTER_TIER0_RECORD_BRANCH));
        tier0_end(BUSTER_TYPED_JUMP_VALUE, class, BUSTER_TIER0_VARIANT_PLAIN, 0);
    }
    // Vectors: every entry tier0_emit_vector's, as the memory classes' are, but DISCARD and JUMP_VALUE, whose values stay
    // in their slots; and the machine operations of every result class. A unary row can share a register with its
    // adjacent LOAD and SET (tier0_operation_effects).
    static const uint8_t vector_kinds[] = {
        BUSTER_TYPED_CONST, BUSTER_TYPED_DUP, BUSTER_TYPED_LOAD, BUSTER_TYPED_STORE, BUSTER_TYPED_SET, BUSTER_TYPED_LOCAL, BUSTER_TYPED_STORE_LOCAL,
        BUSTER_TYPED_SET_LOCAL,
    };
    for (uint32_t k = 0; k < BUSTER_ARRAY_LENGTH(vector_kinds); k += 1)
    {
        tier0_defer(vector_kinds[k], BUSTER_TYPED_CLASS_VECTOR, BUSTER_TIER0_VARIANT_PLAIN);
    }
    tier0_begin();
    tier0_end(BUSTER_TYPED_DISCARD, BUSTER_TYPED_CLASS_VECTOR, BUSTER_TIER0_VARIANT_PLAIN, 0);
    tier0_begin();
    tier0_add(tier0_branch(X86_FORM_JMP_REL8, BUSTER_TIER0_RECORD_BRANCH));
    tier0_end(BUSTER_TYPED_JUMP_VALUE, BUSTER_TYPED_CLASS_VECTOR, BUSTER_TIER0_VARIANT_PLAIN, 0);
    // Masks (#179): every entry tier0_emit_mask's, as the vectors' are, but DISCARD and JUMP_VALUE, whose values stay at
    // their depths' places, and the conversions to and from the integer classes. No constant, local or address fuses
    // into one.
    static const uint8_t mask_kinds[] = {
        BUSTER_TYPED_DUP, BUSTER_TYPED_LOAD, BUSTER_TYPED_STORE, BUSTER_TYPED_SET, BUSTER_TYPED_LOCAL, BUSTER_TYPED_STORE_LOCAL,
        BUSTER_TYPED_SET_LOCAL, BUSTER_TYPED_AND, BUSTER_TYPED_OR, BUSTER_TYPED_XOR, BUSTER_TYPED_NOT,
    };
    for (uint32_t k = 0; k < BUSTER_ARRAY_LENGTH(mask_kinds); k += 1)
    {
        tier0_defer(mask_kinds[k], BUSTER_TYPED_CLASS_MASK, BUSTER_TIER0_VARIANT_PLAIN);
    }
    for (uint32_t class = BUSTER_TYPED_CLASS_I8; class <= BUSTER_TYPED_CLASS_U64; class += 1)
    {
        tier0_defer(BUSTER_TYPED_CONVERT, BUSTER_TYPED_CLASS_MASK, class);
        tier0_defer(BUSTER_TYPED_CONVERT, class, BUSTER_TYPED_CLASS_MASK);
    }
    tier0_begin();
    tier0_end(BUSTER_TYPED_DISCARD, BUSTER_TYPED_CLASS_MASK, BUSTER_TIER0_VARIANT_PLAIN, 0);
    tier0_begin();
    tier0_add(tier0_branch(X86_FORM_JMP_REL8, BUSTER_TIER0_RECORD_BRANCH));
    tier0_end(BUSTER_TYPED_JUMP_VALUE, BUSTER_TYPED_CLASS_MASK, BUSTER_TIER0_VARIANT_PLAIN, 0);
    for (uint32_t class = BUSTER_TYPED_CLASS_VOID; class <= BUSTER_TYPED_CLASS_MASK; class += 1)
    {
        if (!tier0_class_memory(class))
        {
            tier0_defer(BUSTER_TYPED_X86, class, BUSTER_TIER0_VARIANT_PLAIN);
        }
    }
    tier0_defer(BUSTER_TYPED_LOAD, BUSTER_TYPED_CLASS_VECTOR, BUSTER_TIER0_VARIANT_VECTOR_REGISTER);
    tier0_defer(BUSTER_TYPED_X86, BUSTER_TYPED_CLASS_VECTOR, BUSTER_TIER0_VARIANT_VECTOR_REGISTER);
    tier0_defer(BUSTER_TYPED_SET, BUSTER_TYPED_CLASS_VECTOR, BUSTER_TIER0_VARIANT_VECTOR_REGISTER);
}

// Whether the form choice may take inc and dec for add and sub of 1 and -1 (BUSTER_X86_CONTEXT_INC_DEC, which the
// choice leaves to its caller, #181): where the Zen 5 model's observations of inc and dec (x86_zen5.c's cases), at 32 and
// 64 bits, Tier 0's widths, cost no more than add's and sub's with an imm8 in latency, throughput and retired macro-ops,
// each known. tier0_initialize sets it.
static BUSTER_BAKED_UNIT uint16_t tier0_inc_dec;

static bool tier0_inc_dec_costs_no_more(void)
{
    static const uint16_t steps[] = { X86_COST_CASE_INC_RM32_REGISTER, X86_COST_CASE_DEC_RM32_REGISTER, X86_COST_CASE_INC_RM64_REGISTER, X86_COST_CASE_DEC_RM64_REGISTER };
    static const uint16_t originals[] = { X86_COST_CASE_ADD_RM32_IMM8_REGISTER, X86_COST_CASE_SUB_RM32_IMM8_REGISTER, X86_COST_CASE_ADD_RM64_IMM8_REGISTER,
                                          X86_COST_CASE_SUB_RM64_IMM8_REGISTER };
    bool cheaper = true;
    for (uint32_t s = 0; s < BUSTER_ARRAY_LENGTH(steps); s += 1)
    {
        // Each step against both originals of its width: inc and dec stand for add and sub alike (of 1 and -1).
        for (uint32_t o = s & 2; o < (s & 2) + 2; o += 1)
        {
            const X86CostCase* step = &x86_zen5_cases[steps[s]];
            const X86CostCase* original = &x86_zen5_cases[originals[o]];
            static const uint8_t columns[] = { X86_COST_LATENCY, X86_COST_THROUGHPUT, X86_COST_RETIRED_OPS };
            for (uint32_t c = 0; c < BUSTER_ARRAY_LENGTH(columns); c += 1)
            {
                const uint16_t mine = step->values[columns[c]];
                const uint16_t theirs = original->values[columns[c]];
                cheaper &= mine != BUSTER_X86_COST_UNKNOWN && theirs != BUSTER_X86_COST_UNKNOWN && mine <= theirs;
            }
        }
    }
    return cheaper;
}

// Linux's MADV_POPULATE_WRITE (5.14), which the C library's headers may not name.
#define BUSTER_TIER0_MADV_POPULATE_WRITE 23

// Before tier0_initialize writes its tables (about 1 MB), their pages, both ends rounded out, committed in one call each
// (MADV_POPULATE_WRITE) rather than a fault each (#590): a kernel whose transparent huge pages are only `madvise`d gave them 257 base pages'
// faults in every compile. Each stays a separate array, which the passes' code needs: one structure of them, in a huge
// page of its own, took tier0_initialize from 82 to 184 million instructions in 60 builds, as LLVM can't tell that its
// members don't overlap. A call failing (an older kernel) leaves the pages to their faults.
static void tier0_commit(const void* table, uintptr_t bytes)
{
    const uintptr_t page = 4096;
    const uintptr_t first = (uintptr_t)table & ~(page - 1);
    const uintptr_t last = ((uintptr_t)table + bytes + page - 1) & ~(page - 1);
    madvise((void*)first, last - first, BUSTER_TIER0_MADV_POPULATE_WRITE);
}

static void tier0_prepare_tables(void)
{
    tier0_commit(tier0_templates, sizeof(tier0_templates));
    tier0_commit(tier0_template_infos, sizeof(tier0_template_infos));
    tier0_commit(tier0_compiled, sizeof(tier0_compiled));
    tier0_commit(tier0_slot_words, sizeof(tier0_slot_words));
    tier0_commit(tier0_template_words, sizeof(tier0_template_words));
    tier0_commit(tier0_masks, sizeof(tier0_masks));
    tier0_commit(tier0_slots, sizeof(tier0_slots));
    tier0_commit(tier0_slot_bases, sizeof(tier0_slot_bases));
    tier0_commit(tier0_choice_shapes, sizeof(tier0_choice_shapes));
}

static bool tier0_initialize(void)
{
    // Tier 0 reads the effects tables: its immediates' forms (x86_choose_forms) and its rows' (tier0_operation_form_valid);
    // and the Zen 5 model (#181), which its records' rows come from and whose tests check them.
    if (!tier0_initialized && (x86_semantics_initialized || x86_semantics_initialize()) && (x86_zen5_initialized || x86_zen5_initialize()))
    {
        tier0_prepare_tables();
        tier0_inc_dec = tier0_inc_dec_costs_no_more() ? BUSTER_X86_CONTEXT_INC_DEC : 0;
        memset(tier0_slot_bases, 0, sizeof(tier0_slot_bases));
        tier0_template_count = 0;
        tier0_builder.valid = true;
        // Block 0 of the slots: every (kind, class) without templates points at it, all UNSUPPORTED.
        for (uint32_t v = 0; v < BUSTER_TIER0_VARIANTS; v += 1)
        {
            tier0_slots[v] = BUSTER_TIER0_SLOT_UNSUPPORTED;
        }
        tier0_slot_count = BUSTER_TIER0_VARIANTS;
        tier0_build_windows();
        tier0_define_templates();
        for (uint32_t slot = 0; slot < tier0_slot_count; slot += 1)
        {
            const uint16_t value = tier0_slots[slot];
            if (value != BUSTER_TIER0_SLOT_UNSUPPORTED && value != BUSTER_TIER0_SLOT_DEFERRED && (value & BUSTER_TIER0_SLOT_HOME_DEPENDENT) != 0)
            {
                Tier0TemplateInfo* first = &tier0_template_infos[value & BUSTER_TIER0_SLOT_TEMPLATE];
                for (uint32_t c = 1; c < 4; c += 1)
                {
                    const Tier0TemplateInfo* other = &tier0_template_infos[(value & BUSTER_TIER0_SLOT_TEMPLATE) + c];
                    first->integer_reach = other->integer_reach > first->integer_reach ? other->integer_reach : first->integer_reach;
                    first->floating_reach = other->floating_reach > first->floating_reach ? other->floating_reach : first->floating_reach;
                    first->window = tier0_window_max(first->window, other->window);
                    first->clobbers |= other->clobbers;
                }
            }
        }
        // A realigned frame's base is the callee-saved registers' last (BUSTER_TIER0_SAVED_R15) and the integer depth
        // table's before rbp, so that the depths it takes are the table's last two (tier0_integer_depth_count).
        const bool base = tier0_callee_saved[BUSTER_TIER0_SAVED_R15] == X86_REGISTER_R15 && tier0_integer_depths[BUSTER_TIER0_INTEGER_DEPTHS - 2] == X86_REGISTER_R15;
        tier0_initialized = tier0_builder.valid && base && tier0_build_vector_tables() && tier0_build_words() && tier0_build_choice_shapes();
    }
    return tier0_initialized;
}

// ---------------------------------------------------------------------------------------------------------------------
// Fusion and depths

// The kind a global kind is keyed by for a symbol of access `access` (BUSTER_TIER0_ACCESS_*): for every access but
// DIRECT, its own, from BUSTER_TIER0_KIND_GOT and the others in GLOBAL, GLOBAL_ADDRESS, STORE_GLOBAL and SET_GLOBAL's
// order. GLOBAL and GLOBAL_ADDRESS are 4 and 5, STORE_GLOBAL and SET_GLOBAL 32 and 33: the order is the low bit and the
// fifth.
static uint32_t tier0_kind_by_access(uint32_t kind, uint32_t access)
{
    static const uint8_t bases[BUSTER_TIER0_ACCESSES] = { 0, BUSTER_TIER0_KIND_GOT, BUSTER_TIER0_KIND_LOCAL_EXEC, BUSTER_TIER0_KIND_INITIAL_EXEC };
    return tier0_global_kind(kind) && access != BUSTER_TIER0_ACCESS_DIRECT ? bases[access] + (kind & 1) + (kind >> 4 & 2) : kind;
}
_Static_assert(BUSTER_TYPED_GLOBAL == 4 && BUSTER_TYPED_GLOBAL_ADDRESS == 5 && BUSTER_TYPED_STORE_GLOBAL == 32 && BUSTER_TYPED_SET_GLOBAL == 33,
               "tier0_kind_by_access's order of the global kinds");

// The per-entry columns the front fills (tier0_vector_front) and the passes after it: each entry's key (its template's
// kind, class and variant), whether a later entry absorbs it, its effects on the two stacks (with its absorbed
// entries'), the depths before it, its template (or ABSORBED or DEFERRED; with HOME_DEPENDENT until the homes are
// known), its records' count and its first record's index.
typedef struct Tier0X87Source Tier0X87Source;
struct Tier0X87Source
{
    uint32_t target;
    uint16_t form;
};

typedef struct Tier0Entries Tier0Entries;
struct Tier0Entries
{
    // For pooled F80 entries, the top two operands' sources. A CONST's first source is its private copy, if needed.
    Tier0X87Source (*x87_sources)[2];
    uint8_t* key_kinds;
    uint8_t* key_classes;
    uint8_t* variants;
    uint8_t* absorbed;
    // Modulo-byte deltas: a wide CALL can pop more than a signed byte represents.
    int8_t* integer_effects;
    int8_t* floating_effects;
    uint8_t* depths;
    uint8_t* floating_depths;
    uint16_t* templates;
    uint32_t* lengths;
    uint32_t* positions;
    // Full measured count before narrowing positions; output allocation refuses an unrepresentable total.
    uint64_t record_count;
    // The vector path's per-entry words (BUSTER_TIER0_WORD_*).
    uint64_t* words;
    // The records every musttail call of the function ends with but its stack arguments' copy (tier0_count_tail_finish),
    // once the homes and the frame are known, and every __builtin_eh_return's (eh_finish): the vector path's measuring of
    // them (tier0_count_call's).
    uint32_t tail_finish;
    uint32_t eh_finish;
    // In a guarded frame (#3558, Tier0Frame.guard), the branch and the reference each musttail call's guard check adds
    // (tier0_tail_guard): 1, else 0.
    uint32_t tail_guard;
    // A function that calls __builtin_setjmp: the words of each depth's snapshot below a call (tier0_returns_twice_snapshot),
    // and its depths, once the frame is known, 0 for none, and whether it takes snapshots at all (of the masks and deep
    // values too): tier0_count_call's.
    uint32_t snapshot_words;
    uint32_t snapshot_depths;
    bool snapshot;
    bool ocl_frame_pointer;
    // The deep entries (tier0_select_deep), 0 in a function without them: each entry's BUSTER_TIER0_DEEP_* flags, and
    // full-width depths before every entry and at count, where the byte columns hold the depths its records are made at.
    uint8_t* deep;
    uint32_t* deep_depths;
    uint32_t* deep_floating_depths;
    // The mask stack (#179), 0 in a function without masks: each entry's depth before it (tier0_vector_mask_depths),
    // below BUSTER_TIER0_MAX_MASK_DEPTH (it refuses a deeper one), and the most masks any entry leaves or finds on it.
    uint8_t* mask_depths;
    uint32_t mask_top;
    // The labels, a bit per entry (tier0_vector_labels's), for emission's looks at an entry's operands'
    // producers (tier0_int128_product); 0 where a caller of the passes has none.
    const uint64_t* labels;
    // The asm goto body call rows that branch straight to their labels (tier0_asm_direct, #2351), a bit per entry; 0 for
    // a function without them.
    uint64_t* direct;
    // Each CALL entry's entry in the thread's table of calls' records (tier0_call_memo_find), which measuring sets and
    // emission reads, or BUSTER_TIER0_CALL_MEMO_NONE; 0 for a function whose calls don't take the table
    // (tier0_call_memo_function).
    uint32_t* call_slots;
    // The vector path's global entries' accesses (BUSTER_TIER0_ACCESS_*), at those entries alone, which fusion reads
    // from the symbols' column a global entry at a time before its blocks (tier0_vector_global_accesses, #2874).
    uint8_t* accesses;
    // The vector path's deferred entries, in order, which its measuring lists from their words and then counts (#2874),
    // and emission writes after the blocks; and how many.
    uint32_t* deferred_entries;
    uint32_t deferred_count;
    // The deferred entries' references as emission writes them (a call's), before it merges them with the templates' by
    // instruction (#2874): room for every reference, which tier0_job_measure pushes after measuring.
    LinkReference* deferred_references;
};

// A deep entry's flags (Tier0Entries.deep, tier0_select_deep's): the stacks whose values it reads from their deep slots
// into the stack's first registers (INTEGER, FLOATING), or a call that reads its arguments from their slots (CALL); the
// stacks whose registers it stores into their slots first (SPILL_*), their values being in registers before it, and those
// it loads back from them last (FILL_*), their values being in registers after it.
#define BUSTER_TIER0_DEEP_INTEGER 0x01
#define BUSTER_TIER0_DEEP_FLOATING 0x02
#define BUSTER_TIER0_DEEP_CALL 0x04
#define BUSTER_TIER0_DEEP_SPILL_INTEGER 0x08
#define BUSTER_TIER0_DEEP_SPILL_FLOATING 0x10
#define BUSTER_TIER0_DEEP_FILL_INTEGER 0x20
#define BUSTER_TIER0_DEEP_FILL_FLOATING 0x40

// The labels JUMP_INDIRECT may go to (Tier0Function.label_entries), a bit each, into `labels`.
static void tier0_label_entries(const Tier0Function* function, uint64_t* labels)
{
    for (uint32_t k = 0; k < function->label_count; k += 1)
    {
        const uint32_t target = function->label_entries[k];
        labels[target >> 6] |= 1ull << (target & 63);
    }
}

// Which stack a class's values live on: 0 for none (VOID), 1 for the integer stack, 2 for the floating one.
// The stack a class's values take: 1 the integer one (and the memory classes' and vectors', in their slots), 2 the
// floating one, and 0 none: VOID's, and a mask's (#179), whose stack is its own (Tier0Entries.mask_depths).
static uint32_t tier0_stack(uint32_t class)
{
    return tier0_class_floating(class) ? 2 : class == BUSTER_TYPED_CLASS_VOID || class == BUSTER_TYPED_CLASS_MASK ? 0 : 1;
}

// Entry i's own effects on the integer and floating stacks (what it pushes less what it pops), without fusion.
static void tier0_raw_effects(const Tier0Function* function, uint32_t i, int32_t* integer, int32_t* floating)
{
    const uint8_t kind = function->kinds[i];
    const uint8_t class = function->classes[i];
    const uint8_t operand = i > 0 ? function->classes[i - 1] : BUSTER_TYPED_CLASS_VOID;
    const Tier0Shape shape = tier0_shapes[kind];
    int32_t counts[3] = { 0, 0, 0 };
    // A tail call's class is VOID: it pops a call's operands and pushes nothing.
    if (kind == BUSTER_TYPED_CALL || kind == BUSTER_TYPED_TAIL_CALL)
    {
        const uint32_t call = (uint32_t)function->values[i];
        const uint32_t first = function->call_first[call];
        const uint32_t arguments = function->call_argument_counts[call];
        // Its arguments' stacks (tier0_stack's: F32 and F64 the floating one, VOID and MASK none, any other class the
        // integer one) counted 64 classes at a time, with no branch on a class (#2874), as selection counts a call's
        // floating arguments (#892).
        uint32_t floating_arguments = 0;
        uint32_t stackless = 0;
        uint32_t a = 0;
        do
        {
            const uint32_t left = arguments - a < 64 ? arguments - a : 64;
            const __mmask64 live = (__mmask64)_bzhi_u64(~(uint64_t)0, left);
            const __m512i argument_classes = _mm512_maskz_loadu_epi8(live, function->argument_classes + first + a);
            const uint64_t floating = _mm512_mask_cmpeq_epi8_mask(live, argument_classes, _mm512_set1_epi8((char)BUSTER_TYPED_CLASS_F32)) |
                                      _mm512_mask_cmpeq_epi8_mask(live, argument_classes, _mm512_set1_epi8((char)BUSTER_TYPED_CLASS_F64));
            const uint64_t none = _mm512_mask_cmpeq_epi8_mask(live, argument_classes, _mm512_set1_epi8((char)BUSTER_TYPED_CLASS_VOID)) |
                                  _mm512_mask_cmpeq_epi8_mask(live, argument_classes, _mm512_set1_epi8((char)BUSTER_TYPED_CLASS_MASK));
            floating_arguments += (uint32_t)__builtin_popcountll(floating);
            stackless += (uint32_t)__builtin_popcountll(none);
            a += 64;
        } while (a < arguments);
        counts[1] -= (int32_t)(arguments - floating_arguments - stackless);
        counts[2] -= (int32_t)floating_arguments;
        counts[1] -= function->call_targets[call] == 0 ? 1 : 0;
        counts[tier0_stack(class)] += 1;
    }
    else
    {
        const uint32_t first = shape.first == BUSTER_TIER0_STACK_CLASS     ? tier0_stack(class)
                               : shape.first == BUSTER_TIER0_STACK_OPERAND ? tier0_stack(operand)
                               : shape.first == BUSTER_TIER0_STACK_INTEGER ? 1
                                                                           : 0;
        const bool returns_nothing = kind == BUSTER_TYPED_RETURN && class == BUSTER_TYPED_CLASS_VOID;
        const uint32_t last = shape.last == BUSTER_TIER0_STACK_OPERAND && !returns_nothing ? tier0_stack(operand) : 0;
        const uint32_t push = shape.push == BUSTER_TIER0_STACK_CLASS ? tier0_stack(class) : shape.push == BUSTER_TIER0_STACK_INTEGER ? 1 : 0;
        counts[first] -= 1;
        counts[last] -= 1;
        counts[push] += 1;
    }
    *integer = counts[1];
    *floating = counts[2];
}

static uint16_t tier0_slot(uint32_t kind, uint32_t class, uint32_t variant)
{
    return tier0_slots[tier0_slot_bases[(kind & (BUSTER_TYPED_KIND_LIMIT - 1)) * BUSTER_TYPED_CLASS_LIMIT + (class & (BUSTER_TYPED_CLASS_LIMIT - 1))] +
                       (variant & (BUSTER_TIER0_VARIANTS - 1))];
}

static bool tier0_fits_int32(int64_t value)
{
    return value >= INT32_MIN && value <= INT32_MAX;
}

// Replace the X86 entries' stack effects from P1 with their rows' actual effects. Mark a unary vector row between a
// matching LOAD and SET so all three can use VECTOR(0). Each entry keeps its own effect and memory access. A branch
// entering at the row or SET needs the ordinary slot, as does a piece wider than the target's register.
static __attribute__((noinline)) void tier0_operation_effects(const Tier0Function* function, Tier0Entries* entries)
{
    const uint32_t count = function->count;
    const uint32_t width = function->vector_bytes == 0 ? 64 : function->vector_bytes;
    for (uint32_t first = 0; first < count; first += 64)
    {
        const __m512i kinds = tier0_bytes_at(function->kinds, first, count);
        const uint64_t rows = _mm512_cmpeq_epi8_mask(kinds, _mm512_set1_epi8(BUSTER_TYPED_X86));
        for (uint64_t left = rows; left != 0; left &= left - 1)
        {
            const uint32_t i = first + (uint32_t)__builtin_ctzll(left);
            const Tier0Operation* operation = &function->operations[function->values[i]];
            int32_t counts[3] = { 0, 0, 0 };
            for (uint32_t j = 0; j < operation->operand_count; j += 1)
            {
                counts[tier0_stack(operation->operand_classes[j])] -= 1;
            }
            counts[tier0_stack(function->classes[i])] += 1;
            entries->integer_effects[i] = (int8_t)counts[1];
            entries->floating_effects[i] = (int8_t)counts[2];
            // Validation has matched the LOAD and SET widths and classes to this row's input and output.
            if (operation->operand_count == 1 && tier0_class_vector(operation->operand_classes[0]) && tier0_class_vector(operation->result_class) &&
                operation->operand_bytes[0] <= width && operation->result_bytes <= width && i != 0 && i + 1 < count &&
                function->kinds[i - 1] == BUSTER_TYPED_LOAD && function->kinds[i + 1] == BUSTER_TYPED_SET &&
                !tier0_label(entries->labels, i) && !tier0_label(entries->labels, i + 1))
            {
                entries->variants[i - 1] = BUSTER_TIER0_VARIANT_VECTOR_REGISTER;
                entries->variants[i] = BUSTER_TIER0_VARIANT_VECTOR_REGISTER;
                entries->variants[i + 1] = BUSTER_TIER0_VARIANT_VECTOR_REGISTER;
            }
        }
    }
}

// Entry i's effect on the mask stack (#179), the masks it pushes less those it pops, as tier0_raw_effects counts the other
// stacks': its shape's operands and result of class MASK, or an X86 entry's row's. A call takes and gives none
// (tier0_validate refuses a mask argument or result), and a mask's entry neither absorbs nor is absorbed (no template of a
// mask's has a fused variant), so that every entry's effect is its own.
static int32_t tier0_mask_effect(const Tier0Function* function, uint32_t i)
{
    const uint8_t kind = function->kinds[i];
    const uint8_t class = function->classes[i];
    const uint8_t operand = i > 0 ? function->classes[i - 1] : BUSTER_TYPED_CLASS_VOID;
    int32_t effect = 0;
    if (kind == BUSTER_TYPED_X86)
    {
        const Tier0Operation* operation = &function->operations[function->values[i]];
        for (uint32_t j = 0; j < operation->operand_count; j += 1)
        {
            effect -= tier0_class_mask(operation->operand_classes[j]) ? 1 : 0;
        }
        effect += tier0_class_mask(class) ? 1 : 0;
    }
    else if (kind != BUSTER_TYPED_CALL && kind != BUSTER_TYPED_TAIL_CALL)
    {
        const Tier0Shape shape = tier0_shapes[kind];
        const bool returns_nothing = kind == BUSTER_TYPED_RETURN && class == BUSTER_TYPED_CLASS_VOID;
        const bool first = (shape.first == BUSTER_TIER0_STACK_CLASS && tier0_class_mask(class)) || (shape.first == BUSTER_TIER0_STACK_OPERAND && tier0_class_mask(operand));
        effect -= first ? 1 : 0;
        effect -= shape.last == BUSTER_TIER0_STACK_OPERAND && !returns_nothing && tier0_class_mask(operand) ? 1 : 0;
        effect += shape.push == BUSTER_TIER0_STACK_CLASS && tier0_class_mask(class) ? 1 : 0;
    }
    return effect;
}

// ---------------------------------------------------------------------------------------------------------------------
// Homes and the frame

_Static_assert(sizeof(Tier0Home) == 8, "a home is a hole block's eight bytes");

// The frame below the saved registers, from rsp up: the outgoing stack arguments, the call save area (the depths below
// a call's arguments, saved around it), two slots for the deferred division and shifts, the deep slots (8 bytes per
// depth from `deep_area`, value d of the integer stack in slot d, `deep_slots` of them, then `deep_floating_slots` of
// the floating stack's: tier0_select_deep's, none without deep entries), the memory classes' slots (`memory_slots`: 16
// bytes per integer depth from `memory_area`, an F80, I128 or U128 value at depth d in slot d), the vectors' (`vectors`:
// 64 bytes per integer depth from `vector_area`, a VECTOR value at depth d in slot d), both for `memory_depths` depths
// (BUSTER_TIER0_INTEGER_DEPTHS, or a function with deep entries' deepest: tier0_select_deep's), the masks' (`masks`: 8
// bytes per depth of the mask stack from `mask_area`, the mask at depth d in slot d past the registers, or saved there),
// the optional incoming variadic register-save area, the locals' slots, then the objects. Incoming saves never share outgoing
// call-preservation storage. `size` is what the prologue subtracts from rsp (with the pushes and the return address, a
// multiple of 16 when the function calls or has an object aligned to 16, but in a realigned frame, whose rsp the prologue
// rounds down after it); `saved` has a bit per tier0_callee_saved
// register the prologue pushes. `clobbers` is the register set the body touches (BUSTER_TIER0_XMM's layout), and
// `integer_top` and `floating_top` the highest depth registers in it.
//
// A function with ALLOCA, STACK_SAVE or STACK_RESTORE entries (`moves`) moves rsp in its body, so its frame is
// addressed from a frame pointer (`pointer`): the prologue pushes rbp first and points it at the push, `pushes` counts
// it, and the body reaches every place of the frame as [rbp + its offset from rsp + `bias`] (`base` is RBP, where it is
// RSP otherwise, with no bias), but the outgoing arguments, which stay at rsp. The outgoing area is then a multiple of 16
// (`outgoing`), so that an allocation (at rsp + `outgoing`) is aligned and ends where the area began, and rsp stays a
// multiple of 16 at every entry.
//
// A function whose objects or calls' outgoing areas need more than 16 bytes' alignment (`alignment_log2`, 0 for none:
// tier0_frame_alignment_vector) has a realigned frame: rbp pushed and pointed at the push, the callee-saved registers
// pushed, the frame reserved, then rsp rounded down to the alignment (`and rsp, -alignment`), which leaves rbp at a
// distance no one knows from it. Its places are then addressed from rsp with no bias, or with `moves` from r15
// (`based`), pushed with the callee-saved registers and set to rsp after the realignment, since the body moves rsp: an
// allocation then rounds its bytes up to the frame's alignment, so that rsp keeps it. Its incoming places (stack
// parameters' homes, an aggregate's incoming bytes, the variadic overflow area) are addressed from rbp, past the return
// address. `depth_count` is the integer depths the frame leaves the stack (tier0_integer_depth_count), and the incoming
// area starts at [`incoming_base` + `incoming`]: rsp's, past the frame, the pushes and the return address, or rbp's in
// a realigned frame.
typedef struct Tier0Frame Tier0Frame;
struct Tier0Frame
{
    uint32_t size;
    uint32_t saved;
    uint32_t pushes;
    uint32_t save_area;
    uint32_t ocl_area;
    bool ocl_per_call;
    uint32_t save_slots;
    uint32_t swift_error_area;
    uint32_t fixed_area;
    uint32_t fixed_slots;
    uint32_t deep_area;
    uint32_t deep_slots;
    uint32_t deep_floating_slots;
    uint32_t memory_area;
    uint32_t vector_area;
    uint32_t memory_depths;
    uint32_t mask_area;
    uint32_t mask_slots;
    // A function that calls __builtin_setjmp (#1843): each call's snapshot of the slots a longjmp's resumption after it
    // must find, `snapshot_bytes` from `snapshot_area` a call (tier0_returns_twice_snapshot), 0 for none: the memory
    // classes' and the vectors' slots of `snapshot_depths` depths, then from `snapshot_masks` the mask slots (#2465),
    // then from `snapshot_deep` the deep slots, the integer stack's and the floating one's.
    uint32_t snapshot_area;
    uint32_t snapshot_bytes;
    uint32_t snapshot_depths;
    uint32_t snapshot_masks;
    uint32_t snapshot_deep;
    uint32_t variadic_area;
    uint32_t overflow_area;
    uint32_t outgoing;
    uint32_t clobbers;
    int32_t integer_top;
    int32_t floating_top;
    int32_t bias;
    int32_t depth_count;
    int32_t incoming;
    uint8_t base;
    uint8_t incoming_base;
    uint8_t alignment_log2;
    bool calls;
    bool moves;
    bool pointer;
    bool swift_async;
    bool based;
    // Whether a parameter is an object (an aggregate's, tier0_object_parameters), without which the passes over the
    // parameters leave out what only objects need.
    bool object_parameters;
    // Whether the function has values of the memory classes or vectors (tier0_memory_function), whose entries its compile
    // looks for; whether it has the memory classes' slots (Tier0Function.x87 or int128) and the vectors' (vectors); and
    // whether it returns a long double, in st0 from slot 0.
    bool memory;
    bool memory_slots;
    bool vectors;
    bool x87_result;
    // Whether the function has masks (Tier0Function.masks), whose slots, 8 bytes per depth of the mask stack from
    // `mask_area`, `mask_slots` of them, hold the masks past its registers and those a call or a row saves (#179).
    bool masks;
    // Whether the frame and the allocations probe the stack (#177, Tier0Function.probe_stack): the prologue's reservation
    // and realignment (tier0_probes_reservation, tier0_emit_probed_reservation, tier0_emit_realignment) and ALLOCA's
    // (tier0_emit_stack).
    bool probe;
    // Whether the frame keeps the stack protector's guard (#3558, Tier0Function.stack_protector): 8 bytes at `guard_area`,
    // right above the objects and below anything the prologue pushed, so that a write past an object's end reaches the
    // guard before a saved register or the return address (tier0_layout_frame). The prologue stores the thread's canary
    // there and each way out compares it (tier0_emit_guard_store, tier0_emit_guard_check).
    bool guard;
    uint32_t guard_area;
    // Whether the function calls __builtin_eh_return (#148, Tier0Function.eh_return): `pushes` counts rdx's and rax's,
    // pushed after the callee-saved registers, which its ordinary teardown steps over and its eh_return's pops.
    bool eh_return;
    // A preserving function's (#147, Tier0Function.preserve_general): the general registers it pushes after the
    // callee-saved ones (tier0_preserved_general), which `pushes` counts, and its preserve block's bytes right below them
    // (tier0_preserve_block_bytes), which the frame's alignment, its bias and its incoming area count past the pushes.
    uint32_t preserved;
    uint32_t preserve_bytes;
    // An interrupt service routine's (#147, Tier0Function.interrupt): its kind, and its red zone's temporaries' place in
    // the frame, from rbp, the first's (BUSTER_TIER0_TEMPORARIES of them, 8 bytes each: tier0_temporary_place).
    uint8_t interrupt;
    int32_t temporaries;
};

// A memory class's slot: 16 bytes for each integer depth, of which an x87 value takes 10 and a 128-bit integer 16.
#define BUSTER_TIER0_MEMORY_SLOT_BYTES 16
// A vector's slot: 64 bytes for each integer depth, of which a VECTOR value takes its bytes from the first.
#define BUSTER_TIER0_VECTOR_SLOT_BYTES 64
// A mask's slot: 8 bytes for each depth of the mask stack, which a mask fills whole, zeros past its bytes.
#define BUSTER_TIER0_MASK_SLOT_BYTES 8

// Whether a function has values of the memory classes or vectors (Tier0Frame.memory): long doubles, 128-bit integers,
// VECTOR values or X86 entries, each of whose entries its compile looks for, out of line.
static bool tier0_memory_function(const Tier0Function* function)
{
    return function->x87 || function->int128 || function->vectors;
}

// Whether a frame that neither moves rsp nor is realigned keeps a frame pointer all the same (#177): where the options
// ask for one (Tier0Function.frame_pointer), every frame's, or with the leaf rule one whose function `calls`; and an
// eh_return function's (#148, Tier0Function.eh_return), from which its unwinding finds the CFA; and a preserving
// function's (#147, Tier0Function.preserve_general), whose pushes past rbp's are then no transitions of its unwind tables;
// and the frame of a function with an asm body whose template returns (#1839, tier0_asm_leaves), a `leave; ret` that
// restores rsp from rbp.
static bool tier0_kept_pointer(const Tier0Function* function, bool calls)
{
    return function->eh_return || function->asynchronous_calls || tier0_preserving(function) || tier0_asm_leaves(function) || function->frame_pointer == BUSTER_TIER0_FRAME_POINTER_ALL ||
           (function->frame_pointer == BUSTER_TIER0_FRAME_POINTER_NON_LEAF && calls);
}

// The frame's registers, once selection knows whether the entries move rsp (`moves`) and whether the options keep a
// frame pointer (`kept`, tier0_kept_pointer): a frame pointer where either or where the frame is realigned, a realigned
// frame's base (r15) where it moves rsp too, and the integer depths they leave the stack. A kept frame pointer is one as
// a frame that moves rsp has, rbp no depth's: its places from rbp, its outgoing area at rsp, which stays put.
static void tier0_frame_registers(Tier0Frame* frame, bool moves, bool kept, int32_t depth_count)
{
    const bool realigned = frame->alignment_log2 != 0;
    frame->moves = moves;
    frame->pointer = moves || realigned || kept;
    frame->based = moves && realigned;
    frame->depth_count = depth_count;
}

// The registers each depth table's prefix covers, as a register set.
static uint32_t tier0_depth_registers(int32_t integer_top, int32_t floating_top)
{
    uint32_t set = 0;
    for (int32_t d = 0; d <= integer_top && d < BUSTER_TIER0_INTEGER_DEPTHS; d += 1)
    {
        set |= 1u << tier0_integer_depths[d];
    }
    for (int32_t d = 0; d <= floating_top && d < BUSTER_TIER0_FLOATING_DEPTHS; d += 1)
    {
        set |= 1u << BUSTER_TIER0_XMM(d);
    }
    return set;
}

// A tail call whose result goes through a hidden pointer passes the function's own on, parameter 0's (tier0_emit_call's
// tail), and so does a call whose result object is that pointer's target (BUSTER_TIER0_RESULT_HIDDEN, #2684,
// tier0_emit_hidden_pointer), which so has a home: one reference per such call. The references' count's
// (tier0_count_references_vector), for a function with tail calls or result objects alone, out of line.
static __attribute__((noinline)) void tier0_hidden_references(const Tier0Function* function, uint32_t* references)
{
    for (uint32_t c = 0; function->local_count != 0 && c < function->call_count; c += 1)
    {
        const bool tail = function->call_tails != 0 && function->call_tails[c] != 0 && function->calls[c].result.kind == BUSTER_ABI_RESULT_MEMORY;
        const bool forwarded = function->call_result_objects != 0 && function->call_result_objects[c] == BUSTER_TIER0_RESULT_HIDDEN;
        references[0] += tail || forwarded ? 1 : 0;
    }
}

// `count` bytes from `bytes` cleared 64 at a time, the last 64's under a mask: a small function's columns take a few
// lines, which a call of the C library's memset cost more than (#2972).
static inline __attribute__((always_inline)) void tier0_clear(void* bytes, uint64_t count)
{
    uint8_t* at = bytes;
    for (uint64_t first = 0; first < count; first += 64)
    {
        const uint64_t left = count - first;
        const __mmask64 lanes = left >= 64 ? ~UINT64_C(0) : _bzhi_u64(~UINT64_C(0), (uint32_t)left);
        _mm512_mask_storeu_epi8(at + first, lanes, _mm512_setzero_si512());
    }
}

// Each local's references: its LOCAL, LOCAL_ADDRESS, STORE_LOCAL and SET_LOCAL entries (`references` has local_count),
// and the hidden pointer's that calls pass on (tier0_hidden_references). The referring entries of 64 at a time as a
// mask (vpshufbitqmb of their kinds in the five kinds' bitset), then a count per set bit, without a branch per entry:
// an ATOMIC_CAS's local is its value's bits from BUSTER_TYPED_CAS_LOCAL_SHIFT, the others' their whole value.
static void tier0_count_references_vector(const Tier0Function* function, uint32_t* references)
{
    const uint8_t* kinds = function->kinds;
    const uint64_t* values = function->values;
    const uint32_t count = function->count;
    tier0_clear(references, (uint64_t)function->local_count * sizeof(uint32_t));
    const uint64_t kinds_referring = 1ull << BUSTER_TYPED_LOCAL | 1ull << BUSTER_TYPED_LOCAL_ADDRESS | 1ull << BUSTER_TYPED_STORE_LOCAL | 1ull << BUSTER_TYPED_SET_LOCAL |
                                     1ull << BUSTER_TYPED_ATOMIC_CAS;
    const __m512i referring = _mm512_set1_epi64((int64_t)kinds_referring);
    _Static_assert(BUSTER_TYPED_KIND_LIMIT == 64, "a kind is a bit of a quadword");
    for (uint32_t first = 0; first < count; first += 64)
    {
        const __mmask64 lanes = tier0_lanes(first, count);
        uint64_t bits = _mm512_mask_bitshuffle_epi64_mask(lanes, referring, _mm512_maskz_loadu_epi8(lanes, kinds + first));
        while (bits != 0)
        {
            const uint32_t i = first + (uint32_t)__builtin_ctzll(bits);
            bits &= bits - 1;
            references[values[i] >> (kinds[i] == BUSTER_TYPED_ATOMIC_CAS ? BUSTER_TYPED_CAS_LOCAL_SHIFT : 0)] += 1;
        }
    }
    if (function->call_tails != 0 || function->call_result_objects != 0)
    {
        tier0_hidden_references(function, references);
    }
}

// At most 16 general or 16 floating registers can be homes. Only each kind's first 16 eligible locals in the stable
// reference order can take one, whatever the clobbers. Keep those prefixes instead of sorting every local (#664).
#define BUSTER_TIER0_HOME_CANDIDATES 16u
_Static_assert(BUSTER_TIER0_CALLER_SAVED_DEPTHS + BUSTER_TIER0_CALLEE_SAVED <= BUSTER_TIER0_HOME_CANDIDATES, "the bounded prefix covers every general home");

typedef struct Tier0RegisterOrder Tier0RegisterOrder;
struct Tier0RegisterOrder
{
    uint32_t count;
    uint32_t integers;
    uint32_t frequent_integers;
};

// The same bounded prefixes, with 16-local eligibility and threshold masks and register-resident insertion. Locals
// arrive by index, so a new key precedes only strictly smaller counts: equal keys retain their original index order.
// Every insertion moves at most 16 lanes, independent of the function's local count. Loads honor the logical tails.
static Tier0RegisterOrder tier0_register_locals_vector(const Tier0Function* function, const Tier0Home* homes, const uint32_t* references, uint32_t* order)
{
    const __m512i previous = _mm512_set_epi32(14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0, 0);
    const __m512i is_register = _mm512_set1_epi64((int64_t)(0xffull << (8 * offsetof(Tier0Home, is_register))));
    Tier0RegisterOrder result = { 0 };
    for (uint32_t kind = 0; kind < 2; kind += 1)
    {
        __m512i best = _mm512_setzero_si512();
        __m512i indices = _mm512_setzero_si512();
        for (uint32_t first = 0; first < function->local_count; first += 16)
        {
            const __mmask16 lanes = (__mmask16)tier0_lanes(first, function->local_count);
            const __m512i counts = _mm512_maskz_loadu_epi32(lanes, references + first);
            const __m512i low = _mm512_maskz_loadu_epi64((__mmask8)lanes, homes + first);
            const __m512i high = (lanes >> 8) != 0 ? _mm512_maskz_loadu_epi64((__mmask8)(lanes >> 8), homes + first + 8) : _mm512_setzero_si512();
            const __mmask16 in_register = _mm512_kunpackb(_mm512_test_epi64_mask(high, is_register), _mm512_test_epi64_mask(low, is_register));
            const __m128i flags = _mm_maskz_loadu_epi8(lanes, function->local_flags + first);
            const __m128i classes = _mm_maskz_loadu_epi8(lanes, function->local_classes + first);
            const __mmask16 address = _mm_test_epi8_mask(flags, _mm_set1_epi8((char)BUSTER_TYPED_LOCAL_ADDRESS_TAKEN));
            const __mmask16 floating = _mm_cmpeq_epi8_mask(classes, _mm_set1_epi8(BUSTER_TYPED_CLASS_F32)) | _mm_cmpeq_epi8_mask(classes, _mm_set1_epi8(BUSTER_TYPED_CLASS_F64));
            const __m512i least = _mm512_permutexvar_epi32(_mm512_set1_epi32(BUSTER_TIER0_HOME_CANDIDATES - 1), best);
            uint32_t candidates = lanes & ~in_register & ~address & (kind != 0 ? floating : ~floating) & _mm512_cmpgt_epu32_mask(counts, least);
            while (candidates != 0)
            {
                const uint32_t local = first + (uint32_t)__builtin_ctz(candidates);
                candidates &= candidates - 1;
                const __m512i key = _mm512_set1_epi32((int32_t)references[local]);
                const __mmask16 after = _mm512_cmpgt_epu32_mask(key, best);
                if (after != 0)
                {
                    const __mmask16 at = (__mmask16)(1u << (uint32_t)__builtin_ctz(after));
                    best = _mm512_mask_permutexvar_epi32(best, after, previous, best);
                    best = _mm512_mask_mov_epi32(best, at, key);
                    indices = _mm512_mask_permutexvar_epi32(indices, after, previous, indices);
                    indices = _mm512_mask_set1_epi32(indices, at, (int32_t)local);
                }
            }
        }
        const __mmask16 kept = _mm512_test_epi32_mask(best, best);
        _mm512_mask_compressstoreu_epi32(order + result.count, kept, indices);
        result.count += (uint32_t)__builtin_popcount(kept);
        if (kind == 0)
        {
            result.integers = result.count;
            result.frequent_integers = (uint32_t)__builtin_popcount(_mm512_cmpge_epu32_mask(best, _mm512_set1_epi32(2)));
        }
    }
    return result;
}

// The selected registers are in home order before any writes. Store one complete home at each local's index.
static inline void tier0_set_homes(Tier0Home* homes, const uint32_t* order, uint32_t count, __m128i ids, uint32_t selected)
{
    const __m128i registers = _mm_maskz_compress_epi8((__mmask16)selected, ids);
    uint8_t assigned[16];
    _mm_storeu_si128((void*)assigned, registers);
    #pragma clang loop unroll(disable)
    for (uint32_t i = 0; i < count; i += 1)
    {
        homes[order[i]] = (Tier0Home){ .reg = assigned[i], .is_register = 1 };
    }
}

// Select whole ordered register banks from the taken mask. Only the prefix referenced at least twice can use
// the callee-saved bank. Compression preserves the order of both register tables.
static __attribute__((cold, noinline)) uint32_t tier0_assign_ordered_registers(Tier0Home* homes, const uint32_t* order, Tier0RegisterOrder counts, uint32_t taken)
{
    uint32_t saved = 0;
    if (counts.integers != 0)
    {
        const __mmask16 caller_lanes = (__mmask16)((1u << BUSTER_TIER0_CALLER_SAVED_DEPTHS) - 1);
        const __m128i occupied = _mm_set1_epi64x((int64_t)taken);
        const __m128i caller_ids = _mm_maskz_loadu_epi8(caller_lanes, tier0_integer_depths);
        const uint32_t free_caller = caller_lanes & ~_mm_bitshuffle_epi64_mask(occupied, caller_ids);
        const uint32_t available = (uint32_t)__builtin_popcount(free_caller);
        const uint32_t callers = counts.integers < available ? counts.integers : available;
        tier0_set_homes(homes, order, callers, caller_ids, free_caller);
        if (counts.frequent_integers > callers)
        {
            const __mmask16 callee_lanes = (__mmask16)((1u << BUSTER_TIER0_CALLEE_SAVED) - 1);
            const __m128i callee_ids = _mm_maskz_loadu_epi8(callee_lanes, tier0_callee_saved);
            const uint32_t free_callee = callee_lanes & ~_mm_bitshuffle_epi64_mask(occupied, callee_ids);
            const uint32_t frequent = counts.frequent_integers - callers;
            const uint32_t chosen_callee = _pdep_u32(_bzhi_u32(UINT32_MAX, frequent), free_callee);
            const uint32_t callees = (uint32_t)__builtin_popcount(chosen_callee);
            tier0_set_homes(homes, order + callers, callees, callee_ids, chosen_callee);
            saved = chosen_callee;
        }
    }
    if (counts.count != counts.integers)
    {
        const uint32_t free_xmm = ~taken >> BUSTER_TIER0_XMM(0);
        const uint32_t available = (uint32_t)__builtin_popcount(free_xmm);
        const uint32_t count = counts.count - counts.integers;
        const uint32_t xmms = count < available ? count : available;
        const __m128i xmm_ids = _mm_setr_epi8(0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15);
        tier0_set_homes(homes, order + counts.integers, xmms, xmm_ids, free_xmm);
    }
    return saved;
}

// The greedy loop of tier0_assign_homes for the vector path, for up to 64 locals, without the order: the loop gives the
// k-th local that takes a register (not in one yet, its address not taken, referenced), counted among its kind's by
// references and then index, the k-th free register of its kind: an integer one the caller-saved registers in depth
// order, then the callee-saved ones if it is referenced twice or more (those come first in the order), and a floating
// one the XMM registers. So each eligible local's rank among its kind's (by vector compares, 16 locals at a time
// against each eligible local) gives its register (vpermd of the free registers' list), and its home is a masked
// store. Returns the callee-saved registers taken (Tier0Frame.saved's bits).
static uint32_t tier0_assign_registers_vector(const Tier0Function* function, Tier0Home* homes, const uint32_t* references, uint32_t taken)
{
    const uint32_t locals = function->local_count;
    // Which locals take a register, and of which kind.
    const __m512i is_register = _mm512_set1_epi64((int64_t)(0xffull << (8 * offsetof(Tier0Home, is_register))));
    uint64_t integers = 0;
    uint64_t floatings = 0;
    for (uint32_t first = 0; first < locals; first += 16)
    {
        const __mmask16 lanes = (__mmask16)tier0_lanes(first, locals);
        const __m512i homes_low = _mm512_maskz_loadu_epi64((__mmask8)lanes, homes + first);
        const __m512i homes_high = _mm512_maskz_loadu_epi64((__mmask8)(lanes >> 8), homes + first + 8);
        const __mmask16 in_register = _mm512_kunpackb(_mm512_test_epi64_mask(homes_high, is_register), _mm512_test_epi64_mask(homes_low, is_register));
        const __m512i counts = _mm512_maskz_loadu_epi32(lanes, references + first);
        const __m128i flags = _mm_maskz_loadu_epi8(lanes, function->local_flags + first);
        const __m128i classes = _mm_maskz_loadu_epi8(lanes, function->local_classes + first);
        const __mmask16 taken_address = _mm_test_epi8_mask(flags, _mm_set1_epi8((char)BUSTER_TYPED_LOCAL_ADDRESS_TAKEN));
        const __mmask16 floating = _mm_cmpeq_epi8_mask(classes, _mm_set1_epi8(BUSTER_TYPED_CLASS_F32)) | _mm_cmpeq_epi8_mask(classes, _mm_set1_epi8(BUSTER_TYPED_CLASS_F64));
        const uint64_t eligible = lanes & _mm512_test_epi32_mask(counts, counts) & ~in_register & ~taken_address;
        integers |= (eligible & ~(uint64_t)floating) << first;
        floatings |= (eligible & floating) << first;
    }
    // The free registers and each local's rank among its kind, where a local can take a register.
    uint32_t saved = 0;
    if ((integers | floatings) != 0)
    {
        // The free registers in the order the loop takes them: caller-saved then callee-saved, and XMM. Each list is its
        // candidates in that order (the depths' caller-saved registers, then the callee-saved ones; XMM 0 to 15)
        // compressed by the mask of the free ones, in a register: stored a register at a time, one load of the sixteen
        // waited on those stores (#2874: 82 cycles a function on the 9700X).
        _Static_assert(BUSTER_TIER0_CALLER_SAVED_DEPTHS + BUSTER_TIER0_CALLEE_SAVED <= 16, "the general candidates are one vector's dwords");
        const __m512i one = _mm512_set1_epi32(1);
        const __mmask16 caller_lanes_all = (__mmask16)((1u << BUSTER_TIER0_CALLER_SAVED_DEPTHS) - 1);
        const __mmask16 callee_lanes_all = (__mmask16)(((1u << BUSTER_TIER0_CALLEE_SAVED) - 1) << BUSTER_TIER0_CALLER_SAVED_DEPTHS);
        const __m512i caller_candidates = _mm512_cvtepu8_epi32(_mm_maskz_loadu_epi8(caller_lanes_all, tier0_integer_depths));
        const __m512i callee_candidates = _mm512_cvtepu8_epi32(_mm_maskz_loadu_epi8((__mmask16)((1u << BUSTER_TIER0_CALLEE_SAVED) - 1), tier0_callee_saved));
        const __m512i candidates = _mm512_mask_expand_epi32(caller_candidates, callee_lanes_all, callee_candidates);
        const __mmask16 free_general = (caller_lanes_all | callee_lanes_all) & _mm512_testn_epi32_mask(_mm512_sllv_epi32(one, candidates), _mm512_set1_epi32((int32_t)taken));
        const __mmask16 free_xmm = (__mmask16)(~taken >> BUSTER_TIER0_XMM(0));
        const __m512i list = _mm512_maskz_compress_epi32(free_general, candidates);
        const __m512i xmm_list = _mm512_maskz_compress_epi32(free_xmm, _mm512_set_epi32(15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0));
        const uint32_t callers = (uint32_t)__builtin_popcount(free_general & caller_lanes_all);
        // The free callee-saved registers, a bit each in their table's order (Tier0Frame.saved's bits).
        const uint32_t free_callee = (uint32_t)free_general >> BUSTER_TIER0_CALLER_SAVED_DEPTHS;
        const uint32_t callees = (uint32_t)__builtin_popcount(free_callee);
        const uint32_t xmms = (uint32_t)__builtin_popcount(free_xmm);
        uint32_t callee_taken = 0;
        for (uint32_t first = 0; first < locals; first += 16)
        {
            const __mmask16 integer_lanes = (__mmask16)(integers >> first);
            const __mmask16 floating_lanes = (__mmask16)(floatings >> first);
            const __m512i counts = _mm512_maskz_loadu_epi32((__mmask16)tier0_lanes(first, locals), references + first);
            const __m512i index = _mm512_add_epi32(_mm512_set1_epi32((int32_t)first), _mm512_set_epi32(15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0));
            __m512i rank = _mm512_setzero_si512();
            uint64_t others = integers | floatings;
            while (others != 0)
            {
                const uint32_t other = (uint32_t)__builtin_ctzll(others);
                others &= others - 1;
                const __m512i key = _mm512_set1_epi32((int32_t)references[other]);
                const __mmask16 same = (floatings >> other & 1) != 0 ? floating_lanes : integer_lanes;
                const __mmask16 ahead = _mm512_cmpgt_epu32_mask(key, counts) | (_mm512_cmpeq_epi32_mask(key, counts) & _mm512_cmpgt_epu32_mask(index, _mm512_set1_epi32((int32_t)other)));
                rank = _mm512_mask_add_epi32(rank, same & ahead, rank, one);
            }
            // Integer locals: a caller-saved register below `callers`, a callee-saved one below `callers + callees` when
            // referenced twice; floating ones an XMM register below `xmms`.
            const __mmask16 caller_lanes = integer_lanes & _mm512_cmplt_epu32_mask(rank, _mm512_set1_epi32((int32_t)callers));
            const __mmask16 callee_lanes = integer_lanes & ~caller_lanes & _mm512_cmplt_epu32_mask(rank, _mm512_set1_epi32((int32_t)(callers + callees))) &
                                           _mm512_cmpge_epu32_mask(counts, _mm512_set1_epi32(2));
            const __mmask16 xmm_lanes = floating_lanes & _mm512_cmplt_epu32_mask(rank, _mm512_set1_epi32((int32_t)xmms));
            const __mmask16 assigned = caller_lanes | callee_lanes | xmm_lanes;
            callee_taken += (uint32_t)__builtin_popcount(callee_lanes);
            const __m512i reg = _mm512_mask_permutexvar_epi32(_mm512_permutexvar_epi32(rank, list), xmm_lanes, rank, xmm_list);
            // A home in a register: reg in byte 4, is_register in byte 6.
            const __m512i low = _mm512_or_si512(_mm512_slli_epi64(_mm512_cvtepu32_epi64(_mm512_castsi512_si256(reg)), 32), _mm512_set1_epi64(1ll << 48));
            const __m512i high = _mm512_or_si512(_mm512_slli_epi64(_mm512_cvtepu32_epi64(_mm512_extracti64x4_epi64(reg, 1)), 32), _mm512_set1_epi64(1ll << 48));
            _mm512_mask_storeu_epi64(homes + first, (__mmask8)assigned, low);
            _mm512_mask_storeu_epi64(homes + first + 8, (__mmask8)(assigned >> 8), high);
        }
        // The callee-saved registers the first `callee_taken` locals past the caller-saved ones take: the first that many
        // free ones.
        saved = _pdep_u32((1u << callee_taken) - 1, free_callee);
    }
    return saved;
}

// Whether a parameter is an object (tier0_is_object): an aggregate passed by value (Tier0Frame.object_parameters).
static bool tier0_object_parameters(const Tier0Function* function)
{
    bool objects = false;
    for (uint32_t p = 0; p < function->parameter_count && function->local_sizes != 0; p += 1)
    {
        objects |= function->local_sizes[p] != 0;
    }
    return objects;
}

// The frame's alignment past 16 bytes, if it needs one (its log2, 0 otherwise): the objects' alignments 16 locals at a
// time (their bytes loaded under the mask of the locals with sizes) and the calls' 4 at a time (each one's
// stack_alignment_log2, the low byte of its second dword), as dwords whose most is the answer.
static __attribute__((noinline)) uint32_t tier0_frame_alignment_vector(const Tier0Function* function)
{
    _Static_assert(sizeof(AbiCall) == 16 && offsetof(AbiCall, stack_alignment_log2) == 4, "4 calls in 64 bytes, each one's alignment the low byte of its second dword");
    __m512i most = _mm512_setzero_si512();
    const uint32_t locals = function->local_sizes != 0 ? function->local_count : 0;
    #pragma clang loop unroll(disable)
    for (uint32_t first = 0; first < locals; first += 16)
    {
        const __m512i sizes = _mm512_maskz_loadu_epi32((__mmask16)tier0_lanes(first, locals), function->local_sizes + first);
        const __mmask16 objects = _mm512_test_epi32_mask(sizes, sizes);
        most = _mm512_max_epu32(most, _mm512_cvtepu8_epi32(_mm_maskz_loadu_epi8(objects, function->local_alignments + first)));
    }
    #pragma clang loop unroll(disable)
    for (uint32_t first = 0; first < function->call_count; first += 4)
    {
        const uint32_t left = function->call_count - first;
        const __mmask16 alignments = (__mmask16)((left >= 4 ? 0xffffu : (1u << 4 * left) - 1) & 0x2222u);
        const __m512i calls = _mm512_maskz_loadu_epi32(alignments, function->calls + first);
        most = _mm512_max_epu32(most, _mm512_and_si512(calls, _mm512_set1_epi32(0xff)));
    }
    const uint32_t log2 = _mm512_reduce_max_epu32(most);
    return log2 > BUSTER_TIER0_FRAME_ALIGNMENT_LOG2 ? log2 : function->realign_stack ? BUSTER_TIER0_FRAME_ALIGNMENT_LOG2 : 0;
}

// Phase 3: each local's home, and the frame. A parameter whose register the body doesn't touch stays in it. The other
// locals, most referenced first (by index among equals), take the free caller-saved registers, then (referenced at
// least twice, for a push and a pop) the callee-saved ones; a floating local takes a free XMM register. The rest, and
// every local whose address is taken, get frame slots; a parameter on the stack keeps its incoming slot, unless it takes
// a register, which the prologue loads from that slot. `references` (local_count) holds each local's references, and
// `order` (2 * BUSTER_TIER0_HOME_CANDIDATES) is scratch for the bounded eligible prefixes by kind.
static void tier0_assign_homes(const Tier0Function* function, Tier0Frame* frame, Tier0Home* homes, const uint32_t* references, uint32_t* order)
{
    const uint32_t locals = function->local_count;
    // The registers parameters arrive in: no other local takes one, so the prologue's moves never overwrite a source. An
    // aggregate's parts arrive in both of a location's registers (a SPLIT one's in one of them).
    uint32_t arrivals = 0;
    for (uint32_t p = 0; p < function->parameter_count; p += 1)
    {
        const AbiLocation location = function->parameters[p];
        const uint8_t reg = location.registers[0];
        arrivals |= location.kind == BUSTER_ABI_LOCATION_REGISTERS && reg != BUSTER_ABI_REGISTER_NONE ? 1u << tier0_abi_register(reg) : 0;
    }
    const bool objects = frame->object_parameters;
    for (uint32_t p = 0; p < function->parameter_count && objects; p += 1)
    {
        const AbiLocation location = function->parameters[p];
        if (abi_swift_direct_location(location))
        {
            const uint32_t count = abi_swift_part_count(location);
            for (uint32_t k = 0; k < count; k += 1)
            {
                const uint8_t reg = abi_swift_component_register(location, k);
                arrivals |= reg == BUSTER_ABI_REGISTER_NONE ? 0 : 1u << tier0_abi_register(reg);
                // Saving a half from xmm uses r11 for the exact two-byte store.
                if (reg != BUSTER_ABI_REGISTER_NONE &&
                    (reg & BUSTER_ABI_REGISTER_VECTOR) != 0 && abi_swift_part_bytes(location, k) == 2)
                {
                    arrivals |= 1u << X86_REGISTER_R11;
                }
            }
        }
        const bool parts = tier0_is_object(function, p) && (location.kind == BUSTER_ABI_LOCATION_REGISTERS || location.kind == BUSTER_ABI_LOCATION_SPLIT);
        for (uint32_t k = 0; k < 2 && parts; k += 1)
        {
            const uint8_t reg = location.registers[k];
            arrivals |= reg != BUSTER_ABI_REGISTER_NONE ? 1u << tier0_abi_register(reg) : 0;
        }
    }
    // A frame pointer's rbp is no home either, nor a realigned frame's base, r15, nor in a function that calls
    // __builtin_setjmp (Tier0Function.returns_twice) any callee-saved register, which its longjmp doesn't restore, nor
    // in one whose asm body returns (Tier0AsmBody.leaves), whose way out doesn't (tier0_leaves_callee_saved).
    uint32_t taken = frame->clobbers | arrivals | 1u << X86_REGISTER_RSP | (frame->pointer ? 1u << X86_REGISTER_RBP : 0) | (frame->based ? 1u << X86_REGISTER_R15 : 0);
    const bool kept_free = tier0_leaves_callee_saved(function);
    for (uint32_t c = 0; kept_free && c < BUSTER_TIER0_CALLEE_SAVED; c += 1)
    {
        taken |= 1u << tier0_callee_saved[c];
    }
    for (uint32_t l = 0; l < locals; l += 1)
    {
        homes[l] = (Tier0Home){ 0, 0, 0, 0, 0 };
    }
    // Parameters that stay where they arrive.
    for (uint32_t p = 0; p < function->parameter_count; p += 1)
    {
        const AbiLocation location = function->parameters[p];
        const bool address_taken = (function->local_flags[p] & BUSTER_TYPED_LOCAL_ADDRESS_TAKEN) != 0;
        if (location.kind == BUSTER_ABI_LOCATION_REGISTERS && !address_taken && references[p] != 0)
        {
            const uint8_t reg = location.registers[0];
            const uint32_t bit = (reg & BUSTER_ABI_REGISTER_VECTOR) != 0 ? 1u << BUSTER_TIER0_XMM(reg & 0x1f) : 1u << reg;
            if ((frame->clobbers & bit) == 0)
            {
                homes[p].reg = (uint8_t)(reg & 0x1f);
                homes[p].is_register = 1;
            }
        }
    }
    // The eligible prefixes by references, most first (`order`); for up to 64 locals, by their ranks
    // (tier0_assign_registers_vector).
    if (locals <= 64)
    {
        frame->saved |= tier0_assign_registers_vector(function, homes, references, taken);
    }
    else
    {
        const Tier0RegisterOrder counts = tier0_register_locals_vector(function, homes, references, order);
        if (counts.count != 0)
        {
            frame->saved |= tier0_assign_ordered_registers(homes, order, counts, taken);
        }
    }
    // The callee-saved registers the depths reach are saved too (never rbp with a frame pointer, whose depth is refused),
    // and a realigned frame's base, r15 (the depths never reach it).
    for (uint32_t c = 0; c < BUSTER_TIER0_CALLEE_SAVED; c += 1)
    {
        frame->saved |= (frame->clobbers & 1u << tier0_callee_saved[c]) != 0 ? 1u << c : 0;
    }
    frame->saved |= frame->based ? 1u << BUSTER_TIER0_SAVED_R15 : 0;
    // The unwinder needs the incoming values even if the body otherwise leaves the registers alone. With a frame
    // pointer, rbp already has a push, and the CFA moves to a register the callee keeps.
    if (__builtin_expect(function->call_avx512_ocl != 0, 0))
    {
        const uint32_t changed = (1u << X86_REGISTER_R12) | (1u << X86_REGISTER_R13) |
                                 (1u << (frame->pointer ? tier0_ocl_cfa_register(function) : X86_REGISTER_RBP));
        for (uint32_t c = 0; c < BUSTER_TIER0_CALLEE_SAVED; c += 1)
        {
            frame->saved |= (changed & (1u << tier0_callee_saved[c])) != 0 ? 1u << c : 0;
        }
    }
    // __builtin_unwind_init's function saves them all (Tier0Function.unwind_init), rbp as the frame pointer where it is one,
    // and so does __builtin_setjmp's (Tier0Function.returns_twice), so that its return restores its caller's registers
    // whatever a longjmp left in them.
    // So does __builtin_eh_return's (Tier0Function.eh_return), which pushes rdx and rax after them, counted with them.
    const bool all = function->unwind_init || function->returns_twice || function->eh_return;
    for (uint32_t c = 0; all && c < BUSTER_TIER0_CALLEE_SAVED; c += 1)
    {
        frame->saved |= tier0_callee_saved[c] != X86_REGISTER_RBP || !frame->pointer ? 1u << c : 0;
    }
    if (function->swift_error_parameter != 0)
    {
        frame->saved &= ~(1u << BUSTER_TIER0_SAVED_R12);
    }
    if (function->result.callee_pop_slots != 0 && function->call_tails != NULL)
    {
        // Swift asynchronous callees may overwrite both context registers. Forward the tail arguments through teardown.
        frame->saved &= ~((1u << BUSTER_TIER0_SAVED_R13) | (1u << BUSTER_TIER0_SAVED_R14));
    }
    // The frame pointer's push, first, counts with the others, and so do a preserving function's (#147), last.
    frame->eh_return = function->eh_return;
    frame->interrupt = function->interrupt;
    frame->preserved = tier0_preserved_general(function);
    frame->preserve_bytes = tier0_preserve_block_bytes(tier0_preserved_vectors(function), function->preserve_vector_bytes, function->preserve_mask_bytes);
    frame->pushes = (uint32_t)__builtin_popcount(frame->saved) + (frame->pointer ? 1u : 0u) + (frame->eh_return ? BUSTER_TIER0_EH_PUSHES : 0u) +
                    (frame->swift_async ? BUSTER_ABI_SWIFT_CONTEXT_FRAME_SLOTS : 0u) + (uint32_t)__builtin_popcount(frame->preserved);
}

// The frame's offsets and size, and the memory homes' displacements: the outgoing arguments at rsp, then the call
// save area, the fixed slots, the deep slots, long double's slots, the optional incoming variadic saves, each memory
// local (8 bytes, or exactly 24 for an address-only VA_LIST), and the objects, each at a multiple of its alignment and
// taking its size rounded up to 8, in the locals' order. Anchor descriptors alias their frame/incoming addresses without owning
// another slot. A parameter that arrives on the stack keeps its incoming slot, above the return address, and an
// aggregate's its incoming slots, which the callee owns (its stack bytes are a copy). Check every displacement in 64
// bits before narrowing; an unrepresentable frame is refused before any records or output are published.
// tier0_layout_frame's slots for the vector path, 16 locals at a time: the mask of those that need one (not in a
// register, referenced or address-taken, not a parameter on the stack, not an anchor, not an object) from the homes,
// the references, the flags and the sizes, then a slot for each set bit, in order. Returns the offset past them, and
// in *objects_seen whether there are objects; offsets past INT32_MAX narrow to garbage, which the caller's check of
// the final, larger offset refuses.
static uint64_t tier0_frame_slots_vector(const Tier0Function* function, Tier0Home* homes, const uint32_t* references, uint64_t offset, bool* objects_seen)
{
    const uint32_t locals = function->local_count;
    const __m512i is_register = _mm512_set1_epi64((int64_t)(0xffull << (8 * offsetof(Tier0Home, is_register))));
    const __m128i roles = _mm_set1_epi8((char)BUSTER_TYPED_LOCAL_ADDRESS_ONLY);
    for (uint32_t first = 0; first < locals; first += 16)
    {
        const __mmask16 lanes = (__mmask16)tier0_lanes(first, locals);
        const __m512i homes_low = _mm512_maskz_loadu_epi64((__mmask8)lanes, homes + first);
        const __m512i homes_high = _mm512_maskz_loadu_epi64((__mmask8)(lanes >> 8), homes + first + 8);
        const __mmask16 in_register = _mm512_kunpackb(_mm512_test_epi64_mask(homes_high, is_register), _mm512_test_epi64_mask(homes_low, is_register));
        const __m512i counts = _mm512_maskz_loadu_epi32(lanes, references + first);
        const __m128i flags = _mm_maskz_loadu_epi8(lanes, function->local_flags + first);
        const __m128i role = _mm_and_si128(flags, roles);
        const __mmask16 needed = _mm512_test_epi32_mask(counts, counts) | _mm_test_epi8_mask(flags, _mm_set1_epi8((char)BUSTER_TYPED_LOCAL_ADDRESS_TAKEN));
        const __m512i sizes = function->local_sizes != 0 ? _mm512_maskz_loadu_epi32(lanes, function->local_sizes + first) : _mm512_setzero_si512();
        const __mmask16 objects = _mm512_test_epi32_mask(sizes, sizes);
        *objects_seen |= objects != 0;
        const __mmask16 anchor = _mm_cmpeq_epi8_mask(role, _mm_set1_epi8((char)BUSTER_TYPED_LOCAL_REGISTER_SAVE_AREA)) |
                                 _mm_cmpeq_epi8_mask(role, _mm_set1_epi8((char)BUSTER_TYPED_LOCAL_OVERFLOW_ARG_AREA));
        const uint32_t va_list = _mm_cmpeq_epi8_mask(role, _mm_set1_epi8((char)BUSTER_TYPED_LOCAL_VA_LIST));
        uint32_t on_stack = 0;
        for (uint32_t p = first; p < function->parameter_count && p < first + 16; p += 1)
        {
            on_stack |= function->parameters[p].kind == BUSTER_ABI_LOCATION_STACK ? 1u << (p - first) : 0;
        }
        uint32_t slots = lanes & needed & ~in_register & ~on_stack & ~anchor & ~objects;
        while (slots != 0)
        {
            const uint32_t lane = (uint32_t)__builtin_ctz(slots);
            const uint32_t local = first + lane;
            slots &= slots - 1;
            homes[local].displacement = (int32_t)(uint32_t)offset;
            homes[local].reg = X86_REGISTER_RSP;
            homes[local].mode = BUSTER_X86_MEMORY_BASE;
            offset += (va_list >> lane & 1) != 0 ? sizeof(AbiVaList) : BUSTER_ABI_SLOT_BYTES;
        }
    }
    return offset;
}

// The objects' places for the vector path, past the slots: the mask of the objects 16 locals at a time, then each set
// bit's object at its alignment. Returns the offset past them, and in *aligned whether one is aligned to 16; offsets
// past INT32_MAX narrow to garbage, as the slots' do, which the caller's check of the final offset refuses.
static uint64_t tier0_frame_objects_vector(const Tier0Function* function, const Tier0Frame* frame, Tier0Home* homes, uint64_t offset, bool* aligned)
{
    const uint32_t locals = function->local_count;
    const bool object_parameters = frame->object_parameters;
    for (uint32_t first = 0; first < locals && function->local_sizes != 0; first += 16)
    {
        const __mmask16 lanes = (__mmask16)tier0_lanes(first, locals);
        const __m512i sizes = _mm512_maskz_loadu_epi32(lanes, function->local_sizes + first);
        // An aggregate parameter on the stack whole keeps its incoming bytes (tier0_parameter_in_place).
        uint32_t in_place = 0;
        for (uint32_t p = first; p < function->parameter_count && p < first + 16 && object_parameters; p += 1)
        {
            in_place |= tier0_parameter_in_place(function, p) ? 1u << (p - first) : 0;
        }
        uint32_t objects = _mm512_test_epi32_mask(sizes, sizes) & ~in_place;
        while (objects != 0)
        {
            const uint32_t local = first + (uint32_t)__builtin_ctz(objects);
            objects &= objects - 1;
            const uint64_t alignment = 1ull << function->local_alignments[local];
            offset = (offset + alignment - 1) & ~(alignment - 1);
            homes[local].displacement = (int32_t)(uint32_t)offset;
            homes[local].reg = X86_REGISTER_RSP;
            homes[local].mode = BUSTER_X86_MEMORY_BASE;
            offset += ((uint64_t)function->local_sizes[local] + 7) & ~UINT64_C(7);
            *aligned |= alignment == 16;
        }
    }
    return offset;
}

// tier0_vector_slots for the vector path: 64 entries' classes at a time.
static bool tier0_vector_slots_vector(const Tier0Function* function)
{
    bool found = false;
    for (uint32_t first = 0; !found && first < function->count; first += 64)
    {
        const __mmask64 lanes = tier0_lanes(first, function->count);
        const __m512i classes = _mm512_maskz_loadu_epi8(lanes, function->classes + first);
        found = _mm512_mask_cmpeq_epi8_mask(lanes, classes, _mm512_set1_epi8(BUSTER_TYPED_CLASS_VECTOR)) != 0;
    }
    return found;
}

static bool tier0_layout_frame(const Tier0Function* function, Tier0Frame* frame, Tier0Home* homes, const uint32_t* references)
{
    const bool object_parameters = frame->object_parameters;
    uint64_t outgoing = 0;
    for (uint32_t c = 0; c < function->call_count; c += 1)
    {
        outgoing = function->calls[c].stack_bytes > outgoing ? function->calls[c].stack_bytes : outgoing;
    }
    // With entries that move rsp, a multiple of 16: where an allocation starts, aligned, above the outgoing arguments.
    uint64_t offset = frame->moves ? (outgoing + 15) & ~UINT64_C(15) : (outgoing + 7) & ~UINT64_C(7);
    bool valid = offset <= INT32_MAX;
    frame->outgoing = valid ? (uint32_t)offset : 0;
    frame->ocl_area = frame->outgoing;
    // A returns_twice callee can resume after intervening calls reused the outgoing area or the spills of another call.
    frame->ocl_per_call = function->returns_twice || function->calls_returns_twice;
    if (__builtin_expect(function->call_avx512_ocl != 0, 0))
    {
        const uint32_t slots = frame->ocl_per_call ? function->call_avx512_ocl_count : 1;
        offset += (uint64_t)BUSTER_TIER0_OCL_SAVE_BYTES * slots;
    }
    valid = valid && offset <= INT32_MAX;
    frame->save_area = valid ? (uint32_t)offset : 0;
    // A function that calls __builtin_setjmp gives each call a save region of its own (tier0_emit_call), so that what a call
    // saved below its arguments is still there when a longjmp resumes after it, whatever calls ran since.
    offset += 8 * (uint64_t)frame->save_slots * (function->returns_twice ? function->call_count : 1u);
    if ((function->context_call_registers & BUSTER_TIER0_SWIFT_ERROR_REGISTER) != 0)
    {
        frame->swift_error_area = offset <= INT32_MAX ? (uint32_t)offset : 0;
        offset += (uint64_t)BUSTER_ABI_SLOT_BYTES * ((function->returns_twice || function->calls_returns_twice) ? function->call_count : 1u);
    }
    valid = valid && offset <= INT32_MAX;
    frame->fixed_area = valid ? (uint32_t)offset : 0;
    offset += 8 * frame->fixed_slots;
    valid = valid && offset <= INT32_MAX;
    frame->deep_area = valid ? (uint32_t)offset : 0;
    offset += 8 * ((uint64_t)frame->deep_slots + frame->deep_floating_slots);
    const uint64_t memory_depths = frame->memory_depths > BUSTER_TIER0_INTEGER_DEPTHS ? frame->memory_depths : BUSTER_TIER0_INTEGER_DEPTHS;
    if (frame->memory_slots)
    {
        valid = valid && offset <= INT32_MAX;
        frame->memory_area = valid ? (uint32_t)offset : 0;
        offset += BUSTER_TIER0_MEMORY_SLOT_BYTES * memory_depths;
    }
    if (frame->vectors)
    {
        valid = valid && offset <= INT32_MAX;
        frame->vector_area = valid ? (uint32_t)offset : 0;
        offset += BUSTER_TIER0_VECTOR_SLOT_BYTES * memory_depths;
    }
    if (frame->masks)
    {
        valid = valid && offset <= INT32_MAX;
        frame->mask_area = valid ? (uint32_t)offset : 0;
        offset += BUSTER_TIER0_MASK_SLOT_BYTES * (uint64_t)frame->mask_slots;
    }
    const uint64_t deep_slots = (uint64_t)frame->deep_slots + frame->deep_floating_slots;
    if (function->returns_twice && (frame->memory_slots || frame->vectors || frame->masks || deep_slots != 0))
    {
        // Each call's snapshot of the slots a longjmp's resumption after it must find (tier0_returns_twice_snapshot): the
        // memory classes' and the vectors', the masks' (#2465) and the deep values' (#2465).
        const uint64_t depths = frame->memory_slots || frame->vectors ? memory_depths : 0;
        const uint64_t slots = (frame->memory_slots ? BUSTER_TIER0_MEMORY_SLOT_BYTES * depths : 0) + (frame->vectors ? BUSTER_TIER0_VECTOR_SLOT_BYTES * depths : 0);
        const uint64_t masks = frame->masks ? BUSTER_TIER0_MASK_SLOT_BYTES * (uint64_t)frame->mask_slots : 0;
        const uint64_t bytes = slots + masks + 8 * deep_slots;
        valid = valid && offset <= INT32_MAX && bytes <= INT32_MAX;
        frame->snapshot_area = valid ? (uint32_t)offset : 0;
        frame->snapshot_bytes = valid ? (uint32_t)bytes : 0;
        frame->snapshot_depths = valid ? (uint32_t)depths : 0;
        frame->snapshot_masks = valid ? (uint32_t)slots : 0;
        frame->snapshot_deep = valid ? (uint32_t)(slots + masks) : 0;
        offset += bytes * function->call_count;
    }
    if (function->incoming_variadic != 0)
    {
        valid = valid && offset <= INT32_MAX;
        frame->variadic_area = valid ? (uint32_t)offset : 0;
        offset += BUSTER_ABI_SAVE_AREA_BYTES;
    }
    bool aligned = false;
    bool objects = false;
    offset = tier0_frame_slots_vector(function, homes, references, offset, &objects);
    offset = objects ? tier0_frame_objects_vector(function, frame, homes, offset, &aligned) : offset;
    // The stack protector's guard (#3558, Tier0Frame.guard): the 8 bytes past the objects, the frame's highest place but
    // an interrupt service routine's temporaries.
    offset = frame->guard ? (offset + 7) & ~UINT64_C(7) : offset;
    valid = valid && offset <= INT32_MAX;
    frame->guard_area = frame->guard && valid ? (uint32_t)offset : 0;
    offset += frame->guard ? 8 : 0;
    // With the pushes and the return address, a multiple of 16 at every call, for an object aligned to 16, and with a
    // frame pointer, under which every allocation keeps it so; and in a guarded frame, whose check may call
    // __stack_chk_fail from anywhere the body may return (#3558). A realigned frame's rsp is rounded down to its
    // alignment after the reservation instead, which keeps it so too.
    // A preserving function's block below the pushes counts with them (#147, Tier0Frame.preserve_bytes). An interrupt
    // service routine with an error code is entered 8 bytes off a call's alignment (Tier0Function.interrupt).
    const uint64_t above = 8 * frame->pushes + 8 + frame->preserve_bytes;
    const uint64_t entered = above + (frame->interrupt == BUSTER_TIER0_INTERRUPT_ERROR_CODE ? 8 : 0);
    const bool realigned = frame->alignment_log2 != 0;
    if ((frame->calls || aligned || frame->pointer || frame->guard) && !realigned)
    {
        offset = (offset + entered + 15) / 16 * 16 - entered;
    }
    // An interrupt service routine's red zone temporaries (#147, Tier0Frame.temporaries): the frame's top, right below
    // the pushes and the preserve block, from rbp, which neither a realignment nor the body's allocations move; and no
    // place reaches them (a realigned frame's are below its rsp's rounding down, as far below them as the frame's size).
    offset += frame->interrupt != 0 ? 8 * BUSTER_TIER0_TEMPORARIES : 0;
    valid = valid && offset <= INT32_MAX;
    frame->size = valid ? (uint32_t)offset : 0;
    // The incoming area: past the frame, the pushes and the return address from rsp, or in a realigned frame, whose rsp is
    // at a distance from them no one knows, past rbp's push and the return address from rbp.
    const uint64_t incoming = realigned ? 16 : offset + above;
    frame->incoming_base = realigned ? X86_REGISTER_RBP : X86_REGISTER_RSP;
    frame->incoming = incoming <= INT32_MAX ? (int32_t)incoming : 0;
    // A tail call's stack arguments' copy reaches as far as the function's own incoming ones (tier0_emit_tail's).
    valid = valid && (function->call_tails == 0 || incoming + (function->result.callee_pop_slots != 0 ? (uint64_t)function->result.callee_pop_slots * BUSTER_ABI_SLOT_BYTES : tier0_incoming_bytes(function)) <= INT32_MAX);
    if (function->incoming_variadic != 0)
    {
        const uint64_t overflow = incoming + function->incoming_variadic->stack_bytes;
        valid = valid && overflow <= INT32_MAX;
        frame->overflow_area = valid ? (uint32_t)overflow : 0;
    }
    for (uint32_t l = 0; l < function->local_count; l += 1)
    {
        const uint32_t role = function->local_flags[l] & BUSTER_TYPED_LOCAL_ADDRESS_ONLY;
        if (role == BUSTER_TYPED_LOCAL_REGISTER_SAVE_AREA || role == BUSTER_TYPED_LOCAL_OVERFLOW_ARG_AREA)
        {
            const bool save_area = role == BUSTER_TYPED_LOCAL_REGISTER_SAVE_AREA;
            homes[l].displacement = (int32_t)(save_area ? frame->variadic_area : frame->overflow_area);
            homes[l].reg = save_area ? X86_REGISTER_RSP : frame->incoming_base;
            homes[l].mode = BUSTER_X86_MEMORY_BASE;
        }
    }
    // Every incoming slot the prologue reads or a home keeps in reach of a 32-bit displacement.
    for (uint32_t p = 0; p < function->parameter_count; p += 1)
    {
        const uint32_t kind = function->parameters[p].kind;
        if (kind == BUSTER_ABI_LOCATION_STACK || kind == BUSTER_ABI_LOCATION_SPLIT || kind == BUSTER_ABI_LOCATION_STACK_PARTS)
        {
            const uint64_t place = incoming + function->parameters[p].stack_offset;
            valid = valid && place <= INT32_MAX;
            if (!homes[p].is_register && (object_parameters ? tier0_parameter_in_place(function, p) : kind == BUSTER_ABI_LOCATION_STACK))
            {
                homes[p].displacement = valid ? (int32_t)place : 0;
                homes[p].reg = frame->incoming_base;
                homes[p].mode = BUSTER_X86_MEMORY_BASE;
            }
        }
    }
    // With a frame pointer, every memory home from rbp, which is the frame's size and the pushes after rbp's above rsp:
    // the homes' displacements less that, each between -2^31 and the displacement it was. A realigned frame's places stay
    // rsp's, or with entries that move rsp become r15's (`based`), which holds rsp as the prologue leaves it: with no bias.
    const bool biased = frame->pointer && !realigned;
    frame->base = frame->based ? X86_REGISTER_R15 : biased ? X86_REGISTER_RBP : X86_REGISTER_RSP;
    valid = valid && (!biased || offset + 8 * (frame->pushes - 1) + frame->preserve_bytes <= INT32_MAX);
    frame->bias = valid && biased ? (int32_t)-(int64_t)(offset + 8 * (frame->pushes - 1) + frame->preserve_bytes) : 0;
    // An interrupt service routine's frame has a frame pointer, its temporaries the frame's top 128 bytes from rbp.
    valid = valid && (frame->interrupt == 0 || frame->pointer);
    frame->temporaries = frame->interrupt != 0 && valid ? (int32_t)-(int64_t)(8 * (frame->pushes - 1) + frame->preserve_bytes + 8 * BUSTER_TIER0_TEMPORARIES) : 0;
    for (uint32_t l = 0; l < function->local_count && frame->base != X86_REGISTER_RSP; l += 1)
    {
        if (!homes[l].is_register && homes[l].reg == X86_REGISTER_RSP && homes[l].mode == BUSTER_X86_MEMORY_BASE)
        {
            homes[l].displacement = (int32_t)((int64_t)homes[l].displacement + frame->bias);
            homes[l].reg = frame->base;
        }
    }
    return valid;
}

// ---------------------------------------------------------------------------------------------------------------------
// Holes and expansion

typedef struct Tier0Holes Tier0Holes;
struct Tier0Holes
{
    uint64_t k;
    Tier0Home a;
    Tier0Home b;
    uint8_t registers[8];
};
_Static_assert(sizeof(Tier0Holes) == BUSTER_TIER0_HOLE_BYTES, "the hole block is 32 bytes");
_Static_assert(offsetof(Tier0Holes, a) == BUSTER_TIER0_HOLE_A && offsetof(Tier0Holes, b) == BUSTER_TIER0_HOLE_B, "the hole block's layout");
_Static_assert(offsetof(Tier0Holes, registers) == BUSTER_TIER0_HOLE_REGISTERS, "the hole block's layout");

// The registers around each depth, for the hole blocks: entry d holds the integer stack's registers at d - 2, d - 1 and
// d, and the floating stack's, as R2, R1, R0, X2, X1 and X0 (0 where the table has none, which no template uses).
#define BUSTER_TIER0_WINDOWS 32
static BUSTER_BAKED_UNIT uint32_t tier0_integer_window[BUSTER_TIER0_WINDOWS] __attribute__((aligned(64)));
static BUSTER_BAKED_UNIT uint32_t tier0_floating_window[BUSTER_TIER0_WINDOWS] __attribute__((aligned(64)));

static void tier0_build_windows(void)
{
    for (int32_t d = 0; d < BUSTER_TIER0_WINDOWS; d += 1)
    {
        uint32_t integer = 0;
        uint32_t floating = 0;
        for (int32_t k = 0; k < 3; k += 1)
        {
            const int32_t depth = d - 2 + k;
            integer |= (uint32_t)(depth >= 0 && depth < BUSTER_TIER0_INTEGER_DEPTHS ? tier0_integer_depths[depth] : 0) << (8 * k);
            floating |= (uint32_t)(depth >= 0 && depth < BUSTER_TIER0_FLOATING_DEPTHS ? depth : 0) << (8 * k);
        }
        tier0_integer_window[d] = integer;
        tier0_floating_window[d] = floating;
    }
}

// Entry i's hole block, for its template: K, A, B and the registers around its depths (R2, R1 and R0 in bytes 0 to 2,
// X2, X1 and X0 in bytes 3 to 5). The bytes no template reads (a home's is_register and padding) are left as they are.
static Tier0Holes tier0_holes_scalar(const Tier0Function* function, const Tier0Entries* entries, const Tier0Home* homes, uint32_t i, const Tier0TemplateInfo* template)
{
    Tier0Holes holes;
    holes.k = 0;
    holes.a = homes[0];
    holes.b = homes[0];
    if (template->k_offset != BUSTER_TIER0_NO_OFFSET)
    {
        holes.k = function->values[i - template->k_offset];
        if (template->k_scale != BUSTER_TIER0_NO_OFFSET)
        {
            holes.k *= function->values[i - template->k_scale];
        }
    }
    if (template->a_offset != BUSTER_TIER0_NO_OFFSET)
    {
        holes.a = homes[function->values[i - template->a_offset]];
    }
    if (template->b_offset != BUSTER_TIER0_NO_OFFSET)
    {
        holes.b = homes[function->values[i - template->b_offset]];
    }
    else if (template->b_own != 0)
    {
        holes.b = homes[function->values[i]];
    }
    const uint32_t depth = entries->depths[i] & (BUSTER_TIER0_WINDOWS - 1);
    const uint32_t floating = entries->floating_depths[i] & (BUSTER_TIER0_WINDOWS - 1);
    const uint64_t registers = (uint64_t)tier0_integer_window[depth] | (uint64_t)tier0_floating_window[floating] << 24;
    memcpy(holes.registers, &registers, sizeof(registers));
    return holes;
}

static uint8_t tier0_register_of(uint8_t source, const Tier0Holes* holes)
{
    uint8_t reg = 0;
    if (source >= BUSTER_TIER0_SOURCE_R2 && source <= BUSTER_TIER0_SOURCE_X0)
    {
        reg = holes->registers[source - BUSTER_TIER0_SOURCE_R2];
    }
    else if (source == BUSTER_TIER0_SOURCE_A)
    {
        reg = holes->a.reg;
    }
    else if (source == BUSTER_TIER0_SOURCE_B)
    {
        reg = holes->b.reg;
    }
    else if ((source & BUSTER_TIER0_SOURCE_FIXED) != 0)
    {
        reg = (uint8_t)(source & ~BUSTER_TIER0_SOURCE_FIXED);
    }
    return reg;
}

// A record from its specification, field by field: the deep entries' expansion (tier0_emit_deep; the blocks' copies the
// compiled bytes). Always inlined.
static inline __attribute__((always_inline)) X86Instruction tier0_record_scalar(const Tier0RecordSpec* spec, const Tier0Holes* holes)
{
    X86Instruction record;
    memset(&record, 0, sizeof(record));
    record.form = (uint16_t)(spec->form | ((spec->flags & BUSTER_TIER0_RECORD_FIXUP) != 0 ? BUSTER_X86_FORM_FIXUP : 0));
    if (spec->immediate_kind == BUSTER_TIER0_IMMEDIATE_STATIC)
    {
        record.immediate = spec->immediate;
        record.displacement = spec->displacement;
    }
    else if (spec->immediate_kind == BUSTER_TIER0_IMMEDIATE_K)
    {
        record.immediate = (int32_t)(uint32_t)holes->k;
    }
    record.reg = tier0_register_of(spec->reg, holes);
    switch (spec->rm_kind)
    {
    case BUSTER_TIER0_RM_REGISTER:
        record.rm = tier0_register_of(spec->rm, holes);
        break;
    case BUSTER_TIER0_RM_HOME_A:
    case BUSTER_TIER0_RM_HOME_B:
    {
        const Tier0Home* home = spec->rm_kind == BUSTER_TIER0_RM_HOME_A ? &holes->a : &holes->b;
        record.rm = home->reg;
        record.mode = home->mode;
        record.displacement = home->displacement;
        break;
    }
    case BUSTER_TIER0_RM_BASE:
        record.rm = tier0_register_of(spec->rm, holes);
        record.mode = BUSTER_X86_MEMORY_BASE;
        break;
    case BUSTER_TIER0_RM_BASE_K:
        record.rm = tier0_register_of(spec->rm, holes);
        record.mode = BUSTER_X86_MEMORY_BASE;
        record.displacement = (int32_t)(uint32_t)holes->k;
        break;
    case BUSTER_TIER0_RM_BASE_INDEX:
        record.rm = tier0_register_of(spec->rm, holes);
        record.index = tier0_register_of(spec->index, holes);
        record.mode = (uint8_t)BUSTER_X86_MEMORY_BASE_INDEX(spec->scale);
        break;
    case BUSTER_TIER0_RM_RIP:
        record.mode = BUSTER_X86_MEMORY_RIP;
        break;
    case BUSTER_TIER0_RM_ABSOLUTE:
        record.mode = BUSTER_X86_MEMORY_ABSOLUTE;
        record.displacement = spec->displacement;
        break;
    default:
        break;
    }
    return record;
}

// ---------------------------------------------------------------------------------------------------------------------
// The deferred entries

// The immediates' choice requests, gathered by emission: each CHOICE record's index, row, value and context.
typedef struct Tier0Choices Tier0Choices;
struct Tier0Choices
{
    uint32_t* records;
    uint16_t* rows;
    int64_t* values;
    uint16_t* contexts;
    uint16_t* forms;
    uint32_t count;
};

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

// mov [rsp + offset], reg and back (from rbp with a frame pointer: Tier0Frame's base and bias), 64-bit (a general
// register) or as a double (an XMM one, BUSTER_TIER0_XMM's).
static void tier0_spill(Tier0Writer* writer, const Tier0Frame* frame, uint32_t reg, uint32_t offset, bool load)
{
    const bool xmm = reg >= 16;
    const uint32_t form = xmm ? (load ? X86_FORM_MOVSD_X_XM64 : X86_FORM_MOVSD_XM64_X) : (load ? X86_FORM_MOV_R64_RM64 : X86_FORM_MOV_RM64_R64);
    tier0_put(writer, tier0_instruction(form, (uint8_t)(reg & 15), frame->base, BUSTER_X86_MEMORY_BASE, (int32_t)((int64_t)offset + frame->bias), 0));
}

// A register move, general (64-bit) or XMM (movaps).
static void tier0_move(Tier0Writer* writer, uint32_t to, uint32_t from)
{
    const bool xmm = to >= 16;
    tier0_put(writer, tier0_instruction(xmm ? X86_FORM_MOVAPS_X_XM : X86_FORM_MOV_R64_RM64, (uint8_t)(to & 15), (uint8_t)(from & 15), 0, 0, 0));
}

// The argument moves at once: each destination register gets its source's value, every register below 32. The sources
// are distinct, as are the destinations, so the moves form paths and cycles (of general registers alone: a call's
// floating arguments only move down, and xchg has no XMM form), on bitmasks: a move whose destination no
// other move still reads goes first (the lowest such register); when none is left, the rest are cycles, and an xchg of
// the lowest destination with its source settles that move, the move that read the destination reading the source
// instead. A path's move takes a record, and a cycle of n moves n - 1 (its last move becomes a register's own). Always
// inlined, as it was with one caller: every call's moves go through it, and the second caller, an aggregate's XMM moves
// (tier0_aggregate_moves), would otherwise put a call of it in every call's emission.
static inline __attribute__((always_inline)) void tier0_parallel_moves(Tier0Writer* writer, const uint8_t* to, const uint8_t* from, uint32_t count)
{
    uint8_t source_of[32];
    uint8_t reader_of[32];
    uint32_t pending = 0;
    uint32_t sources = 0;
    for (uint32_t k = 0; k < count; k += 1)
    {
        if (to[k] != from[k])
        {
            source_of[to[k]] = from[k];
            reader_of[from[k]] = to[k];
            pending |= 1u << to[k];
            sources |= 1u << from[k];
        }
    }
    while (pending != 0)
    {
        const uint32_t ready = pending & ~sources;
        const uint32_t destination = (uint32_t)__builtin_ctz(ready != 0 ? ready : pending);
        const uint32_t source = source_of[destination];
        pending &= ~(1u << destination);
        if (ready != 0)
        {
            tier0_move(writer, destination, source);
            sources &= ~(1u << source);
        }
        else
        {
            tier0_put(writer, tier0_instruction(X86_FORM_XCHG_RM64_R64, (uint8_t)source, (uint8_t)destination, 0, 0, 0));
            const uint32_t reader = reader_of[destination];
            source_of[reader] = (uint8_t)source;
            reader_of[source] = (uint8_t)reader;
            sources &= ~(1u << destination);
            if (reader == source)
            {
                pending &= ~(1u << source);
                sources &= ~(1u << source);
            }
        }
    }
}

// A narrow integer extended to 32 bits in its register, as the convention has the caller do for an argument.
static void tier0_extend(Tier0Writer* writer, uint32_t class, uint32_t reg)
{
    if (tier0_class_integer(class) && tier0_class_bytes(class) < 4)
    {
        tier0_put(writer, tier0_instruction(tier0_load_form(class), (uint8_t)reg, (uint8_t)reg, 0, 0, 0));
    }
}

static inline bool tier0_copy_moves(uint64_t value)
{
    return value > BUSTER_TIER0_MAX_COPY_BYTES;
}

static inline uint64_t tier0_move_value(uint32_t bytes, uint32_t width)
{
    return bytes + (width == 64 ? BUSTER_TIER0_MOVE_ZMM_BIAS : width == 32 ? BUSTER_TIER0_MOVE_YMM_BIAS : BUSTER_TIER0_MOVE_XMM_BIAS);
}

static inline uint32_t tier0_copy_bytes(uint64_t value)
{
    const uint32_t bias = value > BUSTER_TIER0_MOVE_YMM_LAST ? BUSTER_TIER0_MOVE_ZMM_BIAS :
                          value > BUSTER_TIER0_MOVE_XMM_LAST ? BUSTER_TIER0_MOVE_YMM_BIAS :
                          tier0_copy_moves(value) ? BUSTER_TIER0_MOVE_XMM_BIAS : 0;
    return (uint32_t)value - bias;
}

static inline uint32_t tier0_move_shift(uint64_t value)
{
    return value > BUSTER_TIER0_MOVE_YMM_LAST ? 6 : value > BUSTER_TIER0_MOVE_XMM_LAST ? 5 : 4;
}

static inline uint32_t tier0_move_pieces(uint64_t value)
{
    return 1 + ((tier0_copy_bytes(value) - 1) >> tier0_move_shift(value));
}

// The widest piece a copy of `size` bytes uses: 8 for a small aggregate, 16 for a larger one.
static uint32_t tier0_copy_width(uint32_t size)
{
    return size <= BUSTER_TIER0_COPY_NARROW_BYTES ? 8 : 16;
}

// `size` bytes copied from [from + from_displacement] to [to + to_displacement], the ranges the same or apart, a piece
// at a time, the last piece ending at the end: an 8-byte one as a load and a store of `general`; a 16-byte one through
// XMM register `xmm`, loaded whole or, with `halves`, as two 8-byte loads into its halves, and stored whole; below 8,
// one or two of a general register's 4, 2 or 1 bytes. Each piece's loads come before its store, so overlapping pieces
// copy what they would apart. A COPY's records, and a call's aggregates' (tier0_emit_call).
static void tier0_copy(Tier0Writer* writer, uint8_t to, int32_t to_displacement, uint8_t from, int32_t from_displacement, uint32_t size, uint8_t general, uint8_t xmm, bool halves)
{
    const uint32_t width = tier0_copy_width(size);
    if (size >= width)
    {
        for (uint32_t offset = 0; offset < size; offset += width)
        {
            const int32_t at = (int32_t)(offset + width <= size ? offset : size - width);
            if (width == 16 && halves)
            {
                tier0_put(writer, tier0_instruction(X86_FORM_MOVSD_X_XM64, xmm, from, BUSTER_X86_MEMORY_BASE, from_displacement + at, 0));
                tier0_put(writer, tier0_instruction(X86_FORM_MOVHPS_X_M64, xmm, from, BUSTER_X86_MEMORY_BASE, from_displacement + at + 8, 0));
            }
            else
            {
                const uint32_t load = width == 16 ? X86_FORM_MOVUPS_X_XM : X86_FORM_MOV_R64_RM64;
                tier0_put(writer, tier0_instruction(load, width == 16 ? xmm : general, from, BUSTER_X86_MEMORY_BASE, from_displacement + at, 0));
            }
            const uint32_t store = width == 16 ? X86_FORM_MOVUPS_XM_X : X86_FORM_MOV_RM64_R64;
            tier0_put(writer, tier0_instruction(store, width == 16 ? xmm : general, to, BUSTER_X86_MEMORY_BASE, to_displacement + at, 0));
        }
    }
    else
    {
        const uint32_t piece = size >= 4 ? 4 : size >= 2 ? 2 : 1;
        const uint32_t load = piece == 4 ? X86_FORM_MOV_R32_RM32 : piece == 2 ? X86_FORM_MOVZX_R32_RM16 : X86_FORM_MOVZX_R32_RM8;
        const uint32_t store = piece == 4 ? X86_FORM_MOV_RM32_R32 : piece == 2 ? X86_FORM_MOV_RM16_R16 : X86_FORM_MOV_RM8_R8;
        tier0_put(writer, tier0_instruction(load, general, from, BUSTER_X86_MEMORY_BASE, from_displacement, 0));
        tier0_put(writer, tier0_instruction(store, general, to, BUSTER_X86_MEMORY_BASE, to_displacement, 0));
        if (size > piece)
        {
            tier0_put(writer, tier0_instruction(load, general, from, BUSTER_X86_MEMORY_BASE, from_displacement + (int32_t)(size - piece), 0));
            tier0_put(writer, tier0_instruction(store, general, to, BUSTER_X86_MEMORY_BASE, to_displacement + (int32_t)(size - piece), 0));
        }
    }
}

// Keep every source piece in a register before writing either overlapping range. The last piece ends at the size.
static void tier0_copy_move(Tier0Writer* writer, uint8_t to, uint8_t from, uint64_t value, uint8_t xmm)
{
    const uint32_t size = tier0_copy_bytes(value);
    const uint32_t width = 1u << tier0_move_shift(value);
    const uint32_t pieces = tier0_move_pieces(value);
    const uint32_t load = width == 64 ? X86_FORM_VMOVDQU64_Z_ZM512 : width == 32 ? X86_FORM_VMOVDQU_Y_YM256 : X86_FORM_MOVUPS_X_XM;
    const uint32_t store = width == 64 ? X86_FORM_VMOVDQU64_ZM512_Z : width == 32 ? X86_FORM_VMOVDQU_YM256_Y : X86_FORM_MOVUPS_XM_X;
    for (uint32_t p = 0; p < pieces; p += 1)
    {
        const int32_t at = (int32_t)(p + 1 < pieces ? width * p : size - width);
        tier0_put(writer, tier0_instruction(load, (uint8_t)(xmm + p), from, BUSTER_X86_MEMORY_BASE, at, 0));
    }
    for (uint32_t p = pieces; p-- > 0;)
    {
        const int32_t at = (int32_t)(p + 1 < pieces ? width * p : size - width);
        tier0_put(writer, tier0_instruction(store, (uint8_t)(xmm + p), to, BUSTER_X86_MEMORY_BASE, at, 0));
    }
}

// How many records tier0_copy writes for `size` bytes (at least 1): a load and a store per piece, and a second load per
// 16-byte piece with `halves`; below 8, two or four.
static uint32_t tier0_copy_records(uint32_t size, bool halves)
{
    const uint32_t width = tier0_copy_width(size);
    const uint32_t piece = size >= 4 ? 4 : size >= 2 ? 2 : 1;
    const uint32_t per_piece = width == 16 && halves ? 3 : 2;
    return size >= width ? per_piece * ((size + width - 1) / width) : size > piece ? 4 : 2;
}

// Whether COPY entry `i`'s source is a local object's bytes (#2693): its address the entry before it pushed, a
// LOCAL_ADDRESS, or a member's, LOCAL_ADDRESS, CONST and PTR_ADD (check_lower_offset). The lowering's locals are
// built by their fields' stores, often just before a copy reads them (an initializer, member assignments, a call's
// result object), so such a copy loads 8-byte halves. A jump into the entries can bring another source; this only
// chooses the copy's shape, never its bytes.
static bool tier0_copy_local_source(const Tier0Function* function, uint32_t i)
{
    const uint8_t* kinds = function->kinds;
    const bool whole = i >= 1 && kinds[i - 1] == BUSTER_TYPED_LOCAL_ADDRESS;
    const bool member = i >= 3 && kinds[i - 1] == BUSTER_TYPED_PTR_ADD && kinds[i - 2] == BUSTER_TYPED_CONST && kinds[i - 3] == BUSTER_TYPED_LOCAL_ADDRESS;
    return whole || member;
}

// The red zone temporary `t`'s place below rsp (BUSTER_TIER0_TEMPORARIES), or an interrupt service routine's in its frame,
// from rbp (Tier0Writer.frame_temporaries).
static int32_t tier0_temporary(const Tier0Writer* writer, uint32_t t)
{
    return writer->frame_temporaries ? writer->temporaries + 8 * (int32_t)t : -8 * (int32_t)(t + 1);
}

// The register the temporaries' places are from: rsp, or an interrupt service routine's rbp.
static uint8_t tier0_temporary_base(const Tier0Writer* writer)
{
    return writer->frame_temporaries ? X86_REGISTER_RBP : X86_REGISTER_RSP;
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

// Part `part` of an aggregate whose address is in `base` loaded into its register as tier0_parts_of says: one load of its
// width, the 8 bytes that end where it ends shifted down, or 8 bytes from red zone temporary `temporary`, which holds its
// bytes.
static void tier0_load_part(Tier0Writer* writer, Tier0Part part, uint8_t base, uint32_t temporary)
{
    const bool xmm = part.reg >= 16;
    const uint8_t reg = (uint8_t)(part.reg & 15);
    if (part.load == BUSTER_TIER0_PART_TEMPORARY)
    {
        const uint32_t form = xmm ? X86_FORM_MOVSD_X_XM64 : X86_FORM_MOV_R64_RM64;
        tier0_put(writer, tier0_instruction(form, reg, tier0_temporary_base(writer), BUSTER_X86_MEMORY_BASE, tier0_temporary(writer, temporary), 0));
    }
    else if (part.load == BUSTER_TIER0_PART_OVERLAP)
    {
        tier0_put(writer, tier0_instruction(X86_FORM_MOV_R64_RM64, reg, base, BUSTER_X86_MEMORY_BASE, (int32_t)part.offset + part.bytes - 8, 0));
        tier0_put(writer, tier0_instruction(X86_FORM_SHR_RM64_IMM8, 0, reg, BUSTER_X86_REGISTER_DIRECT, 0, 8 * (8 - part.bytes)));
    }
    else if (xmm && tier0_vector_payload(part.bytes))
    {
        // A payload no register is as wide as (#2113), in pieces that stay inside it.
        X86Instruction records[3];
        const uint32_t count = tier0_payload_load(reg, part.bytes, base, part.offset, records);
        for (uint32_t k = 0; k < count; k += 1)
        {
            tier0_put(writer, records[k]);
        }
    }
    else
    {
        const uint32_t form = xmm ? (part.bytes == 64   ? X86_FORM_VMOVDQU64_Z_ZM512
                                     : part.bytes == 32 ? X86_FORM_VMOVDQU_Y_YM256
                                     : part.bytes == 16 ? X86_FORM_MOVUPS_X_XM
                                     : part.bytes == 8  ? X86_FORM_MOVSD_X_XM64
                                     : part.bytes == 2  ? X86_FORM_PINSRW_X_RM32_IMM8
                                                        : X86_FORM_MOVSS_X_XM32)
                                  : part.bytes == 8 ? X86_FORM_MOV_R64_RM64 : part.bytes == 4 ? X86_FORM_MOV_R32_RM32 : part.bytes == 2 ? X86_FORM_MOVZX_R32_RM16 : X86_FORM_MOVZX_R32_RM8;
        tier0_put(writer, tier0_instruction(form, reg, base, BUSTER_X86_MEMORY_BASE, part.offset, 0));
    }
}

// How many records tier0_load_part writes: a payload's pieces (#2113), 2 or 3.
static uint32_t tier0_part_records(Tier0Part part)
{
    const bool payload = part.reg >= 16 && part.reg != BUSTER_TIER0_PART_STACK && tier0_vector_payload(part.bytes);
    return part.load == BUSTER_TIER0_PART_OVERLAP ? 2 : payload ? (part.bytes == 56 ? 3u : 2u) : 1;
}

// A register's part stored whole at `offset` in the object at `home`: 8 bytes, or 16 for a vector's XMM register, and
// 32 or 64 for its YMM or ZMM register (vmovdqu, which AVX has, for 32; vmovdqu64, AVX-512F's, for 64, a ZMM register
// being AVX-512F's); a payload that no register is as wide as (#2113) in pieces that stay inside it, which lose the
// register's value (tier0_payload_store).
static void tier0_store_part(Tier0Writer* writer, uint8_t reg, uint32_t bytes, Tier0Home home, uint32_t offset, bool narrow)
{
    if (narrow && bytes <= 2)
    {
        if (reg >= 16)
        {
            tier0_put(writer, tier0_instruction(X86_FORM_MOVQ_RM64_X, (uint8_t)(reg & 15), X86_REGISTER_R11, BUSTER_X86_REGISTER_DIRECT, 0, 0));
            reg = X86_REGISTER_R11;
        }
        tier0_put(writer, tier0_instruction(bytes == 1 ? X86_FORM_MOV_RM8_R8 : X86_FORM_MOV_RM16_R16, reg, home.reg, home.mode, home.displacement + (int32_t)offset, 0));
        return;
    }
    const uint32_t vector = bytes == 64   ? X86_FORM_VMOVDQU64_ZM512_Z
                            : bytes == 32 ? X86_FORM_VMOVDQU_YM256_Y
                            : bytes == 16 ? X86_FORM_MOVUPS_XM_X
                            : narrow ? X86_FORM_MOVSS_XM32_X
                                          : X86_FORM_MOVSD_XM64_X;
    const uint32_t form = reg >= 16 ? vector : narrow ? X86_FORM_MOV_RM32_R32 : X86_FORM_MOV_RM64_R64;
    X86Instruction records[4];
    const uint32_t count = reg >= 16 && tier0_vector_payload(bytes) ? tier0_payload_store((uint8_t)(reg & 15), bytes, home.reg, home.mode, home.displacement + (int32_t)offset, records) : 0;
    for (uint32_t k = 0; k < count; k += 1)
    {
        tier0_put(writer, records[k]);
    }
    if (count == 0)
    {
        tier0_put(writer, tier0_instruction(form, (uint8_t)(reg & 15), home.reg, home.mode, home.displacement + (int32_t)offset, 0));
    }
}

// How many records tier0_store_part writes: a payload's pieces (#2113), 2 to 4.
static uint32_t tier0_store_records(uint8_t reg, uint32_t bytes, bool half)
{
    const bool payload = reg >= 16 && tier0_vector_payload(bytes);
    return half && reg >= 16 && bytes == 2 ? 2 : !payload ? 1 : bytes == 48 ? 2 : bytes == 56 ? 4 : 3;
}

// The depths each stack reaches, as selection takes them.
typedef struct Tier0Tops Tier0Tops;
struct Tier0Tops
{
    int32_t integer;
    int32_t floating;
};

// What a function's aggregate arguments (argument_sizes) need at their calls besides the moves, both selections' touches,
// the stacks' tops past `tops`: at a call, its integer stack's first free register, the general scratch of a copy of at
// most BUSTER_TIER0_COPY_NARROW_BYTES bytes (a SPLIT argument's stack part, an aggregate on the stack, a TEMPORARY
// part's bytes), and its floating stack's, the XMM scratch of a larger copy. A pass of its own, which the selections
// make over a function with argument_sizes alone, after their loops over the entries, which then carry nothing for it
// (every call is deferred, and an unsupported entry fails the compile whatever the depths).
static Tier0Tops tier0_select_scratch(const Tier0Function* function, const Tier0Entries* entries, Tier0Tops tops)
{
    for (uint32_t i = 0; i < function->count; i += 1)
    {
        bool general = false;
        bool xmm = false;
        if ((function->kinds[i] == BUSTER_TYPED_CALL || function->kinds[i] == BUSTER_TYPED_TAIL_CALL) && entries->absorbed[i] == 0)
        {
            const uint32_t call = (uint32_t)function->values[i];
            const uint32_t first = function->call_first[call];
            for (uint32_t a = 0; a < function->call_argument_counts[call]; a += 1)
            {
                const uint32_t size = function->argument_sizes[first + a];
                const AbiLocation location = function->argument_locations[first + a];
                Tier0Part parts[BUSTER_ABI_SWIFT_MAX_PARTS];
                const uint32_t count = size != 0 ? tier0_location_parts(location, size, parts) : 0;
                for (uint32_t k = 0; k < count; k += 1)
                {
                    general |= parts[k].reg == BUSTER_TIER0_PART_STACK || parts[k].load == BUSTER_TIER0_PART_TEMPORARY;
                }
                const uint32_t copied = tier0_whole_bytes(location, size);
                general |= copied != 0 && copied <= BUSTER_TIER0_COPY_NARROW_BYTES && tier0_aggregate_whole(location);
                xmm |= copied > BUSTER_TIER0_COPY_NARROW_BYTES && tier0_aggregate_whole(location);
            }
        }
        const int32_t depth = entries->depths[i];
        const int32_t floating = entries->floating_depths[i];
        tops.integer = general && depth > tops.integer ? depth : tops.integer;
        tops.floating = xmm && floating > tops.floating ? floating : tops.floating;
    }
    return tops;
}

// A call's aggregate argument in registers as tier0_emit_call places it: the register its address is in, its parts and
// each TEMPORARY one's red zone temporary, and the register that holds its address while its general parts load.
typedef struct Tier0CallAggregate Tier0CallAggregate;
struct Tier0CallAggregate
{
    Tier0Part parts[BUSTER_ABI_SWIFT_MAX_PARTS];
    uint8_t temporaries[BUSTER_ABI_SWIFT_MAX_PARTS];
    uint8_t count;
    uint8_t source;
    uint8_t holder;
};

// A call's aggregate arguments (argument_sizes) after its values' stores, before the moves (tier0_emit_call's), each in
// `aggregates` in the arguments' order: on the stack whole, its bytes copied into its slots; else its parts (none for one
// ignored), a SPLIT one's stack part copied into its slot and a TEMPORARY one's bytes into its red zone temporary, the
// copies through each stack's first free register (tier0_select_scratch's). Returns how many there are. Out of line, as
// tier0_aggregate_moves is: a pass of its own, so that a call's loop over its values carries nothing for them.
static __attribute__((noinline)) uint32_t tier0_place_aggregates(const Tier0Function* function, const Tier0Entries* entries, uint32_t i, uint32_t arguments_base,
                                                                 uint32_t floating_below, Tier0CallAggregate* aggregates, Tier0Writer* writer)
{
    const uint32_t call = (uint32_t)function->values[i];
    const uint32_t first = function->call_first[call];
    const uint8_t general = entries->depths[i] < BUSTER_TIER0_INTEGER_DEPTHS ? tier0_integer_depths[entries->depths[i]] : 0;
    const uint8_t xmm = entries->floating_depths[i];
    uint32_t count = 0;
    uint32_t temporaries = 0;
    uint32_t integer = 0;
    uint32_t floating = 0;
    for (uint32_t a = 0; a < function->call_argument_counts[call]; a += 1)
    {
        const uint32_t size = function->argument_sizes[first + a];
        const AbiLocation location = function->argument_locations[first + a];
        const bool is_floating = tier0_class_floating(function->argument_classes[first + a]);
        const uint8_t source = (uint8_t)(is_floating ? BUSTER_TIER0_XMM(floating_below + floating) : tier0_integer_depths[arguments_base + integer]);
        integer += is_floating ? 0 : 1;
        floating += is_floating ? 1 : 0;
        if (size != 0)
        {
            Tier0CallAggregate* aggregate = &aggregates[count];
            count += 1;
            aggregate->source = source;
            aggregate->holder = source;
            aggregate->count = tier0_aggregate_whole(location) ? 0 : (uint8_t)tier0_location_parts(location, size, aggregate->parts);
            if (tier0_aggregate_whole(location))
            {
                tier0_copy(writer, X86_REGISTER_RSP, (int32_t)location.stack_offset, source, 0, tier0_whole_bytes(location, size), general, xmm, false);
            }
            for (uint32_t k = 0; k < aggregate->count; k += 1)
            {
                const Tier0Part part = aggregate->parts[k];
                aggregate->temporaries[k] = (uint8_t)temporaries;
                if (part.reg == BUSTER_TIER0_PART_STACK)
                {
                    tier0_copy(writer, X86_REGISTER_RSP, (int32_t)(location.stack_offset + part.stack), source, part.offset, part.bytes, general, xmm, false);
                }
                else if (part.load == BUSTER_TIER0_PART_TEMPORARY)
                {
                    tier0_copy(writer, tier0_temporary_base(writer), tier0_temporary(writer, temporaries), source, part.offset, part.bytes, general, xmm, false);
                    temporaries += 1;
                }
            }
        }
    }
    return count;
}

// How many records tier0_place_aggregates and the loads after the moves write for an aggregate argument of `size` bytes
// at `location` (tier0_count_deferred's): a copy on the stack whole, and per part a stack part's copy, a TEMPORARY one's
// copy and load, or its loads; with the last of its general parts' registers in *own (BUSTER_TIER0_PART_STACK for none)
// and the set of them in *own_set.
static uint32_t tier0_aggregate_records(AbiLocation location, uint32_t size, uint8_t* own, uint32_t* own_set)
{
    Tier0Part parts[BUSTER_ABI_SWIFT_MAX_PARTS];
    const bool whole = tier0_aggregate_whole(location);
    const uint32_t part_count = whole ? 0 : tier0_location_parts(location, size, parts);
    uint32_t count = whole ? tier0_copy_records(tier0_whole_bytes(location, size), false) : 0;
    *own = BUSTER_TIER0_PART_STACK;
    *own_set = 0;
    for (uint32_t k = 0; k < part_count; k += 1)
    {
        const Tier0Part part = parts[k];
        const bool general = part.reg < 16;
        count += part.reg == BUSTER_TIER0_PART_STACK ? tier0_copy_records(part.bytes, false)
               : part.load == BUSTER_TIER0_PART_TEMPORARY ? tier0_copy_records(part.bytes, false) + 1 : tier0_part_records(part);
        *own = general ? part.reg : *own;
        *own_set |= general ? 1u << part.reg : 0;
    }
    return count;
}

// The records a call's result object takes after its moves (tier0_emit_call's): the lea of its address into rdi for a
// hidden pointer, or a store per register of a result in registers (tier0_store_result's), a payload's in pieces.
static uint32_t tier0_result_object_records(AbiReturn returned)
{
    uint32_t stores = 0;
    for (uint32_t k = 0; k < BUSTER_ABI_RESULT_PARTS; k += 1)
    {
        const uint8_t reg = returned.registers[k];
        const bool x87 = (reg & BUSTER_ABI_REGISTER_X87) != 0;
        stores += reg == BUSTER_ABI_REGISTER_NONE ? 0u : x87 ? 1u : tier0_store_records(tier0_abi_register(reg), tier0_result_part_bytes(returned, k), abi_swift_direct_result(returned));
    }
    return returned.kind == BUSTER_ABI_RESULT_MEMORY ? 1 : returned.kind == BUSTER_ABI_RESULT_REGISTERS ? stores : 0;
}

// A call's result in registers stored into its object at `home` (tier0_emit_call's and the deep call's): an x87 result's
// parts popped in order, st0's at 0 and st1's 16 bytes on; else each register whole, an eightbyte's at its offset (8 for
// the high one alone, three elements' k-th at 8 * k, st0's popped) and a vector register's at its part's (a split
// vector's k-th at k * part_bytes). Out of line: only
// a call with a result object has it.
static __attribute__((noinline)) void tier0_store_result(Tier0Writer* writer, AbiReturn returned, Tier0Home home)
{
    const bool high = (returned.flags & BUSTER_ABI_FLAG_HIGH) != 0;
    const uint32_t parts = tier0_x87_parts(returned);
    for (uint32_t k = 0; k < parts; k += 1)
    {
        tier0_put(writer, tier0_instruction(X86_FORM_FSTP_M80, 0, home.reg, home.mode, home.displacement + 16 * (int32_t)k, 0));
    }
    for (uint32_t k = 0; k < BUSTER_ABI_RESULT_PARTS && parts == 0; k += 1)
    {
        if (abi_swift_direct_result(returned) && abi_x87_register(returned.registers[k]))
        {
            tier0_put(writer, tier0_instruction(X86_FORM_FSTP_M80, 0, home.reg, home.mode, home.displacement + abi_swift_result_offset(returned, k), 0));
        }
        else if (returned.registers[k] == BUSTER_ABI_REGISTER_X87)
        {
            // The third of three doubles, in st0 (tier0_element_x87, #137), popped.
            tier0_put(writer, tier0_instruction(X86_FORM_FSTP_M64, 0, home.reg, home.mode, home.displacement + 8 * (int32_t)k, 0));
        }
        else if (returned.registers[k] != BUSTER_ABI_REGISTER_NONE)
        {
            const uint32_t bytes = tier0_result_part_bytes(returned, k);
            const uint32_t offset = abi_swift_direct_result(returned) ? abi_swift_result_offset(returned, k) : high ? 8 : k * bytes;
            tier0_store_part(writer, tier0_abi_register(returned.registers[k]), bytes, home, offset, returned.flags == BUSTER_ABI_FLAG_SWIFT_PAIR || (abi_swift_direct_result(returned) && bytes <= 4));
        }
    }
}

// The general registers a call's argument setup writes (tier0_emit_call's): each value's in a register, each aggregate's
// general parts' and an indirect call's r11. Only an aggregate's address in registers asks, so a call with one alone.
static uint32_t tier0_call_written(const Tier0Function* function, uint32_t call)
{
    const uint32_t first = function->call_first[call];
    uint32_t written = function->call_targets[call] == 0 ? 1u << X86_REGISTER_R11 : 0;
    for (uint32_t a = 0; a < function->call_argument_counts[call]; a += 1)
    {
        const uint32_t size = function->argument_sizes[first + a];
        const AbiLocation location = function->argument_locations[first + a];
        const uint8_t destination = tier0_abi_register(location.registers[0]);
        written |= size == 0 && location.kind == BUSTER_ABI_LOCATION_REGISTERS && destination < 16 ? 1u << destination : 0;
        Tier0Part parts[BUSTER_ABI_SWIFT_MAX_PARTS];
        const uint32_t count = size != 0 ? tier0_location_parts(location, size, parts) : 0;
        for (uint32_t k = 0; k < count; k += 1)
        {
            written |= parts[k].reg < 16 ? 1u << parts[k].reg : 0;
        }
    }
    return written;
}

// A call's moves around its aggregates' parts in registers, tier0_emit_call's steps 1 and 2: with XMM parts, the XMM
// moves, then the XMM parts, leaving the general moves in `to` and `from`; then each address that a move or a general
// part would overwrite moved first into the register that holds it while its general parts load (its `holder`), with
// the general moves. Returns how many moves are left.
static __attribute__((noinline)) uint32_t tier0_aggregate_moves(const Tier0Function* function, uint32_t call, Tier0CallAggregate* aggregates, uint32_t aggregate_count,
                                                                uint8_t* to, uint8_t* from, uint32_t moves, Tier0Writer* writer)
{
    bool xmm_parts = false;
    for (uint32_t g = 0; g < aggregate_count; g += 1)
    {
        for (uint32_t k = 0; k < aggregates[g].count; k += 1)
        {
            xmm_parts |= aggregates[g].parts[k].reg != BUSTER_TIER0_PART_STACK && aggregates[g].parts[k].reg >= 16;
        }
    }
    if (xmm_parts)
    {
        uint8_t xmm_to[BUSTER_TIER0_MAX_CALL_ARGUMENTS + 1];
        uint8_t xmm_from[BUSTER_TIER0_MAX_CALL_ARGUMENTS + 1];
        uint32_t xmm_moves = 0;
        uint32_t general_moves = 0;
        for (uint32_t k = 0; k < moves; k += 1)
        {
            xmm_to[xmm_moves] = to[k];
            xmm_from[xmm_moves] = from[k];
            xmm_moves += to[k] >= 16 ? 1 : 0;
            to[general_moves] = to[k];
            from[general_moves] = from[k];
            general_moves += to[k] < 16 ? 1 : 0;
        }
        moves = general_moves;
        tier0_parallel_moves(writer, xmm_to, xmm_from, xmm_moves);
        for (uint32_t g = 0; g < aggregate_count; g += 1)
        {
            for (uint32_t k = 0; k < aggregates[g].count; k += 1)
            {
                const Tier0Part part = aggregates[g].parts[k];
                if (part.reg != BUSTER_TIER0_PART_STACK && part.reg >= 16)
                {
                    tier0_load_part(writer, part, aggregates[g].source, aggregates[g].temporaries[k]);
                }
            }
        }
    }
    // An address waits in its aggregate's last general part's register (its own, unless it is in another of its parts'
    // already), which loads last.
    const uint32_t written = tier0_call_written(function, call);
    for (uint32_t g = 0; g < aggregate_count; g += 1)
    {
        Tier0CallAggregate* aggregate = &aggregates[g];
        uint8_t own = BUSTER_TIER0_PART_STACK;
        bool in_own = false;
        for (uint32_t k = 0; k < aggregate->count; k += 1)
        {
            const uint8_t reg = aggregate->parts[k].reg;
            own = reg < 16 ? reg : own;
            in_own |= reg == aggregate->source;
        }
        if (own != BUSTER_TIER0_PART_STACK && (written >> aggregate->source & 1) != 0)
        {
            aggregate->holder = in_own ? aggregate->source : own;
            to[moves] = aggregate->holder;
            from[moves] = aggregate->source;
            moves += aggregate->holder != aggregate->source ? 1 : 0;
        }
    }
    return moves;
}

// Whether entry i is a memory class's, tier0_emit_x87's or tier0_emit_int128's (a call of class F80 is
// tier0_emit_call's): of a memory class by its key (its own class, or a compare's operands'), or a conversion from one
// (whose variant is its operand's class).
static bool tier0_memory_entry(const Tier0Entries* entries, uint32_t i)
{
    return tier0_class_memory(entries->key_classes[i]) || (entries->key_kinds[i] == BUSTER_TYPED_CONVERT && tier0_class_memory(entries->variants[i]));
}

// Whether a memory class's entry is a 128-bit integer's (tier0_emit_int128's) rather than long double's: no entry
// converts between the two.
static bool tier0_int128_entry(const Tier0Entries* entries, uint32_t i)
{
    return tier0_class_int128(entries->key_classes[i]) || (entries->key_kinds[i] == BUSTER_TYPED_CONVERT && tier0_class_int128(entries->variants[i]));
}

// What a 128-bit integer entry (tier0_emit_int128's) uses besides its slots: up to three scratch registers, from the
// depth registers its operands leave free (a 128-bit operand is in its slot, so the registers from the depth of its
// lowest such operand on, as far as 4), but those its fixed registers take (rax and rdx for MUL, rcx for a shift); the
// highest integer depth among them (-1 for none); and whether it saves rax, rdx or rcx in the fixed slots, where one
// holds a value below its operands. Both selections' tops and its emitter take it from tier0_int128_plan, so that they
// agree.
typedef struct Tier0Int128Plan Tier0Int128Plan;
struct Tier0Int128Plan
{
    uint8_t scratch[3];
    int32_t top;
    bool save_rax;
    bool save_rdx;
    bool save_rcx;
};

// The first `count` depth registers from depth `from` (as far as from + 3), but those in the register set `fixed`, into
// plan->scratch, with the highest depth taken in plan->top. A depth past the table takes rax in its place, with its depth
// as the top, past the table too: selection then refuses the function (TIER0_ERROR_DEPTH), whose code is never made.
static void tier0_int128_take(Tier0Int128Plan* plan, int32_t from, uint32_t fixed, uint32_t count)
{
    uint32_t taken = 0;
    for (int32_t d = from; d < from + 4 && taken < count; d += 1)
    {
        const bool in_table = d >= 0 && d < BUSTER_TIER0_INTEGER_DEPTHS;
        const uint8_t reg = in_table ? tier0_integer_depths[d] : X86_REGISTER_RAX;
        if (d >= 0 && (!in_table || (fixed >> reg & 1) == 0))
        {
            plan->scratch[taken] = reg;
            plan->top = d > plan->top ? d : plan->top;
            taken += 1;
        }
    }
}

// Whether entry i is a 128-bit shift by a constant count (#1397): the count's CONST absorbed (BUSTER_TIER0_VARIANT_CONST),
// the value at depth d − 1 and the count function->values[i − 1], of which the shift takes the low 7 bits, as a count in
// cl does (tier0_emit_int128's).
static bool tier0_int128_constant_shift(const Tier0Entries* entries, uint32_t i)
{
    const uint32_t kind = entries->key_kinds[i];
    return (kind == BUSTER_TYPED_SHL || kind == BUSTER_TYPED_SHR) && tier0_class_int128(entries->key_classes[i]) &&
           entries->variants[i] == BUSTER_TIER0_VARIANT_CONST;
}

// Entry i's plan (Tier0Int128Plan), from its kind and its depth d before it:
//   - CONST: the register at d where the low half is past a sign-extended imm32; DUP, LOAD and LOCAL: the one at d
//     (LOAD's address is at d − 1); STORE and SET: the one at d − 1 (the address is at d − 2); STORE_LOCAL and
//     SET_LOCAL: the one at d − 1, whose value is in its slot;
//   - MUL: two from d − 2, none of them rax or rdx, which hold values below the operands from depths 3 and 5 on (rax is
//     depth 0's register, rdx depth 2's);
//   - SHL and SHR: three from d − 2, none of them rcx (depth 1's register, its count's at depth 2, holding a value below
//     the operands from depth 4 on); by a constant count (tier0_int128_constant_shift), two from d − 1, the value's;
//   - EQ and NE: two from d − 2, the first the result's; ADD, SUB, AND, OR, XOR and the ordered compares: one from d − 2;
//   - CONVERT to or from an integer class: the integer's register, at d − 1; NEG, NOT and CONVERT between I128 and U128:
//     none.
static Tier0Int128Plan tier0_int128_plan(const Tier0Function* function, const Tier0Entries* entries, uint32_t i)
{
    const uint32_t kind = entries->key_kinds[i];
    const uint32_t class = entries->key_classes[i];
    const int32_t depth = entries->depths[i];
    Tier0Int128Plan plan = { { X86_REGISTER_RAX, X86_REGISTER_RAX, X86_REGISTER_RAX }, -1, false, false, false };
    if (kind == BUSTER_TYPED_CONST)
    {
        tier0_int128_take(&plan, depth, 0, tier0_fits_int32((int64_t)function->values[i]) ? 0 : 1);
    }
    else if (kind == BUSTER_TYPED_DUP || kind == BUSTER_TYPED_LOAD || kind == BUSTER_TYPED_LOCAL)
    {
        tier0_int128_take(&plan, depth, 0, 1);
    }
    else if (kind == BUSTER_TYPED_STORE || kind == BUSTER_TYPED_SET || kind == BUSTER_TYPED_STORE_LOCAL || kind == BUSTER_TYPED_SET_LOCAL)
    {
        tier0_int128_take(&plan, depth - 1, 0, 1);
    }
    else if (kind == BUSTER_TYPED_MUL)
    {
        tier0_int128_take(&plan, depth - 2, 1u << X86_REGISTER_RAX | 1u << X86_REGISTER_RDX, 2);
        plan.save_rax = depth > 2;
        plan.save_rdx = depth > 4;
    }
    else if (tier0_int128_constant_shift(entries, i))
    {
        tier0_int128_take(&plan, depth - 1, 0, 2);
    }
    else if (kind == BUSTER_TYPED_SHL || kind == BUSTER_TYPED_SHR)
    {
        tier0_int128_take(&plan, depth - 2, 1u << X86_REGISTER_RCX, 3);
        plan.save_rcx = depth > 3;
    }
    else if (kind == BUSTER_TYPED_EQ || kind == BUSTER_TYPED_NE)
    {
        tier0_int128_take(&plan, depth - 2, 0, 2);
    }
    else if (kind >= BUSTER_TYPED_ADD && kind <= BUSTER_TYPED_GE)
    {
        tier0_int128_take(&plan, depth - 2, 0, 1);
    }
    else if (kind == BUSTER_TYPED_CONVERT && !(tier0_class_int128(class) && tier0_class_int128(entries->variants[i])))
    {
        tier0_int128_take(&plan, depth - 1, 0, 1);
    }
    return plan;
}

// What a memory class's entry (tier0_memory_entry's, not a call) writes besides its slots, both selections', as the
// stacks' tops. Long double's: a compare's result and its scratch (the registers at depth − 2 and − 1), a conversion's
// integer result (− 1, and for a U64 the register at its depth too) and a conversion's floating result (the floating
// stack's depth). A 128-bit integer's: its plan's registers (tier0_int128_plan), and rax and rdx for MUL and rcx for a
// shift into `clobbers`, with `fixed` set where it saves one of them in the fixed slots. And into `slot_top`, the slot
// it writes at its own depth: a leaf's (CONST, DUP, LOCAL), and a long double's from a floating value, which moves to the
// integer stack. Every other slot an entry writes is one at a depth an operand's register had first, which a register's
// top counts: so the slots past the integer table's count (as many as there are slots) show in `slot_top` and the tops.
static void tier0_memory_tops(const Tier0Function* function, const Tier0Entries* entries, uint32_t i, int32_t* integer_top, int32_t* floating_top,
                              int32_t* slot_top, uint32_t* clobbers, bool* fixed)
{
    const int32_t depth = entries->depths[i];
    const uint32_t kind = entries->key_kinds[i];
    const uint32_t class = entries->key_classes[i];
    const bool leaf = kind == BUSTER_TYPED_CONST || kind == BUSTER_TYPED_DUP || kind == BUSTER_TYPED_LOCAL;
    const bool moved = kind == BUSTER_TYPED_CONVERT && tier0_class_x87(class) && tier0_class_floating(entries->variants[i]);
    int32_t integer = -1;
    int32_t floating = -1;
    *slot_top = (leaf || moved) && depth > *slot_top ? depth : *slot_top;
    if (tier0_int128_entry(entries, i))
    {
        const Tier0Int128Plan plan = tier0_int128_plan(function, entries, i);
        integer = plan.top;
        *clobbers |= kind == BUSTER_TYPED_MUL ? 1u << X86_REGISTER_RAX | 1u << X86_REGISTER_RDX : 0;
        *clobbers |= (kind == BUSTER_TYPED_SHL || kind == BUSTER_TYPED_SHR) && !tier0_int128_constant_shift(entries, i) ? 1u << X86_REGISTER_RCX : 0;
        *fixed |= plan.save_rax || plan.save_rdx || plan.save_rcx;
    }
    else
    {
        const bool from_x87 = kind == BUSTER_TYPED_CONVERT && !tier0_class_x87(class);
        integer = kind >= BUSTER_TYPED_EQ && kind <= BUSTER_TYPED_GE ? depth - 1 : -1;
        integer = from_x87 && tier0_class_integer(class) ? (class == BUSTER_TYPED_CLASS_U64 ? depth : depth - 1) : integer;
        const bool literal_copy = function->pool_x87_constants && kind == BUSTER_TYPED_CONST;
        floating = literal_copy || (from_x87 && tier0_class_floating(class)) ? (int32_t)entries->floating_depths[i] : -1;
    }
    *integer_top = integer > *integer_top ? integer : *integer_top;
    *floating_top = floating > *floating_top ? floating : *floating_top;
}

// A memory class's slot of integer depth `depth`, from rsp (or rbp with a frame pointer), as a memory operand of `form`.
static X86Instruction tier0_memory_slot(uint32_t form, const Tier0Frame* frame, uint32_t depth, int32_t offset)
{
    const int64_t displacement = (int64_t)frame->memory_area + BUSTER_TIER0_MEMORY_SLOT_BYTES * (int64_t)depth + offset + frame->bias;
    return tier0_instruction(form, 0, frame->base, BUSTER_X86_MEMORY_BASE, (int32_t)displacement, 0);
}

// A 128-bit integer's half in its slot (`half` 0 for the low one, 1 for the high one, 8 bytes on) as the memory operand of
// `form`, with `reg`.
static X86Instruction tier0_int128_half(uint32_t form, const Tier0Frame* frame, uint32_t depth, uint32_t half, uint8_t reg)
{
    X86Instruction record = tier0_memory_slot(form, frame, depth, 8 * (int32_t)half);
    record.reg = reg;
    return record;
}

// How the 128-bit value entry k makes fills its high half (#1397), as bits: BUSTER_TIER0_INT128_ZERO where the high half is
// zero, BUSTER_TIER0_INT128_SIGN where it is the low half's sign. A CONST's (whose value is 64 bits) is zero in U128 and the
// sign in I128, and both below 2^63; a CONVERT's from an integer class zero from an unsigned class and the sign from a
// signed one, and both from an unsigned class narrower than 64 bits; any other entry's, neither.
#define BUSTER_TIER0_INT128_ZERO 1u
#define BUSTER_TIER0_INT128_SIGN 2u
static uint32_t tier0_int128_extension(const Tier0Function* function, const Tier0Entries* entries, uint32_t k)
{
    const uint32_t kind = function->kinds[k];
    const uint32_t class = function->classes[k];
    const bool made = entries->absorbed[k] == 0 && tier0_class_int128(class);
    uint32_t extension = 0;
    if (made && kind == BUSTER_TYPED_CONST)
    {
        const bool small = (int64_t)function->values[k] >= 0;
        extension = (class == BUSTER_TYPED_CLASS_U128 || small ? BUSTER_TIER0_INT128_ZERO : 0) | (class == BUSTER_TYPED_CLASS_I128 || small ? BUSTER_TIER0_INT128_SIGN : 0);
    }
    else if (made && kind == BUSTER_TYPED_CONVERT && tier0_class_integer(entries->variants[k]))
    {
        const uint32_t from = entries->variants[k];
        const bool is_signed = tier0_class_signed(from);
        extension = (is_signed ? 0 : BUSTER_TIER0_INT128_ZERO) | (is_signed || tier0_class_bytes(from) < 8 ? BUSTER_TIER0_INT128_SIGN : 0);
    }
    return extension;
}

// The extension both operands of the 128-bit MUL at entry i share (#1397), with which their product is their low halves'
// whole product: one mul (BUSTER_TIER0_INT128_ZERO, chosen where both are) or one imul (BUSTER_TIER0_INT128_SIGN); 0 for
// none, and without the labels (Tier0Entries.labels). Its last operand is entry i − 1's, with no label at i. Its first, the
// value at depth d − 2, is the last entry before that whose integer depth after it is d − 1, looked for within
// BUSTER_TIER0_INT128_REACH entries back, where every entry after it keeps the depth at d − 1 or above and none is a label,
// so that no other way into them brings another value, nor does any entry after it write that value again. It reads the
// entries' effects rather than their depths, which a deep function's columns hold as its deep entries' windows
// (tier0_select_deep), so that the choice is the same wherever emission and counting make it.
#define BUSTER_TIER0_INT128_REACH 32
static uint32_t tier0_int128_product(const Tier0Function* function, const Tier0Entries* entries, uint32_t i)
{
    const uint64_t* labels = entries->labels;
    uint32_t extension = labels != 0 && i >= 2 && !tier0_label(labels, i) ? tier0_int128_extension(function, entries, i - 1) : 0;
    uint32_t first = UINT32_MAX;
    bool open = extension != 0;
    // The integer depth after entry k, less the depth before entry i.
    int32_t after = 0;
    uint32_t k = i;
    while (k > 0 && open && first == UINT32_MAX && i - k < BUSTER_TIER0_INT128_REACH)
    {
        k -= 1;
        const int32_t raw = entries->integer_effects[k];
        const bool call = function->kinds[k] == BUSTER_TYPED_CALL || function->kinds[k] == BUSTER_TYPED_TAIL_CALL;
        const int32_t before = after - (raw - (call && raw > 1 ? 256 : 0));
        if (k + 1 < i && tier0_label(labels, k + 1))
        {
            open = false;
        }
        else if (after == -1 && entries->absorbed[k] == 0)
        {
            first = k;
        }
        else
        {
            open = before >= -1 && after >= -1;
        }
        after = before;
    }
    extension &= first != UINT32_MAX ? tier0_int128_extension(function, entries, first) : 0;
    return (extension & BUSTER_TIER0_INT128_ZERO) != 0 ? BUSTER_TIER0_INT128_ZERO : extension;
}

// A red zone temporary below rsp as a memory operand of `form` (tier0_temporary's place), with `reg`.
static X86Instruction tier0_red_zone(const Tier0Writer* writer, uint32_t form, uint8_t reg, uint32_t t)
{
    return tier0_instruction(form, reg, tier0_temporary_base(writer), BUSTER_X86_MEMORY_BASE, tier0_temporary(writer, t), 0);
}

// An x87 instruction on st(i).
static X86Instruction tier0_x87_register(uint32_t form, uint32_t i)
{
    return tier0_instruction(form, 0, (uint8_t)i, BUSTER_X86_REGISTER_DIRECT, 0, 0);
}

// A memory-result tail call reads parameter 0 after placing its arguments and copying the outgoing
// stack area. Keep its home clear of their registers, the indirect target and the copy scratch.
static uint32_t tier0_tail_clobbers(const Tier0Function* function, uint32_t i)
{
    const uint32_t call = (uint32_t)function->values[i];
    const AbiReturn result = function->calls[call].result;
    const uint32_t arguments = 1u << X86_REGISTER_RSI | 1u << X86_REGISTER_RDX | 1u << X86_REGISTER_RCX |
                               1u << X86_REGISTER_R8 | 1u << X86_REGISTER_R9 | 1u << X86_REGISTER_R11;
    const uint32_t swift = abi_hidden_register(result) == BUSTER_ABI_RAX ? 1u << X86_REGISTER_RDI | 1u << X86_REGISTER_RAX : 0;
    return result.kind == BUSTER_ABI_RESULT_MEMORY ? arguments | swift : 0;
}

// How many moves tier0_emit_preserve writes for a preserving function's `vectors` (a bit per vector register) and mask
// registers (`mask_bytes` each, or none): one for each, the prologue's stores and the epilogue's loads alike.
static uint32_t tier0_preserve_moves(uint32_t vectors, uint32_t mask_bytes)
{
    return (uint32_t)__builtin_popcount(vectors) + (mask_bytes != 0 ? BUSTER_TIER0_PRESERVE_MASKS : 0);
}

// How many records tier0_emit_preserve writes: in the prologue, the block's reservation and a store for each vector and
// mask register a preserving function keeps (tier0_preserved_vectors); in the epilogue, a load for each.
static uint32_t tier0_preserve_records(const Tier0Function* function, bool store)
{
    const uint32_t moves = function->preserve_vectors != 0 || function->preserve_mask_bytes != 0 ?
                               tier0_preserve_moves(tier0_preserved_vectors(function), function->preserve_mask_bytes) : 0;
    return moves + (store && moves != 0 ? 1 : 0);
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

// A preserving function's vector and mask registers (#147, Tier0Function.preserve_vectors and preserve_mask_bytes), each
// whole, in their slots of its preserve block, right below the pushes (Tier0Frame.preserve_bytes), from rbp: the saved
// vector registers in their numbers' order, then k0 to k7, 8 bytes each, every slot one's, so that a probed frame's
// stores touch the whole block (it is less than a page). With `store`, the prologue's: the block reserved, right after
// the pushes and before the frame's reservation and any realignment, then each register stored, before any parameter
// moves; else the epilogue's, each loaded back after the result loads (which write none of them) and before the release.
// At fixed offsets from the CFA, which the unwind tables' rows describe (emitted_tier0_preserve_rows). The moves take any
// address: movups, AVX's vmovdqu or AVX-512F's vmovdqu64, and kmovw or kmovq. Out of line and cold, as
// tier0_emit_realignment is: the prologue and the epilogue call it for a preserving frame alone, so that the ordinary
// frame keeps its code.
static __attribute__((noinline, cold)) void tier0_emit_preserve(const Tier0Function* function, const Tier0Frame* frame, bool store, Tier0Writer* writer)
{
    const uint32_t vectors = tier0_preserved_vectors(function);
    // The block's start from rbp: past the pushes after rbp's.
    const int32_t block = -(int32_t)(8 * (frame->pushes - 1) + frame->preserve_bytes);
    if (store)
    {
        const uint32_t form = tier0_immediate_form(X86_FORM_SUB_RM64_IMM8, X86_FORM_SUB_RM64_IMM32, frame->preserve_bytes);
        tier0_put(writer, tier0_instruction(form, 0, X86_REGISTER_RSP, 0, 0, (int32_t)frame->preserve_bytes));
    }
    const uint32_t moves = tier0_preserve_moves(vectors, function->preserve_mask_bytes);
    for (uint32_t k = 0; k < moves; k += 1)
    {
        tier0_put(writer, tier0_preserve_move(vectors, function->preserve_vector_bytes, function->preserve_mask_bytes, block, k, store));
    }
}

// The stack protector's records (#3558, Tier0Frame.guard), as clang's code has them: the canary is the thread's, at
// fs:0x28 (glibc's and musl's stack guard in the thread control block on x86-64). The prologue's two (tier0_emit_guard_store)
// and a way out's four (tier0_emit_guard_check), with one branch and one reference.
#define BUSTER_TIER0_GUARD_CANARY 0x28
#define BUSTER_TIER0_GUARD_STORE_RECORDS 2u
#define BUSTER_TIER0_GUARD_CHECK_RECORDS 4u

// The guard's place, from the frame's base (rsp's, rbp's with a frame pointer or r15's: Tier0Frame.base and bias).
static int32_t tier0_guard_place(const Tier0Frame* frame)
{
    return (int32_t)((int64_t)frame->guard_area + frame->bias);
}

// The prologue's guard, once the frame is reserved (and realigned, its base set): mov r11, fs:[0x28]; mov [guard], r11,
// through r11, which no parameter arrives in and which no move to a home has written yet.
static void tier0_emit_guard_store(const Tier0Frame* frame, Tier0Writer* writer)
{
    tier0_put(writer, tier0_instruction(X86_FORM_MOV_R64_RM64 + BUSTER_X86_FORM_FS, X86_REGISTER_R11, 0, BUSTER_X86_MEMORY_ABSOLUTE, BUSTER_TIER0_GUARD_CANARY, 0));
    tier0_put(writer, tier0_instruction(X86_FORM_MOV_RM64_R64, X86_REGISTER_R11, frame->base, BUSTER_X86_MEMORY_BASE, tier0_guard_place(frame), 0));
}

// A way out's check of the guard, before anything of the frame goes: mov reg, [guard]; xor reg, fs:[0x28]; je past; call
// __stack_chk_fail (Tier0Function.stack_check_fail), which doesn't return; past:. Through `reg`, which holds nothing
// there: r11 in the epilogue, whose result registers it isn't, rax at a musttail call, whose arguments it isn't (neither
// the call nor the function is variadic) and whose indirect target is r11. The frame keeps rsp a multiple of 16 for
// the call (tier0_layout_frame), and the unwind tables still describe the body's frame there.
static void tier0_emit_guard_check(const Tier0Function* function, const Tier0Frame* frame, uint8_t reg, Tier0Writer* writer)
{
    tier0_put(writer, tier0_instruction(X86_FORM_MOV_R64_RM64, reg, frame->base, BUSTER_X86_MEMORY_BASE, tier0_guard_place(frame), 0));
    tier0_put(writer, tier0_instruction(X86_FORM_XOR_R64_RM64 + BUSTER_X86_FORM_FS, reg, 0, BUSTER_X86_MEMORY_ABSOLUTE, BUSTER_TIER0_GUARD_CANARY, 0));
    const uint32_t past = tier0_put_local_branch(writer, X86_FORM_JE_REL8, 0);
    if (writer->records != 0)
    {
        writer->references[writer->reference_count] = (LinkReference){
            .instruction = writer->count,
            .field = X86_FIXUP_DISPLACEMENT,
            .kind = BUSTER_LINK_FIXUP_CALL,
            .target = function->stack_check_fail,
            .addend = 0,
        };
    }
    writer->reference_count += 1;
    tier0_put(writer, tier0_instruction(X86_FORM_CALL_REL32 | BUSTER_X86_FORM_FIXUP, 0, 0, 0, 0, 0));
    if (writer->records != 0)
    {
        writer->targets[past] = writer->count;
    }
}

// The frame released (with a frame pointer, rsp back from rbp, past what the body allocated, or the reservation added
// back) and the saved registers popped, rbp last with a frame pointer: the epilogue's before its ret, and a tail call's
// before its jump (tier0_emit_tail). An eh_return function's (Tier0Frame.eh_return) steps over rax's and rdx's slots,
// below the others, or with `unwinding` (its __builtin_eh_return's) pops them first.
static void tier0_emit_teardown(const Tier0Frame* frame, bool unwinding, Tier0Writer* writer)
{
    const uint32_t stepped = frame->eh_return && !unwinding ? BUSTER_TIER0_EH_PUSHES : 0;
    if (frame->pointer)
    {
        const int32_t pushed = (int32_t)(8 * (frame->pushes - 1 - stepped));
        tier0_put(writer, pushed != 0 ? tier0_instruction(X86_FORM_LEA_R64_M, X86_REGISTER_RSP, X86_REGISTER_RBP, BUSTER_X86_MEMORY_BASE, -pushed, 0)
                                      : tier0_instruction(X86_FORM_MOV_RM64_R64, X86_REGISTER_RBP, X86_REGISTER_RSP, BUSTER_X86_REGISTER_DIRECT, 0, 0));
    }
    else if (frame->size != 0)
    {
        const uint32_t form = tier0_immediate_form(X86_FORM_ADD_RM64_IMM8, X86_FORM_ADD_RM64_IMM32, frame->size);
        tier0_put(writer, tier0_instruction(form, 0, X86_REGISTER_RSP, 0, 0, (int32_t)frame->size));
    }
    // A preserving function's general registers (#147, Tier0Frame.preserved), pushed last: no eh_return function's.
    for (uint32_t r = BUSTER_TIER0_GENERAL_REGISTERS; frame->preserved != 0 && r > 0; r -= 1)
    {
        if ((frame->preserved & 1u << (r - 1)) != 0)
        {
            tier0_put(writer, tier0_instruction(X86_FORM_POP_R64, 0, (uint8_t)(r - 1), 0, 0, 0));
        }
    }
    if (frame->eh_return && unwinding)
    {
        tier0_put(writer, tier0_instruction(X86_FORM_POP_R64, 0, X86_REGISTER_RAX, 0, 0, 0));
        tier0_put(writer, tier0_instruction(X86_FORM_POP_R64, 0, X86_REGISTER_RDX, 0, 0, 0));
    }
    for (uint32_t c = BUSTER_TIER0_CALLEE_SAVED; c > 0; c -= 1)
    {
        if ((frame->saved & 1u << (c - 1)) != 0)
        {
            tier0_put(writer, tier0_instruction(X86_FORM_POP_R64, 0, tier0_callee_saved[c - 1], 0, 0, 0));
        }
    }
    if (frame->pointer)
    {
        tier0_put(writer, tier0_instruction(X86_FORM_POP_R64, 0, X86_REGISTER_RBP, 0, 0, 0));
        if (frame->swift_async)
        {
            tier0_put(writer, tier0_instruction(X86_FORM_ADD_RM64_IMM8, 0, X86_REGISTER_RSP, 0, 0, BUSTER_ABI_SWIFT_CONTEXT_FRAME_BYTES));
        }
    }
}

// How many records tier0_emit_teardown writes (without `unwinding`): the release (an add, or with a frame pointer the lea
// or mov) and the pops.
static uint32_t tier0_count_teardown(const Tier0Frame* frame)
{
    return (frame->size != 0 || frame->pointer ? 1 : 0) + frame->pushes - (frame->eh_return ? BUSTER_TIER0_EH_PUSHES : 0) - frame->swift_async;
}

// Whether a dirty function's musttail calls (Tier0Function.zero_upper) clear the upper state before their teardowns
// (#3335): all of them or none, as their arguments are the function's own parameters (tier0_parameters_wide).
// __builtin_eh_return's jump to its handler clears nothing.
static bool tier0_tail_zeroes_upper(const Tier0Function* function)
{
    return __builtin_expect(function->zero_upper, 0) && !tier0_parameters_wide(function);
}

// The records a function's tail calls end with besides their stack arguments' copy (tier0_emit_tail's): the hidden
// pointer's move or load into its ABI register (none where parameter 0 stays in that register),
// the teardown and the jump. The same for every musttail call of a function, whose results are all its own, and for
// every __builtin_eh_return of one (`eh`); measuring's, once the homes and the frame are known (Tier0Entries.tail_finish
// and eh_finish).
static uint32_t tier0_count_tail_finish(const Tier0Function* function, const Tier0Frame* frame, const Tier0Home* homes, bool eh)
{
    const bool hidden = function->result.kind == BUSTER_ABI_RESULT_MEMORY && function->local_count != 0 &&
                        !(homes[0].is_register && homes[0].reg == abi_hidden_register(function->result));
    // __builtin_eh_return's (Tier0Frame.eh_return): the CFA's lea, the teardown with rax's and rdx's pops, rsp's mov and
    // the jump (tier0_emit_tail). A guarded frame's musttail call checks its guard first (#3558, tier0_emit_guard_check);
    // __builtin_eh_return doesn't, as clang's code checks only before its returns and musttail calls.
    return eh ? 1 + tier0_count_teardown(frame) + BUSTER_TIER0_EH_PUSHES + 2 :
                (hidden ? 1 : 0) + (frame->guard ? BUSTER_TIER0_GUARD_CHECK_RECORDS : 0) + (tier0_tail_zeroes_upper(function) ? 1 : 0) + tier0_count_teardown(frame) + 1;
}

// The records call `call`'s tail ends with besides its stack arguments' copy (Tier0Entries.tail_finish or eh_finish).
static uint32_t tier0_tail_finish(const Tier0Function* function, const Tier0Entries* entries, uint32_t call)
{
    const int32_t delta = tier0_tail_delta(function, call);
    const uint32_t head = delta < 0 ? (uint32_t)(-delta) : 0;
    const uint32_t bytes = function->calls[call].stack_bytes;
    const uint32_t suffix = bytes > head ? tier0_copy_records(bytes - head, false) : 0;
    const uint32_t relocation = delta > 0 ? 4 : delta < 0 ? 3 + 2 * (head / 16) : 0;
    return function->call_tails[call] == BUSTER_TIER0_TAIL_EH ? entries->eh_finish : entries->tail_finish + suffix + relocation;
}

// The branches, and the references, that call `call`'s tail adds for its guard check (#3558, Tier0Entries.tail_guard):
// a musttail call's in a guarded frame, none for __builtin_eh_return's.
static uint32_t tier0_tail_guard(const Tier0Function* function, const Tier0Entries* entries, uint32_t call)
{
    return function->call_tails[call] == BUSTER_TIER0_TAIL_EH ? 0 : entries->tail_guard;
}

// The hidden pointer a call whose result goes through one passes in rdi, after its arguments' moves, which leave rdi alone
// (tier0_call_valid): its result object's address (call_result_objects), or the function's own hidden pointer that the
// call passes on (BUSTER_TIER0_RESULT_HIDDEN, #2684), parameter 0's value from its home, which a function that calls has
// in a callee-saved register or its slot (tier0_hidden_references gives it one), never an argument's register. One
// record either way (tier0_result_object_records).
static void tier0_emit_hidden_pointer(const Tier0Home* homes, uint32_t object, uint8_t reg, Tier0Writer* writer)
{
    const bool forwarded = object == BUSTER_TIER0_RESULT_HIDDEN;
    const Tier0Home home = homes[forwarded ? 0 : object - 1];
    if (forwarded && home.is_register)
    {
        tier0_move(writer, reg, home.reg);
    }
    else
    {
        tier0_put(writer, tier0_instruction(forwarded ? X86_FORM_MOV_R64_RM64 : X86_FORM_LEA_R64_M, reg, home.reg, home.mode, home.displacement, 0));
    }
}

// A musttail call's last records (tier0_emit_tail's): the stack arguments' copy, the hidden pointer, the teardown and the
// jump.
static void tier0_emit_tail_jump(const Tier0Function* function, const Tier0Frame* frame, const Tier0Home* homes, uint32_t call, Tier0Writer* writer)
{
    const uint8_t result_reg = abi_hidden_register(function->result);
    const bool forwarded = function->result.kind == BUSTER_ABI_RESULT_MEMORY && function->local_count != 0 &&
                           !(homes[0].is_register && homes[0].reg == result_reg);
    // System V places the hidden pointer before the copy. Swift uses the copy and guard scratch.
    if (forwarded && result_reg == X86_REGISTER_RDI)
    {
        tier0_emit_hidden_pointer(homes, BUSTER_TIER0_RESULT_HIDDEN, result_reg, writer);
    }
    const int32_t delta = tier0_tail_delta(function, call);
    const uint32_t head = delta < 0 ? (uint32_t)(-delta) : 0;
    const uint32_t bytes = function->calls[call].stack_bytes;
    if (bytes > head)
    {
        const uint8_t base = frame->pointer ? X86_REGISTER_RBP : X86_REGISTER_RSP;
        const int32_t incoming = frame->pointer ? 16 : frame->incoming;
        tier0_copy(writer, base, incoming + (delta > 0 ? delta : 0), X86_REGISTER_RSP, (int32_t)head, bytes - head, X86_REGISTER_RAX, 15, false);
    }
    for (uint32_t offset = 0; offset < head; offset += 16)
    {
        tier0_put(writer, tier0_instruction(X86_FORM_MOVUPS_X_XM, (uint8_t)(8 + offset / 16), X86_REGISTER_RSP, BUSTER_X86_MEMORY_BASE, (int32_t)offset, 0));
    }
    // A guarded frame's check (#3558), through rax, once the copy that read it is done.
    if (frame->guard)
    {
        tier0_emit_guard_check(function, frame, X86_REGISTER_RAX, writer);
    }
    if (forwarded && result_reg == X86_REGISTER_RAX)
    {
        tier0_emit_hidden_pointer(homes, BUSTER_TIER0_RESULT_HIDDEN, result_reg, writer);
    }
    // A dirty upper state cleared before the teardown (#3335), so that the unwind tables still find it right before the
    // jump, but where an argument is live in a ymm or zmm register.
    if (tier0_tail_zeroes_upper(function))
    {
        tier0_put(writer, tier0_instruction(X86_FORM_VZEROUPPER, 0, 0, 0, 0, 0));
    }
    tier0_emit_teardown(frame, false, writer);
    if (delta != 0)
    {
        const uint8_t scratch = result_reg == X86_REGISTER_RAX ? X86_REGISTER_R10 : X86_REGISTER_RAX;
        tier0_put(writer, tier0_instruction(X86_FORM_MOV_R64_RM64, scratch, X86_REGISTER_RSP, BUSTER_X86_MEMORY_BASE, 0, 0));
        if (delta < 0)
        {
            // Reserve before writing below rsp. CFA remains the caller's entry rsp + 8 throughout.
            const uint32_t form = tier0_immediate_form(X86_FORM_SUB_RM64_IMM8, X86_FORM_SUB_RM64_IMM32, head);
            tier0_put(writer, tier0_instruction(form, 0, X86_REGISTER_RSP, BUSTER_X86_REGISTER_DIRECT, 0, (int32_t)head));
            tier0_put(writer, tier0_instruction(X86_FORM_MOV_RM64_R64, scratch, X86_REGISTER_RSP, BUSTER_X86_MEMORY_BASE, 0, 0));
            for (uint32_t offset = 0; offset < head; offset += 16)
            {
                tier0_put(writer, tier0_instruction(X86_FORM_MOVUPS_XM_X, (uint8_t)(8 + offset / 16), X86_REGISTER_RSP, BUSTER_X86_MEMORY_BASE, (int32_t)(8 + offset), 0));
            }
        }
        else
        {
            // Keep the original CFA base in the scratch register when the shortened frame moves rsp above it.
            tier0_put(writer, tier0_instruction(X86_FORM_MOV_RM64_R64, scratch, X86_REGISTER_RSP, BUSTER_X86_MEMORY_BASE, delta, 0));
            tier0_move(writer, scratch, X86_REGISTER_RSP);
            const uint32_t form = tier0_immediate_form(X86_FORM_ADD_RM64_IMM8, X86_FORM_ADD_RM64_IMM32, delta);
            tier0_put(writer, tier0_instruction(form, 0, X86_REGISTER_RSP, BUSTER_X86_REGISTER_DIRECT, 0, delta));
        }
    }
    if (function->call_targets[call] == 0)
    {
        tier0_put(writer, tier0_instruction(X86_FORM_JMP_RM64, 0, X86_REGISTER_R11, BUSTER_X86_REGISTER_DIRECT, 0, 0));
    }
    else
    {
        if (writer->records != 0)
        {
            writer->references[writer->reference_count] = (LinkReference){
                .instruction = writer->count,
                .field = X86_FIXUP_DISPLACEMENT,
                .kind = BUSTER_LINK_FIXUP_CALL,
                .target = function->call_targets[call],
                .addend = 0,
            };
        }
        writer->reference_count += 1;
        tier0_put(writer, tier0_instruction(X86_FORM_JMP_REL32 | BUSTER_X86_FORM_FIXUP, 0, 0, 0, 0, 0));
    }
}

// A tail call's last records, once its arguments are where its callee's parameters arrive (tier0_emit_call's): the ABI result register set to
// the function's own hidden pointer (parameter 0's home) for a result through one, which the callee then writes and
// returns; the call's stack arguments copied from the outgoing area, where the call put them, to the function's own
// incoming ones, where its callee's arrive (through rax and xmm15, no argument's register: neither the call nor the
// function is variadic, so al passes nothing), after every argument has been read from wherever it was, the incoming
// slots among them; the frame released and the saved registers popped (tier0_emit_teardown), which no argument's
// register is; and the jump, through r11 for an indirect one, to the callee, which returns to the function's caller.
// __builtin_eh_return's (Tier0Function.eh_return, its offset in rcx and its handler in r11), as LLVM's EH_RETURN: rcx the
// CFA (rbp + 16) plus the offset, the frame torn down with rax and rdx (tier0_emit_teardown's `unwinding`), rsp rcx and
// the jump to the handler, which so runs as LLVM's ret from rcx - 8, where it stores the handler, makes it run. Out of
// line: tail calls are rare.
static __attribute__((noinline)) void tier0_emit_tail(const Tier0Function* function, const Tier0Frame* frame, const Tier0Home* homes, uint32_t call,
                                                     Tier0Writer* writer)
{
    if (function->call_tails[call] == BUSTER_TIER0_TAIL_EH)
    {
        X86Instruction cfa = tier0_instruction(X86_FORM_LEA_R64_M, X86_REGISTER_RCX, X86_REGISTER_RBP, BUSTER_X86_MEMORY_BASE_INDEX(0), 16, 0);
        cfa.index = X86_REGISTER_RCX;
        tier0_put(writer, cfa);
        tier0_emit_teardown(frame, true, writer);
        tier0_put(writer, tier0_instruction(X86_FORM_MOV_RM64_R64, X86_REGISTER_RCX, X86_REGISTER_RSP, BUSTER_X86_REGISTER_DIRECT, 0, 0));
        tier0_put(writer, tier0_instruction(X86_FORM_JMP_RM64, 0, X86_REGISTER_R11, BUSTER_X86_REGISTER_DIRECT, 0, 0));
    }
    else
    {
        tier0_emit_tail_jump(function, frame, homes, call, writer);
    }
}

// The masks a call at entry i saves around itself (#179): those in their registers, every one an opmask register holds,
// since the convention passes none and all of them are caller-saved; 0 in a function without masks.
static uint32_t tier0_saved_masks(const Tier0Entries* entries, uint32_t i)
{
    const uint32_t depth = entries->mask_depths != 0 ? entries->mask_depths[i] : 0;
    return depth < BUSTER_TIER0_MASK_DEPTHS ? depth : BUSTER_TIER0_MASK_DEPTHS;
}

// Whether entry i is a mask's (tier0_emit_mask's, #179): keyed by class MASK, or a conversion from a mask (whose variant
// is its operand's class).
static bool tier0_mask_entry(const Tier0Entries* entries, uint32_t i)
{
    return tier0_class_mask(entries->key_classes[i]) || (entries->key_kinds[i] == BUSTER_TYPED_CONVERT && tier0_class_mask(entries->variants[i]));
}

// A mask's form by its bytes (1, 2, 4 or 8): kmovb's, kmovw's, kmovd's and kmovq's, or kand's, kor's, kxor's and knot's,
// each of which writes its width and zeroes the register past it.
static uint32_t tier0_mask_form(uint64_t bytes, uint32_t form1, uint32_t form2, uint32_t form4, uint32_t form8)
{
    return bytes == 1 ? form1 : bytes == 2 ? form2 : bytes == 4 ? form4 : form8;
}

// Mask slot `depth` (Tier0Frame.mask_area), from rsp (or rbp with a frame pointer), as the memory operand of `form`, with
// opmask register `reg`.
static X86Instruction tier0_mask_slot(uint32_t form, const Tier0Frame* frame, uint32_t depth, uint8_t reg)
{
    const int64_t displacement = (int64_t)frame->mask_area + BUSTER_TIER0_MASK_SLOT_BYTES * (int64_t)depth + frame->bias;
    return tier0_instruction(form, reg, frame->base, BUSTER_X86_MEMORY_BASE, (int32_t)displacement, 0);
}

// Whether the mask at `depth` is in its register (k1 to k7) rather than its slot.
static bool tier0_mask_in_register(uint32_t depth)
{
    return depth < BUSTER_TIER0_MASK_DEPTHS;
}

// The register an entry computes the mask at `depth` in: its own, or past the registers k0, the scratch, from which its
// slot takes it.
static uint8_t tier0_mask_working(uint32_t depth)
{
    return tier0_mask_in_register(depth) ? tier0_mask_register(depth) : BUSTER_TIER0_MASK_SCRATCH;
}

// The mask at `depth` into opmask register `to`, whole (its zeros past its bytes kept), from its register or its slot:
// nothing where it is in `to` already.
static void tier0_mask_take(Tier0Writer* writer, const Tier0Frame* frame, uint32_t depth, uint8_t to)
{
    if (!tier0_mask_in_register(depth))
    {
        tier0_put(writer, tier0_mask_slot(X86_FORM_KMOVQ_K_M64, frame, depth, to));
    }
    else if (tier0_mask_register(depth) != to)
    {
        tier0_put(writer, tier0_instruction(X86_FORM_KMOVQ_K_K, to, tier0_mask_register(depth), 0, 0, 0));
    }
}

// Opmask register `from` into the place of the mask at `depth`, its register or its slot: nothing where `from` is it.
static void tier0_mask_give(Tier0Writer* writer, const Tier0Frame* frame, uint32_t depth, uint8_t from)
{
    if (!tier0_mask_in_register(depth))
    {
        tier0_put(writer, tier0_mask_slot(X86_FORM_KMOVQ_M64_K, frame, depth, from));
    }
    else if (tier0_mask_register(depth) != from)
    {
        tier0_put(writer, tier0_instruction(X86_FORM_KMOVQ_K_K, tier0_mask_register(depth), from, 0, 0, 0));
    }
}

// How many records tier0_mask_take or tier0_mask_give writes.
static uint32_t tier0_count_mask_move(uint32_t depth, uint8_t reg)
{
    return !tier0_mask_in_register(depth) || tier0_mask_register(depth) != reg ? 1 : 0;
}

// The extension of an integer of class `class` that a conversion to a mask of `bytes` takes first, in place: to its
// width's register by the class's signedness where the class is narrower (C converts the integer to the mask's unsigned
// integer, which then holds its bits), X86_FORM_NONE where it isn't. kmovb, kmovw and kmovd read a 32-bit register's low
// bits and kmovq a 64-bit one's.
static uint32_t tier0_mask_extension(uint32_t class, uint64_t bytes)
{
    const uint32_t from = tier0_class_bytes(class);
    const bool sign = tier0_class_signed(class);
    uint32_t form = X86_FORM_NONE;
    if (from < bytes && bytes == 8)
    {
        form = from == 1 ? (sign ? X86_FORM_MOVSX_R64_RM8 : X86_FORM_MOVZX_R32_RM8)
               : from == 2 ? (sign ? X86_FORM_MOVSX_R64_RM16 : X86_FORM_MOVZX_R32_RM16)
                           : (sign ? X86_FORM_MOVSXD_R64_RM32 : X86_FORM_MOV_R32_RM32);
    }
    else if (from < bytes)
    {
        form = from == 1 ? (sign ? X86_FORM_MOVSX_R32_RM8 : X86_FORM_MOVZX_R32_RM8) : (sign ? X86_FORM_MOVSX_R32_RM16 : X86_FORM_MOVZX_R32_RM16);
    }
    return form;
}

// The entry after a validated result group, or after this one entry. Capturing directly into the locals absorbs
// every SET_LOCAL and projection, so a deep call must restore the stack depths after the whole group (#2144).
static uint32_t tier0_asm_result_end(const Tier0Function* function, uint32_t entry)
{
    const bool call = function->asm_body_count != 0 && function->kinds[entry] == BUSTER_TYPED_CALL;
    const Tier0AsmBody* body = call ? tier0_call_body(function, (uint32_t)function->values[entry]) : NULL;
    return body != NULL && body->result_registers != 0 ? entry + 2u * (uint32_t)__builtin_popcount(body->result_registers) : entry + 1;
}

// The register call row `call`'s integer result is in: rax, or an asm body's own (#2144, Tier0AsmBody.result).
static uint8_t tier0_call_result_register(const Tier0Function* function, uint32_t call)
{
    const Tier0AsmBody* body = tier0_call_body(function, call);
    return body != 0 && body->result != 0 ? (uint8_t)(body->result - 1) : X86_REGISTER_RAX;
}

// Result locals cannot occupy any register the body touches: tier0_assign_homes excludes the call's complete
// clobber mask. Thus these direct stores need no scratch or sequential register shuffle, even with many outputs,
// repeated destination locals, deep value stacks or a result live in a register the call will restore afterwards.
static void tier0_emit_asm_results(const Tier0Function* function, const Tier0Home* homes, uint32_t entry, const Tier0AsmBody* body, Tier0Writer* writer)
{
    const uint32_t count = (uint32_t)__builtin_popcount(body->result_registers);
    uint32_t reg = body->result - 1u;
    for (uint32_t k = 0; k < count; k += 1)
    {
        const uint32_t at = entry + 1 + 2 * k;
        const uint32_t class = function->classes[at];
        const Tier0Home home = homes[function->values[at]];
        const bool wide = tier0_class_bytes(class) == 8;
        const uint32_t form = reg >= 16 ? (wide ? X86_FORM_MOVSD_XM64_X : X86_FORM_MOVSS_XM32_X) :
                                        (wide ? X86_FORM_MOV_RM64_R64 : X86_FORM_MOV_RM32_R32);
        tier0_put(writer, tier0_instruction(form, (uint8_t)(reg & 15), home.reg, home.is_register ? BUSTER_X86_REGISTER_DIRECT : home.mode,
                                            home.is_register ? 0 : home.displacement, 0));
        if (k + 1 < count)
        {
            reg = function->operations[function->values[at + 1]].asm_result - 1u;
        }
    }
}

// How many of the `below` integer depths under call row `call`'s operands it saves around itself: those in caller-saved
// registers, which a callee may overwrite (a callee keeps the others), or every one in a register where the row is an
// asm body that touches a callee-saved register.
static uint32_t tier0_call_saved(const Tier0Function* function, uint32_t call, uint32_t below)
{
    const Tier0AsmBody* body = tier0_call_body(function, call);
    const bool callee_saved = function->context_call_registers != 0 || (body != 0 && (body->touched & 0xffffu & ~BUSTER_TIER0_GENERAL_CALLER_SAVED) != 0);
    const uint32_t limit = callee_saved ? BUSTER_TIER0_INTEGER_DEPTHS : BUSTER_TIER0_CALLER_SAVED_DEPTHS;
    return below < limit ? below : limit;
}

// One 8-byte word of a setjmp caller's snapshot (tier0_returns_twice_snapshot): from its slot into its copy, or back.
// It goes through the x87 stack, which is empty at a call: FILD and FISTP of a 64-bit integer keep every bit pattern, and
// need no register the call's moves may hold.
static void tier0_snapshot_word(const Tier0Frame* frame, int64_t slot, int64_t copy, bool restore, Tier0Writer* writer)
{
    tier0_put(writer, tier0_instruction(X86_FORM_FILD_M64, 0, frame->base, BUSTER_X86_MEMORY_BASE, (int32_t)(restore ? copy : slot), 0));
    tier0_put(writer, tier0_instruction(X86_FORM_FISTP_M64, 0, frame->base, BUSTER_X86_MEMORY_BASE, (int32_t)(restore ? slot : copy), 0));
}

// The values a setjmp caller's call holds in slots across it (tier0_returns_twice_snapshot): its depths below its
// arguments (`below`), the mask stack's depth (`masks`), and a deep call's integer and floating values in their deep
// slots (`deep`, 0 for other calls).
typedef struct Tier0Held Tier0Held;
struct Tier0Held
{
    uint32_t below;
    uint32_t masks;
    uint32_t deep[2];
};

// A function that calls __builtin_setjmp keeps its long doubles', 128-bit integers' and vectors' values in their depths'
// slots, which the expressions after a call share (#1843), its masks past their registers and those a call saves in the
// mask slots, and a deep call's values in the deep slots (#2465): call `call` copies the slots of what it holds,
// `held`, into a snapshot of its own (Tier0Frame.snapshot_area) before it, and back after it (`restore`), so that a
// longjmp's resumption after the call finds them whatever ran since, as its saved registers' (tier0_emit_call). Out of
// line: such functions are rare.
static __attribute__((noinline)) void tier0_returns_twice_snapshot(const Tier0Frame* frame, uint32_t call, Tier0Held held, bool restore, Tier0Writer* writer)
{
    const int64_t region = (int64_t)frame->snapshot_area + (int64_t)frame->snapshot_bytes * call + frame->bias;
    const uint32_t depths = held.below < frame->snapshot_depths ? held.below : frame->snapshot_depths;
    const int64_t vectors = frame->memory_slots ? (int64_t)BUSTER_TIER0_MEMORY_SLOT_BYTES * frame->snapshot_depths : 0;
    for (uint32_t d = 0; d < depths; d += 1)
    {
        for (uint32_t part = 0; part < 10; part += 1)
        {
            // Two words of the memory class's slot, then eight of the vector's.
            const bool memory = part < 2;
            const bool taken = memory ? frame->memory_slots : frame->vectors;
            const int64_t word = memory ? 8 * (int64_t)part : 8 * (int64_t)(part - 2);
            const int64_t slot = memory ? (int64_t)frame->memory_area + BUSTER_TIER0_MEMORY_SLOT_BYTES * (int64_t)d + word + frame->bias :
                                          (int64_t)frame->vector_area + BUSTER_TIER0_VECTOR_SLOT_BYTES * (int64_t)d + word + frame->bias;
            const int64_t copy = memory ? region + BUSTER_TIER0_MEMORY_SLOT_BYTES * (int64_t)d + word : region + vectors + BUSTER_TIER0_VECTOR_SLOT_BYTES * (int64_t)d + word;
            if (taken)
            {
                tier0_snapshot_word(frame, slot, copy, restore, writer);
            }
        }
    }
    for (uint32_t d = 0; frame->masks && d < held.masks; d += 1)
    {
        const int64_t slot = (int64_t)frame->mask_area + BUSTER_TIER0_MASK_SLOT_BYTES * (int64_t)d + frame->bias;
        tier0_snapshot_word(frame, slot, region + frame->snapshot_masks + BUSTER_TIER0_MASK_SLOT_BYTES * (int64_t)d, restore, writer);
    }
    for (uint32_t s = 0; s < 2; s += 1)
    {
        for (uint32_t d = 0; d < held.deep[s]; d += 1)
        {
            const int64_t index = (s == 0 ? 0 : (int64_t)frame->deep_slots) + d;
            tier0_snapshot_word(frame, (int64_t)frame->deep_area + 8 * index + frame->bias, region + frame->snapshot_deep + 8 * index, restore, writer);
        }
    }
}

// How many records call entry i's snapshot takes and puts back (tier0_returns_twice_snapshot), 0 where its function
// takes none: a deep call's (`deep_call`) with its deep values below its arguments, `below` and `floating_below`.
static uint32_t tier0_snapshot_records(const Tier0Entries* entries, uint32_t i, uint32_t below, uint32_t floating_below, bool deep_call)
{
    const uint32_t depths = below < entries->snapshot_depths ? below : entries->snapshot_depths;
    const uint32_t masks = entries->mask_depths != 0 ? entries->mask_depths[i] : 0;
    const uint32_t words = entries->snapshot_words * depths + masks + (deep_call ? below + floating_below : 0);
    return entries->snapshot ? 4 * words : 0;
}

// Whether call entry i is an asm goto's body that branches straight to its labels (Tier0Entries.direct, #2351).
static bool tier0_direct(const Tier0Entries* entries, uint32_t i)
{
    return entries->direct != 0 && (entries->direct[i >> 6] >> (i & 63) & 1) != 0;
}

// The stores of an asm goto's body (#2351, Tier0AsmBody.exits): its records between the last exit's move and the move
// into eax.
static uint32_t tier0_body_stores(const Tier0AsmBody* body)
{
    return body->count - body->exits - 2 * body->goto_labels - 2;
}

// The records an asm body's call row `i` writes: its own, or a direct one's up to its exits (#2351) and, where it has
// stores, a copy of them and a jump per exit.
static uint32_t tier0_body_records(const Tier0Entries* entries, const Tier0AsmBody* body, uint32_t i)
{
    const uint32_t stores = tier0_direct(entries, i) ? tier0_body_stores(body) : 0;
    return !tier0_direct(entries, i) ? body->count : body->exits + (stores != 0 ? (stores + 1) * (body->goto_labels + 1) : 0);
}

// Record r of an asm body, addressing the block's home if it addresses the block (BUSTER_TIER0_ASM_BLOCK).
static X86Instruction tier0_body_record(const Tier0AsmBody* body, const Tier0Home* homes, uint32_t r)
{
    X86Instruction record = body->records[r];
    if ((record.mode & BUSTER_X86_MODE_MEMORY) != 0 && (record.mode & BUSTER_X86_MODE_BASE) != 0 && record.rm == BUSTER_TIER0_ASM_BLOCK)
    {
        const Tier0Home block = homes[body->block];
        record.rm = block.reg;
        record.displacement += block.displacement;
    }
    return record;
}

// Whether call `call`'s record follows a vzeroupper (#3335): a dirty function's (Tier0Function.zero_upper) call of a
// function, but where an argument is live in a ymm or zmm register (tier0_call_wide); none before an asm body's records.
static bool tier0_call_zeroes_upper(const Tier0Function* function, uint32_t call)
{
    return __builtin_expect(function->zero_upper, 0) && tier0_call_body(function, call) == 0 && !tier0_call_wide(function, call);
}

static void tier0_emit_callee(const Tier0Function* function, uint32_t call, Tier0Writer* writer);

// Keep the frame pointer while the callee owns rbp, so the CFA and the incoming registers remain unwindable.
// Unlike outgoing arguments, these frame spills also survive dynamic stack allocations and returns_twice reentry.
static __attribute__((noinline)) void tier0_emit_ocl_save(const Tier0Function* function, uint32_t call, bool restore, Tier0Writer* writer)
{
    const Tier0Frame* frame = writer->ocl_frame;
    const uint32_t slot = frame->ocl_per_call ? function->call_avx512_ocl[call] - 1 : 0;
    const uint32_t offset = frame->ocl_area + BUSTER_TIER0_OCL_SAVE_BYTES * slot;
    const uint8_t cfa = frame->pointer ? tier0_ocl_cfa_register(function) : X86_REGISTER_RBP;
    const uint8_t saved[] = { X86_REGISTER_R12, X86_REGISTER_R13, cfa };
    if (frame->pointer && restore)
    {
        tier0_move(writer, X86_REGISTER_RBP, cfa);
        writer->ocl_cfa_boundaries[writer->ocl_cfa_count++] = writer->count;
    }
    for (uint32_t r = 0; r < BUSTER_ARRAY_LENGTH(saved); r += 1)
    {
        tier0_spill(writer, frame, saved[r], offset + 8 * r, restore);
    }
    if (frame->pointer && !restore)
    {
        tier0_move(writer, cfa, X86_REGISTER_RBP);
        writer->ocl_cfa_boundaries[writer->ocl_cfa_count++] = writer->count;
    }
}

// The call itself: the callee's `call` (a direct one's reference, or through r11), or an asm body's records in its place,
// each that addresses the operand block (BUSTER_TIER0_ASM_BLOCK) addressing the block's home. A direct asm goto's body
// (#2351) stops at its exits, and its jumps to its labels go to the labels' entries, the dispatch's BRANCH_TRUEs' targets.
// One with stores writes a copy of them per exit instead, as clang's callbr's targets' blocks have: the fall-through's
// after the template, jumping past the others, then each label's, which the template's jumps to it reach, jumping to
// the label's entry.
static bool tier0_call_swift_error(const Tier0Function* function, uint32_t call)
{
    bool error = false;
    const uint32_t count = (function->context_call_registers & BUSTER_TIER0_SWIFT_ERROR_REGISTER) != 0 ? function->call_argument_counts[call] : 0;
    for (uint32_t a = 0; !error && a < count; a += 1)
    {
        const AbiLocation location = function->argument_locations[function->call_first[call] + a];
        error = location.kind == BUSTER_ABI_LOCATION_REGISTERS && location.registers[0] == BUSTER_ABI_R12;
    }
    return error;
}

static void tier0_emit_call_record(const Tier0Function* function, const Tier0Entries* entries, const Tier0Frame* frame, const Tier0Home* homes, uint32_t i, Tier0Writer* writer)
{
    const uint32_t call = (uint32_t)function->values[i];
    const bool ocl = tier0_call_avx512_ocl(function, call);
    const Tier0AsmBody* body = tier0_call_body(function, call);
    if (body != 0)
    {
        const uint32_t first = writer->count;
        const bool direct = tier0_direct(entries, i);
        const uint32_t end = direct ? body->exits : body->count;
        const uint32_t stores = direct ? tier0_body_stores(body) : 0;
        const uint32_t tail = body->exits + 2 * body->goto_labels + 1;
        const uint32_t past = first + tier0_body_records(entries, body, i);
        // Its labels' records (#1839), past the labels of the bodies before it.
        uint32_t label_base = 0;
        for (uint32_t b = 0; writer->asm_labels != 0 && body->label_count != 0 && function->asm_bodies + b != body; b += 1)
        {
            label_base += function->asm_bodies[b].label_count;
        }
        for (uint32_t k = 0; writer->asm_labels != 0 && k < body->label_count; k += 1)
        {
            writer->asm_labels[label_base + k] = first + body->label_records[k];
        }
        uint32_t branch = 0;
        for (uint32_t r = 0; r < end; r += 1)
        {
            const X86Instruction record = tier0_body_record(body, homes, r);
            if (branch < body->branch_count && body->branches[branch] == r)
            {
                // The template's own branch, which branch sizing sizes as the function's: its target in the function's records.
                if (writer->records != 0)
                {
                    const uint32_t target = body->targets[branch];
                    // A direct body's jump to label l: the l-th BRANCH_TRUE of the dispatch, 4 entries each past the SET_LOCAL,
                    // or the label's copy of the stores.
                    const bool label = direct && target > end;
                    const uint32_t l = label ? (target - end - 2) / 2 : 0;
                    writer->branches[writer->branch_count] = writer->count;
                    writer->targets[writer->branch_count] = !label ? first + target : stores != 0 ? first + end + (stores + 1) * (l + 1) :
                                                            entries->positions[function->values[i + 5 + 4 * l]];
                }
                writer->branch_count += 1;
                branch += 1;
            }
            tier0_put(writer, record);
        }
        for (uint32_t e = 0; stores != 0 && e <= body->goto_labels; e += 1)
        {
            for (uint32_t r = tail; r < tail + stores; r += 1)
            {
                tier0_put(writer, tier0_body_record(body, homes, r));
            }
            if (writer->records != 0)
            {
                writer->branches[writer->branch_count] = writer->count;
                writer->targets[writer->branch_count] = e == 0 ? past : entries->positions[function->values[i + 1 + 4 * e]];
            }
            writer->branch_count += 1;
            tier0_put(writer, tier0_instruction(X86_FORM_JMP_REL8, 0, 0, 0, 0, 0));
        }
    }
    else
    {
        if (ocl)
        {
            tier0_emit_ocl_save(function, call, false, writer);
        }
        // A dirty upper state cleared before the callee, which may run legacy SSE code (#3335), after al, but where an
        // argument is live in a ymm or zmm register.
        if (tier0_call_zeroes_upper(function, call))
        {
            tier0_put(writer, tier0_instruction(X86_FORM_VZEROUPPER, 0, 0, 0, 0, 0));
        }
        const bool error = tier0_call_swift_error(function, call);
        const uint32_t error_area = frame->swift_error_area + ((function->returns_twice || function->calls_returns_twice) ? BUSTER_ABI_SLOT_BYTES * call : 0);
        if (error)
        {
            // The argument moves place the C error pointer in r12. Keep that pointer in the caller's frame and put
            // its pointee in the register for the callee.
            tier0_spill(writer, frame, X86_REGISTER_R12, error_area, false);
            tier0_put(writer, tier0_instruction(X86_FORM_MOV_R64_RM64, X86_REGISTER_R12, X86_REGISTER_R12, BUSTER_X86_MEMORY_BASE, 0, 0));
        }
        tier0_emit_callee(function, call, writer);
        const uint32_t popped = (uint32_t)function->calls[call].result.callee_pop_slots * BUSTER_ABI_SLOT_BYTES;
        if (popped != 0)
        {
            const uint32_t form = tier0_immediate_form(X86_FORM_SUB_RM64_IMM8, X86_FORM_SUB_RM64_IMM32, popped);
            tier0_put(writer, tier0_instruction(form, 0, X86_REGISTER_RSP, BUSTER_X86_REGISTER_DIRECT, 0, (int32_t)popped));
        }
        if (error)
        {
            tier0_spill(writer, frame, X86_REGISTER_R11, error_area, true);
            tier0_put(writer, tier0_instruction(X86_FORM_MOV_RM64_R64, X86_REGISTER_R12, X86_REGISTER_R11, BUSTER_X86_MEMORY_BASE, 0, 0));
        }
    }
    if (ocl)
    {
        tier0_emit_ocl_save(function, call, true, writer);
    }
}

// A call's own record (tier0_emit_call_record's): through r11 for an indirect one, else a call of its symbol.
static void tier0_emit_callee(const Tier0Function* function, uint32_t call, Tier0Writer* writer)
{
    if (function->call_targets[call] == 0)
    {
        tier0_put(writer, tier0_instruction(X86_FORM_CALL_RM64, 0, X86_REGISTER_R11, BUSTER_X86_REGISTER_DIRECT, 0, 0));
    }
    else
    {
        if (writer->records != 0)
        {
            writer->references[writer->reference_count] = (LinkReference){
                .instruction = writer->count,
                .field = X86_FIXUP_DISPLACEMENT,
                .kind = BUSTER_LINK_FIXUP_CALL,
                .target = function->call_targets[call],
                .addend = 0,
            };
        }
        writer->reference_count += 1;
        tier0_put(writer, tier0_instruction(X86_FORM_CALL_REL32 | BUSTER_X86_FORM_FIXUP, 0, 0, 0, 0, 0));
    }
}

// How many branches tier0_emit_call_record writes for call entry i: an asm body's own, a direct one's before its exits
// and its copies' jumps.
static uint32_t tier0_count_call_branches(const Tier0Function* function, const Tier0Entries* entries, uint32_t i)
{
    const Tier0AsmBody* body = tier0_call_body(function, (uint32_t)function->values[i]);
    const bool direct = body != 0 && tier0_direct(entries, i);
    const uint32_t end = body == 0 ? 0 : direct ? body->exits : body->count;
    uint32_t count = direct && tier0_body_stores(body) != 0 ? body->goto_labels + 1 : 0;
    for (uint32_t b = 0; body != 0 && b < body->branch_count; b += 1)
    {
        count += body->branches[b] < end ? 1 : 0;
    }
    return count;
}

// How many records tier0_emit_call_record writes for call entry i, and its references into `references`.
static uint32_t tier0_count_call_record(const Tier0Function* function, const Tier0Entries* entries, uint32_t i, uint32_t* references)
{
    const uint32_t call = (uint32_t)function->values[i];
    const Tier0AsmBody* body = tier0_call_body(function, call);
    if (tier0_call_avx512_ocl(function, call))
    {
        *references += function->call_targets[call] != 0 ? 1 : 0;
        return 7u + tier0_call_zeroes_upper(function, call) + (entries->ocl_frame_pointer ? 2 : 0);
    }
    *references += body == 0 && function->call_targets[call] != 0 ? 1 : 0;
    return body != 0 ? tier0_body_records(entries, body, i) :
                      1u + tier0_call_zeroes_upper(function, call) + (function->calls[call].result.callee_pop_slots != 0) + 4u * tier0_call_swift_error(function, call);
}

// A call: the depths below its arguments (and an indirect call's callee) saved, the stack arguments stored, the register
// ones moved into place, with an indirect call's callee into r11 (no argument's register, nor al's), al for a variadic
// call, the call, the result moved to its depth, and the saved depths restored.
//
// An aggregate argument (Tier0Function.argument_sizes) is its address: on the stack, its bytes are copied into its slots
// after the values' stores; in registers, its parts load from its bytes, after every value they would overwrite has
// moved:
//   1. the XMM moves, then the XMM parts from each address where its argument left it (the floating arguments' moves
//      have no cycles: their sources and destinations both rise with the arguments' order);
//   2. the general moves at once, with an address that some move or part would overwrite moved first into the register
//      of its aggregate's last general part, where it waits;
//   3. each aggregate's general parts, the one in the register that holds its address last.
// Without XMM parts, the moves of both kinds go at once, as a call without aggregates has them. A TEMPORARY part's bytes
// go to its red zone temporary with the copies (tier0_place_aggregates). The copies' scratch registers are each stack's
// first free one (tier0_select_scratch). A result object (call_result_objects) has its address in rdi for a hidden
// pointer, or gets the result's registers stored in it after the call. `sized` says whether the function has
// argument_sizes and `memory` whether it has values of the memory classes (Tier0Frame.memory), whose long doubles calls
// take and give: constants in the code for functions without them (tier0_emit_deferred_entry's), so that a function
// without aggregate arguments has its calls' loops over the values without a look at their sizes, and one without memory
// classes without a look for long doubles; the memory classes' code, out of line, takes `sized` from its function. A
// struct result in x87 registers, which stores into its object, is any function's. `tail` says whether the entry is a
// TAIL_CALL, a constant at each use (tier0_emit_tail_call's alone is true): it has nothing under its operands to save, and
// rather than the call, al and the result, tier0_emit_tail's records follow its moves.
static inline __attribute__((always_inline)) void tier0_emit_call(const Tier0Function* function, const Tier0Entries* entries, const Tier0Frame* frame,
                                                                  const Tier0Home* homes, uint32_t i, bool sized, bool memory, bool tail, Tier0Writer* writer)
{
    const uint32_t call = (uint32_t)function->values[i];
    const uint32_t first = function->call_first[call];
    const uint32_t count = function->call_argument_counts[call];
    const bool indirect = function->call_targets[call] == 0;
    uint32_t integer_arguments = 0;
    uint32_t floating_arguments = 0;
    for (uint32_t a = 0; a < count; a += 1)
    {
        const bool floating = tier0_class_floating(function->argument_classes[first + a]);
        integer_arguments += floating ? 0 : 1;
        floating_arguments += floating ? 1 : 0;
    }
    // An indirect call's callee is at depth `below`, under its arguments, where the result goes.
    const uint32_t below = entries->depths[i] - integer_arguments - (indirect ? 1 : 0);
    const uint32_t arguments_base = below + (indirect ? 1 : 0);
    const uint32_t floating_below = entries->floating_depths[i] - floating_arguments;
    // The depths below the arguments in callee-saved registers survive the call by themselves. The others go to the save
    // area, a region of the call's own in a function that calls __builtin_setjmp (tier0_layout_frame).
    const uint32_t saved = tier0_call_saved(function, call, below);
    const uint32_t region = frame->save_area + (function->returns_twice ? 8 * frame->save_slots * call : 0);
    for (uint32_t d = 0; d < saved; d += 1)
    {
        tier0_spill(writer, frame, tier0_integer_depths[d], region + 8 * d, false);
    }
    for (uint32_t d = 0; d < floating_below; d += 1)
    {
        tier0_spill(writer, frame, BUSTER_TIER0_XMM(d), region + 8 * (saved + d), false);
    }
    // The masks in their registers (#179), which the call may overwrite, saved into their slots and loaded back.
    const uint32_t masks = memory ? tier0_saved_masks(entries, i) : 0;
    for (uint32_t d = 0; d < masks; d += 1)
    {
        tier0_put(writer, tier0_mask_slot(X86_FORM_KMOVQ_M64_K, frame, d, tier0_mask_register(d)));
    }
    // A setjmp caller's snapshot, of the mask slots too once the masks are in them.
    const Tier0Held held = { below, entries->mask_depths != 0 ? entries->mask_depths[i] : 0, { 0, 0 } };
    if (__builtin_expect(frame->snapshot_bytes != 0, 0) && !tail)
    {
        tier0_returns_twice_snapshot(frame, call, held, false, writer);
    }
    uint8_t to[2 * BUSTER_TIER0_MAX_CALL_ARGUMENTS + 1];
    uint8_t from[2 * BUSTER_TIER0_MAX_CALL_ARGUMENTS + 1];
    uint32_t moves = 0;
    uint32_t integer = 0;
    uint32_t floating = 0;
    for (uint32_t a = 0; a < count; a += 1)
    {
        const uint32_t class = function->argument_classes[first + a];
        const AbiLocation location = function->argument_locations[first + a];
        const bool value = !sized || function->argument_sizes[first + a] == 0;
        const bool is_floating = tier0_class_floating(class);
        const uint32_t depth = arguments_base + integer;
        const uint32_t source = is_floating ? BUSTER_TIER0_XMM(floating_below + floating) : tier0_integer_depths[depth];
        integer += is_floating ? 0 : 1;
        floating += is_floating ? 1 : 0;
        if (value)
        {
            tier0_extend(writer, class, source);
            if (memory && location.kind == BUSTER_ABI_LOCATION_STACK && tier0_class_x87(class))
            {
                // A long double from its slot into its 16 bytes of the stack, of which it takes 10.
                tier0_put(writer, tier0_memory_slot(X86_FORM_FLD_M80, frame, depth, 0));
                tier0_put(writer, tier0_instruction(X86_FORM_FSTP_M80, 0, X86_REGISTER_RSP, BUSTER_X86_MEMORY_BASE, (int32_t)location.stack_offset, 0));
            }
            else if (location.kind == BUSTER_ABI_LOCATION_STACK)
            {
                const uint32_t form = is_floating ? (class == BUSTER_TYPED_CLASS_F32 ? X86_FORM_MOVSS_XM32_X : X86_FORM_MOVSD_XM64_X) :
                                      tier0_argument_slot(location) == 4 ? X86_FORM_MOV_RM32_R32 : X86_FORM_MOV_RM64_R64;
                tier0_put(writer, tier0_instruction(form, (uint8_t)(source & 15), X86_REGISTER_RSP, BUSTER_X86_MEMORY_BASE, (int32_t)location.stack_offset, 0));
            }
            else if (location.kind == BUSTER_ABI_LOCATION_REGISTERS)
            {
                to[moves] = tier0_abi_register(location.registers[0]);
                from[moves] = (uint8_t)source;
                moves += 1;
            }
        }
    }
    if (indirect)
    {
        to[moves] = X86_REGISTER_R11;
        from[moves] = tier0_integer_depths[below];
        moves += 1;
    }
    Tier0CallAggregate placed[BUSTER_TIER0_MAX_CALL_ARGUMENTS];
    const uint32_t aggregate_count = sized ? tier0_place_aggregates(function, entries, i, arguments_base, floating_below, placed, writer) : 0;
    moves = aggregate_count != 0 ? tier0_aggregate_moves(function, call, placed, aggregate_count, to, from, moves, writer) : moves;
    tier0_parallel_moves(writer, to, from, moves);
    for (uint32_t g = 0; g < aggregate_count; g += 1)
    {
        const Tier0CallAggregate* aggregate = &placed[g];
        for (uint32_t pass = 0; pass < 2; pass += 1)
        {
            for (uint32_t k = 0; k < aggregate->count; k += 1)
            {
                const Tier0Part part = aggregate->parts[k];
                if (part.reg < 16 && (part.reg == aggregate->holder) == (pass == 1))
                {
                    tier0_load_part(writer, part, aggregate->holder, aggregate->temporaries[k]);
                }
            }
        }
    }
    const uint32_t object = function->call_result_objects != 0 ? function->call_result_objects[call] : 0;
    const AbiReturn returned = function->calls[call].result;
    if (tail)
    {
        tier0_emit_tail(function, frame, homes, call, writer);
    }
    else
    {
        if (object != 0 && returned.kind == BUSTER_ABI_RESULT_MEMORY)
        {
            tier0_emit_hidden_pointer(homes, object, abi_hidden_register(returned), writer);
        }
        if (function->call_variadic[call])
        {
            tier0_put(writer, tier0_instruction(X86_FORM_MOV_R32_IMM32, 0, X86_REGISTER_RAX, 0, 0, function->calls[call].vector_registers));
        }
        tier0_emit_call_record(function, entries, frame, homes, i, writer);
        const uint32_t result = tier0_stack(function->classes[i]);
        const Tier0AsmBody* body = tier0_call_body(function, call);
        if (body != NULL && body->result_registers != 0)
        {
            tier0_emit_asm_results(function, homes, i, body, writer);
        }
        else if (object != 0 && returned.kind == BUSTER_ABI_RESULT_REGISTERS)
        {
            tier0_store_result(writer, returned, homes[object - 1]);
        }
        else if (memory && tier0_class_x87(function->classes[i]))
        {
            // A long double result from st0 into its depth's slot.
            tier0_put(writer, tier0_memory_slot(X86_FORM_FSTP_M80, frame, below, 0));
        }
        else if (result == 1 && below < BUSTER_TIER0_INTEGER_DEPTHS && tier0_integer_depths[below] != tier0_call_result_register(function, call))
        {
            // An asm body's result is in its own register (#2144, Tier0AsmBody.result), a call's in rax.
            tier0_move(writer, tier0_integer_depths[below], tier0_call_result_register(function, call));
        }
        else if (result == 2 && floating_below != 0)
        {
            tier0_move(writer, BUSTER_TIER0_XMM(floating_below), BUSTER_TIER0_XMM(0));
        }
        for (uint32_t d = 0; d < saved; d += 1)
        {
            tier0_spill(writer, frame, tier0_integer_depths[d], region + 8 * d, true);
        }
        for (uint32_t d = 0; d < floating_below; d += 1)
        {
            tier0_spill(writer, frame, BUSTER_TIER0_XMM(d), region + 8 * (saved + d), true);
        }
        if (__builtin_expect(frame->snapshot_bytes != 0, 0))
        {
            tier0_returns_twice_snapshot(frame, call, held, true, writer);
        }
        for (uint32_t d = 0; d < masks; d += 1)
        {
            tier0_put(writer, tier0_mask_slot(X86_FORM_KMOVQ_K_M64, frame, d, tier0_mask_register(d)));
        }
    }
}

// A tail call's records (tier0_emit_call's with `tail`), out of line: tail calls are rare, so that the calls' code doesn't
// grow by them. It takes `sized` and `memory` from the function.
static __attribute__((noinline)) void tier0_emit_tail_call(const Tier0Function* function, const Tier0Entries* entries, const Tier0Frame* frame,
                                                          const Tier0Home* homes, uint32_t i, Tier0Writer* writer)
{
    tier0_emit_call(function, entries, frame, homes, i, function->argument_sizes != 0, frame->memory, true, writer);
}

// Division with its operands where rax and rdx hold other values: those saved in the fixed slots, the dividend moved
// into rax, the divisor read from its register, its saved slot or its home; the quotient or remainder moved back.
static void tier0_emit_division(const Tier0Function* function, const Tier0Entries* entries, const Tier0Frame* frame, const Tier0Home* homes, uint32_t i,
                                Tier0Writer* writer)
{
    const uint32_t kind = entries->key_kinds[i];
    const uint32_t class = entries->key_classes[i];
    const bool home = entries->variants[i] == BUSTER_TIER0_VARIANT_HOME;
    const uint32_t depth = entries->depths[i];
    const bool wide = tier0_class_bytes(class) == 8;
    const bool is_signed = tier0_class_signed(class);
    const uint32_t dividend = tier0_integer_depths[depth - (home ? 1 : 2)];
    const uint32_t divisor = home ? 0 : tier0_integer_depths[depth - 1];
    // The stack's registers below the entry's depth hold live values (the operands among them).
    bool live[16] = { false };
    for (uint32_t d = 0; d < depth; d += 1)
    {
        live[tier0_integer_depths[d]] = true;
    }
    const bool save_rax = live[X86_REGISTER_RAX] && dividend != X86_REGISTER_RAX;
    const bool save_rdx = live[X86_REGISTER_RDX] && dividend != X86_REGISTER_RDX;
    const uint32_t rax_slot = frame->fixed_area;
    const uint32_t rdx_slot = frame->fixed_area + 8;
    if (save_rax)
    {
        tier0_spill(writer, frame, X86_REGISTER_RAX, rax_slot, false);
    }
    if (save_rdx)
    {
        tier0_spill(writer, frame, X86_REGISTER_RDX, rdx_slot, false);
    }
    if (dividend != X86_REGISTER_RAX)
    {
        tier0_move(writer, X86_REGISTER_RAX, dividend);
    }
    if (is_signed)
    {
        tier0_put(writer, tier0_instruction(wide ? X86_FORM_CQO : X86_FORM_CDQ, 0, 0, 0, 0, 0));
    }
    else
    {
        tier0_put(writer, tier0_instruction(X86_FORM_XOR_R32_RM32, X86_REGISTER_RDX, X86_REGISTER_RDX, 0, 0, 0));
    }
    const uint32_t form = is_signed ? (wide ? X86_FORM_IDIV_RM64 : X86_FORM_IDIV_RM32) : (wide ? X86_FORM_DIV_RM64 : X86_FORM_DIV_RM32);
    X86Instruction divide = tier0_instruction(form, 0, (uint8_t)divisor, 0, 0, 0);
    if (home)
    {
        const Tier0Home a = homes[function->values[i - 1]];
        divide.rm = a.reg;
        divide.mode = a.mode;
        divide.displacement = a.displacement;
    }
    else if (divisor == X86_REGISTER_RAX || divisor == X86_REGISTER_RDX)
    {
        divide.rm = frame->base;
        divide.mode = BUSTER_X86_MEMORY_BASE;
        divide.displacement = (int32_t)((int64_t)(divisor == X86_REGISTER_RAX ? rax_slot : rdx_slot) + frame->bias);
    }
    tier0_put(writer, divide);
    const uint32_t result = kind == BUSTER_TYPED_MOD ? X86_REGISTER_RDX : X86_REGISTER_RAX;
    if (dividend != result)
    {
        tier0_move(writer, dividend, result);
    }
    if (save_rax)
    {
        tier0_spill(writer, frame, X86_REGISTER_RAX, rax_slot, true);
    }
    if (save_rdx)
    {
        tier0_spill(writer, frame, X86_REGISTER_RDX, rdx_slot, true);
    }
}

// A shift by a register count that isn't in rcx: with the value in rcx, the two swapped around the shift; otherwise
// rcx saved in a fixed slot, the count moved into it, and restored after.
static void tier0_emit_shift(const Tier0Entries* entries, const Tier0Frame* frame, uint32_t i, Tier0Writer* writer)
{
    const uint32_t class = entries->key_classes[i];
    const bool wide = tier0_class_bytes(class) == 8;
    const bool right = entries->key_kinds[i] == BUSTER_TYPED_SHR;
    const bool is_signed = tier0_class_signed(class);
    const uint32_t depth = entries->depths[i];
    const uint32_t value = tier0_integer_depths[depth - 2];
    const uint32_t count = tier0_integer_depths[depth - 1];
    const uint32_t form = !right ? (wide ? X86_FORM_SHL_RM64_CL : X86_FORM_SHL_RM32_CL)
                          : is_signed ? (wide ? X86_FORM_SAR_RM64_CL : X86_FORM_SAR_RM32_CL)
                                      : (wide ? X86_FORM_SHR_RM64_CL : X86_FORM_SHR_RM32_CL);
    if (value == X86_REGISTER_RCX)
    {
        tier0_put(writer, tier0_instruction(X86_FORM_XCHG_RM64_R64, X86_REGISTER_RCX, (uint8_t)count, 0, 0, 0));
        tier0_put(writer, tier0_instruction(form, 0, (uint8_t)count, 0, 0, 0));
        tier0_put(writer, tier0_instruction(X86_FORM_XCHG_RM64_R64, X86_REGISTER_RCX, (uint8_t)count, 0, 0, 0));
    }
    else
    {
        tier0_spill(writer, frame, X86_REGISTER_RCX, frame->fixed_area, false);
        tier0_put(writer, tier0_instruction(X86_FORM_MOV_R32_RM32, X86_REGISTER_RCX, (uint8_t)count, 0, 0, 0));
        tier0_put(writer, tier0_instruction(form, 0, (uint8_t)value, 0, 0, 0));
        tier0_spill(writer, frame, X86_REGISTER_RCX, frame->fixed_area, true);
    }
}

// A copy of `value` bytes, from the address at depth − 1 to the one at depth − 2, through its stacks' first free
// register (tier0_copy): past BUSTER_TIER0_COPY_NARROW_BYTES, 16 at a time in an XMM register, the last 16 ending at the
// end, overlapping the ones before, each loaded as two 8-byte halves where a local is the source
// (tier0_copy_local_source), else whole; up to it, 8 at a time in a general register, the last 8 ending at the end;
// below 8, two pieces of a general register's 4, 2 or 1 bytes, the second ending at the end (one when that is the
// whole). The ranges are the same or apart, so overlapping pieces copy what they would apart.
static void tier0_emit_copy(const Tier0Function* function, const Tier0Entries* entries, uint32_t i, Tier0Writer* writer)
{
    const uint32_t size = tier0_copy_bytes(function->values[i]);
    const uint32_t depth = entries->depths[i];
    if (tier0_copy_moves(function->values[i]))
    {
        tier0_copy_move(writer, tier0_integer_depths[depth - 2], tier0_integer_depths[depth - 1], function->values[i], entries->floating_depths[i]);
    }
    else
    {
        tier0_copy(writer, tier0_integer_depths[depth - 2], 0, tier0_integer_depths[depth - 1], 0, size,
                   size <= BUSTER_TIER0_COPY_NARROW_BYTES ? tier0_integer_depths[depth] : 0, entries->floating_depths[i], tier0_copy_local_source(function, i));
    }
}

// How many records tier0_emit_copy writes for COPY entry `i`.
static uint32_t tier0_count_copy(const Tier0Function* function, uint32_t i)
{
    const uint64_t value = function->values[i];
    return tier0_copy_moves(value) ? 2 * tier0_move_pieces(value) : tier0_copy_records((uint32_t)value, tier0_copy_local_source(function, i));
}

// The floating registers past its first free one that COPY entry `i` writes: a move's pieces after the first.
static uint32_t tier0_copy_reach(const Tier0Function* function, uint32_t i)
{
    const uint64_t value = function->values[i];
    return tier0_copy_moves(value) ? tier0_move_pieces(value) - 1 : 0;
}

// ALLOCA's records, and STACK_SAVE's, STACK_RESTORE's and FRAME_ADDRESS's (tier0_emit_stack's). A probed ALLOCA's
// (#177) are its add and and, tier0_emit_probed_allocation's ten (three of them branches) and its address's lea or mov:
// the positions count them so.
#define BUSTER_TIER0_ALLOCA_RECORDS 4
#define BUSTER_TIER0_PROBED_ALLOCATION_RECORDS 10
#define BUSTER_TIER0_PROBED_ALLOCA_RECORDS (3 + BUSTER_TIER0_PROBED_ALLOCATION_RECORDS)
#define BUSTER_TIER0_PROBED_ALLOCA_BRANCHES 3
#define BUSTER_TIER0_STACK_RECORDS 1

// A probed allocation of the bytes in `count` (#177, tier1_emit_cfg_probed_allocation's records): while more than a page
// is left, rsp moved a page and its byte touched, the page taken from `count`; then, unless nothing is left, rsp moved by
// the rest and its byte touched. Each page is touched before rsp passes it, and so is the allocation's lowest byte, from
// which the next frame's or allocation's probes start; no byte at or above the old rsp, the frame's own, is touched. It
// takes no register but `count`, which the entry's address then takes: every other one may hold a deeper value or a
// local's home.
static __attribute__((cold, noinline)) void tier0_emit_probed_allocation(uint8_t count, Tier0Writer* writer)
{
    const uint32_t loop = writer->count;
    tier0_put(writer, tier0_instruction(X86_FORM_CMP_RM64_IMM32, 0, count, BUSTER_X86_REGISTER_DIRECT, 0, (int32_t)BUSTER_TIER0_PAGE_BYTES));
    const uint32_t rest = tier0_put_local_branch(writer, X86_FORM_JBE_REL8, 0);
    tier0_put(writer, tier0_instruction(X86_FORM_SUB_RM64_IMM32, 0, X86_REGISTER_RSP, BUSTER_X86_REGISTER_DIRECT, 0, (int32_t)BUSTER_TIER0_PAGE_BYTES));
    tier0_put(writer, tier0_probe_touch());
    tier0_put(writer, tier0_instruction(X86_FORM_SUB_RM64_IMM32, 0, count, BUSTER_X86_REGISTER_DIRECT, 0, (int32_t)BUSTER_TIER0_PAGE_BYTES));
    tier0_put_local_branch(writer, X86_FORM_JMP_REL8, loop);
    if (writer->records != 0)
    {
        writer->targets[rest] = writer->count;
    }
    tier0_put(writer, tier0_instruction(X86_FORM_TEST_RM64_R64, count, count, BUSTER_X86_REGISTER_DIRECT, 0, 0));
    const uint32_t done = tier0_put_local_branch(writer, X86_FORM_JE_REL8, 0);
    tier0_put(writer, tier0_instruction(X86_FORM_SUB_RM64_R64, count, X86_REGISTER_RSP, BUSTER_X86_REGISTER_DIRECT, 0, 0));
    tier0_put(writer, tier0_probe_touch());
    if (writer->records != 0)
    {
        writer->targets[done] = writer->count;
    }
}

// The stack's entries, in a function with a frame pointer: ALLOCA's count (at depth − 1) rounded up to 16 (to a
// realigned frame's alignment, so that rsp keeps it) and taken from rsp, and the allocation's address in its register,
// above the outgoing area (add, and, sub and lea, or mov with no area), in a probed frame (#177) taken by
// tier0_emit_probed_allocation instead of the sub; STACK_SAVE's rsp into the register at its depth, STACK_RESTORE's back
// from the one at depth − 1, and FRAME_ADDRESS's rbp into the register at its depth.
static void tier0_emit_stack(const Tier0Function* function, const Tier0Entries* entries, const Tier0Frame* frame, uint32_t i, Tier0Writer* writer)
{
    const uint32_t kind = entries->key_kinds[i];
    const uint32_t depth = entries->depths[i];
    if (kind == BUSTER_TYPED_ALLOCA)
    {
        const uint8_t count = tier0_integer_depths[depth - 1];
        const uint32_t log2 = frame->alignment_log2 != 0 ? frame->alignment_log2 : BUSTER_TIER0_FRAME_ALIGNMENT_LOG2;
        const int32_t alignment = (int32_t)(UINT32_C(1) << log2);
        tier0_put(writer, tier0_instruction(tier0_immediate_form(X86_FORM_ADD_RM64_IMM8, X86_FORM_ADD_RM64_IMM32, alignment - 1), 0, count, BUSTER_X86_REGISTER_DIRECT, 0,
                                            alignment - 1));
        tier0_put(writer, tier0_instruction(tier0_immediate_form(X86_FORM_AND_RM64_IMM8, X86_FORM_AND_RM64_IMM32, -alignment), 0, count, BUSTER_X86_REGISTER_DIRECT, 0,
                                            -alignment));
        if (frame->probe)
        {
            tier0_emit_probed_allocation(count, writer);
        }
        else
        {
            tier0_put(writer, tier0_instruction(X86_FORM_SUB_RM64_R64, count, X86_REGISTER_RSP, BUSTER_X86_REGISTER_DIRECT, 0, 0));
        }
        if (frame->outgoing != 0)
        {
            tier0_put(writer, tier0_instruction(X86_FORM_LEA_R64_M, count, X86_REGISTER_RSP, BUSTER_X86_MEMORY_BASE, (int32_t)frame->outgoing, 0));
        }
        else
        {
            tier0_put(writer, tier0_instruction(X86_FORM_MOV_R64_RM64, count, X86_REGISTER_RSP, BUSTER_X86_REGISTER_DIRECT, 0, 0));
        }
    }
    else if (kind == BUSTER_TYPED_STACK_SAVE || kind == BUSTER_TYPED_FRAME_ADDRESS)
    {
        // A frame address of value 1 (#4701) is a landing pad's exception object: rax on entry to the pad, where
        // value 0 is the frame pointer.
        const uint8_t source = kind == BUSTER_TYPED_STACK_SAVE ? X86_REGISTER_RSP :
                               function->values[i] == 1             ? X86_REGISTER_RAX :
                                                                      X86_REGISTER_RBP;
        tier0_put(writer, tier0_instruction(X86_FORM_MOV_R64_RM64, tier0_integer_depths[depth], source, BUSTER_X86_REGISTER_DIRECT, 0, 0));
    }
    else
    {
        tier0_put(writer, tier0_instruction(X86_FORM_MOV_R64_RM64, X86_REGISTER_RSP, tier0_integer_depths[depth - 1], BUSTER_X86_REGISTER_DIRECT, 0, 0));
    }
}

// An ATOMIC_RMW's records: xchg (an exchange) or lock xadd (an addition) of the operand's register, at depth - 1, with
// the object at the address in depth - 2's register, which leaves the old value in the operand's register, then the old
// value in depth - 2's register, extended as the class's load extends it (tier0_load_form's movsx, movzx or mov).
#define BUSTER_TIER0_ATOMIC_RMW_RECORDS 2
static void tier0_emit_atomic_rmw(const Tier0Function* function, const Tier0Entries* entries, uint32_t i, Tier0Writer* writer)
{
    const uint32_t depth = entries->depths[i];
    const uint32_t class = entries->key_classes[i];
    const uint8_t address = tier0_integer_depths[depth - 2];
    const uint8_t operand = tier0_integer_depths[depth - 1];
    const uint32_t bytes = tier0_class_bytes(class);
    const bool add = (function->values[i] & BUSTER_TYPED_RMW_ADD) != 0;
    const uint32_t form = add ? bytes == 1 ? X86_FORM_LOCK_XADD_M8_R8 : bytes == 2 ? X86_FORM_LOCK_XADD_M16_R16 : bytes == 4 ? X86_FORM_LOCK_XADD_M32_R32 : X86_FORM_LOCK_XADD_M64_R64
                              : bytes == 1 ? X86_FORM_XCHG_RM8_R8 : bytes == 2 ? X86_FORM_XCHG_RM16_R16 : bytes == 4 ? X86_FORM_XCHG_RM32_R32 : X86_FORM_XCHG_RM64_R64;
    tier0_put(writer, tier0_instruction(form, operand, address, BUSTER_X86_MEMORY_BASE, 0, 0));
    tier0_put(writer, tier0_instruction(tier0_load_form(class), address, operand, BUSTER_X86_REGISTER_DIRECT, 0, 0));
}

// An ATOMIC_CAS's records, with E its expected value's register at depth - 2, D its desired value's at depth - 1 and A the
// stack's first free register, at the depth: E swapped with rax, where cmpxchg takes the expected value, rax's own (a
// value deeper down's) kept in E; the address loaded from its local's home into A; lock cmpxchg of D with the object at
// A, which leaves the old value in rax; rax swapped back with E, so that E holds the old value and rax its own again; and
// the old value extended in E as the class's load extends it (tier0_load_form's movsx, movzx or mov). At depth 2, E is rax,
// which takes no swap.
static uint32_t tier0_atomic_cas_records(uint32_t depth)
{
    return depth == 2 ? 3 : 5;
}

static void tier0_emit_atomic_cas(const Tier0Function* function, const Tier0Entries* entries, const Tier0Home* homes, uint32_t i, Tier0Writer* writer)
{
    const uint32_t depth = entries->depths[i];
    const uint32_t class = entries->key_classes[i];
    const uint8_t expected = tier0_integer_depths[depth - 2];
    const uint8_t desired = tier0_integer_depths[depth - 1];
    const uint8_t address = tier0_integer_depths[depth];
    const Tier0Home* home = &homes[function->values[i] >> BUSTER_TYPED_CAS_LOCAL_SHIFT];
    const uint32_t bytes = tier0_class_bytes(class);
    const uint32_t form = bytes == 1 ? X86_FORM_LOCK_CMPXCHG_M8_R8 : bytes == 2 ? X86_FORM_LOCK_CMPXCHG_M16_R16 : bytes == 4 ? X86_FORM_LOCK_CMPXCHG_M32_R32 : X86_FORM_LOCK_CMPXCHG_M64_R64;
    const bool swap = expected != X86_REGISTER_RAX;
    if (swap)
    {
        tier0_put(writer, tier0_instruction(X86_FORM_XCHG_RM64_R64, expected, X86_REGISTER_RAX, BUSTER_X86_REGISTER_DIRECT, 0, 0));
    }
    tier0_put(writer, home->is_register != 0 ? tier0_instruction(X86_FORM_MOV_R64_RM64, address, home->reg, BUSTER_X86_REGISTER_DIRECT, 0, 0)
                                            : tier0_instruction(X86_FORM_MOV_R64_RM64, address, home->reg, home->mode, home->displacement, 0));
    tier0_put(writer, tier0_instruction(form, desired, address, BUSTER_X86_MEMORY_BASE, 0, 0));
    if (swap)
    {
        tier0_put(writer, tier0_instruction(X86_FORM_XCHG_RM64_R64, expected, X86_REGISTER_RAX, BUSTER_X86_REGISTER_DIRECT, 0, 0));
    }
    tier0_put(writer, tier0_instruction(tier0_load_form(class), expected, expected, BUSTER_X86_REGISTER_DIRECT, 0, 0));
}

// A FENCE's records (tier0_fence_records): mfence for a thread fence of seq_cst, none for the others.
static void tier0_emit_fence(uint64_t value, Tier0Writer* writer)
{
    if (tier0_fence_records(value) != 0)
    {
        tier0_put(writer, tier0_instruction(X86_FORM_MFENCE, 0, 0, 0, 0, 0));
    }
}

// The x87 control word's rounding toward zero around a store to an integer, which C's conversions need and the x87's
// default rounding to nearest doesn't give (fisttp, which would, is SSE3's, past the baseline): before, the control word
// saved in red zone temporary 0 and loaded with RC 11 through `scratch` and temporary 1; after, temporary 0 loaded back.
// A function must keep the control word as it found it, and keeps it but for these records.
#define BUSTER_TIER0_X87_TRUNCATE_RECORDS 5
static void tier0_x87_truncate(Tier0Writer* writer, uint8_t scratch)
{
    tier0_put(writer, tier0_red_zone(writer, X86_FORM_FNSTCW_M16, 0, 0));
    tier0_put(writer, tier0_red_zone(writer, X86_FORM_MOVZX_R32_RM16, scratch, 0));
    tier0_put(writer, tier0_instruction(X86_FORM_OR_RM32_IMM32, 0, scratch, BUSTER_X86_REGISTER_DIRECT, 0, 0x0c00));
    tier0_put(writer, tier0_red_zone(writer, X86_FORM_MOV_RM16_R16, scratch, 1));
    tier0_put(writer, tier0_red_zone(writer, X86_FORM_FLDCW_M16, 0, 1));
}

// The use of a literal owns its PC-relative relocation, in the same order as other deferred references.
static void tier0_put_x87_source(Tier0Writer* writer, Tier0X87Source source, uint8_t reg)
{
    X86Instruction record = { .form = source.form };
    if (source.target != 0)
    {
        if (writer->records != 0)
        {
            writer->references[writer->reference_count] = (LinkReference){
                .instruction = writer->count,
                .field = X86_FIXUP_DISPLACEMENT,
                .kind = BUSTER_LINK_FIXUP_PC32,
                .target = source.target,
            };
        }
        writer->reference_count += 1;
        record.form |= BUSTER_X86_FORM_FIXUP;
        record.mode = BUSTER_X86_MEMORY_RIP;
        record.reg = reg;
    }
    tier0_put(writer, record);
}

static void tier0_x87_operand(Tier0Writer* writer, const Tier0Entries* entries, const Tier0Frame* frame, uint32_t i, uint32_t slot)
{
    const Tier0X87Source source = entries->x87_sources != NULL ? entries->x87_sources[i][entries->depths[i] - 1 - slot] : (Tier0X87Source){ 0 };
    if (source.form != 0)
    {
        tier0_put_x87_source(writer, source, 0);
    }
    else
    {
        tier0_put(writer, tier0_memory_slot(X86_FORM_FLD_M80, frame, slot, 0));
    }
}

// A long double entry's records (tier0_memory_entry's): its operands loaded onto the x87 stack from their slots (an F80
// operand at integer depth d in slot d), the x87 operation, and its result stored into its own slot (or its register, for
// an integer or a floating class), leaving the x87 stack empty. With d the entry's integer depth:
//   - CONST: a pooled literal at its consumer, or a nonwaiting copy to slot d when a home is needed. Record-only callers
//     without a pool write its 10 bytes as immediates;
//   - LOAD, STORE, SET: the value through the address in the register at d − 1 (or d − 2, a store's), STORE's kept in
//     slot d − 2 too; DUP: slot d − 1 copied into slot d; LOCAL: its object's 10 bytes into slot d; STORE_LOCAL and
//     SET_LOCAL: slot d − 1 into its object; NEG: fchs;
//   - ADD, SUB, MUL, DIV: slots d − 2 and d − 1 into st1 and st0, then faddp (fsubp, fmulp, fdivp) st(1), st(0), whose
//     st(1) − st(0) is the first operand less the last, into slot d − 2;
//   - the compares: quiet fucomip for EQ/NE, signaling fcomip for LT/LE/GT/GE, of the operands in the order that makes
//     each condition one that unordered operands fail
//     (a, b as st0, st1 for >, >=; b, a for <, <=, which are b > a and b >= a), as SSE's ucomisd has them, into the
//     register at d − 2 (EQ and NE with the parity flag, through the register at d − 1);
//   - CONVERT to F80: a floating value through red zone temporary 0 (fld), an integer one too (fild), widened first: a
//     narrow one to 32 bits, a U32 to 64, and a U64 read as an I64 and 2^64 added when its top bit is set (from a float
//     constant the top bit makes, which is exact in a 64-bit significand); into slot d for a floating operand (the value
//     moves to the integer stack, at its depth), d − 1 for an integer one;
//   - CONVERT from F80: to float or double, through temporary 0 into the floating stack's free register; to an integer,
//     fistp into temporary 2 under the control word's truncation (tier0_x87_truncate), at the target's width for a
//     signed narrow type (m16 for I8 too, #4804), so an out-of-range value takes that width's indefinite value
//     instead of the 64-bit store's low bits, and for a U64 a value of 2^63 or more less 2^63 first, its top bit set
//     after (fcmovbe chooses what to take away, setbe and shl the bit, both from one fucomi with 2^63, through
//     temporary 3 and the register at d).
static void tier0_emit_x87(const Tier0Function* function, const Tier0Entries* entries, const Tier0Frame* frame, const Tier0Home* homes, uint32_t i,
                           Tier0Writer* writer)
{
    const uint32_t kind = entries->key_kinds[i];
    const uint32_t class = entries->key_classes[i];
    const uint32_t depth = entries->depths[i];
    const uint32_t floating = entries->floating_depths[i];
    if (kind == BUSTER_TYPED_CONST && entries->x87_sources != NULL)
    {
        const Tier0X87Source source = entries->x87_sources[i][0];
        if (source.form != 0)
        {
            tier0_put_x87_source(writer, source, (uint8_t)floating);
            X86Instruction store = tier0_memory_slot(X86_FORM_MOVUPS_XM_X, frame, depth, 0);
            store.reg = (uint8_t)floating;
            tier0_put(writer, store);
        }
    }
    else if (kind == BUSTER_TYPED_CONST)
    {
        const uint64_t constant = function->values[i];
        const uint64_t significand = function->x87_constants[2 * constant];
        const uint64_t top = function->x87_constants[2 * constant + 1];
        X86Instruction low = tier0_memory_slot(X86_FORM_MOV_RM32_IMM32, frame, depth, 0);
        X86Instruction high = tier0_memory_slot(X86_FORM_MOV_RM32_IMM32, frame, depth, 4);
        X86Instruction exponent = tier0_memory_slot(X86_FORM_MOV_RM16_IMM16, frame, depth, 8);
        low.immediate = (int32_t)(uint32_t)significand;
        high.immediate = (int32_t)(uint32_t)(significand >> 32);
        exponent.immediate = (int32_t)(uint16_t)top;
        tier0_put(writer, low);
        tier0_put(writer, high);
        tier0_put(writer, exponent);
    }
    else if (kind == BUSTER_TYPED_LOAD)
    {
        tier0_put(writer, tier0_instruction(X86_FORM_FLD_M80, 0, tier0_integer_depths[depth - 1], BUSTER_X86_MEMORY_BASE, 0, 0));
        tier0_put(writer, tier0_memory_slot(X86_FORM_FSTP_M80, frame, depth - 1, 0));
    }
    else if (kind == BUSTER_TYPED_STORE || kind == BUSTER_TYPED_SET)
    {
        tier0_x87_operand(writer, entries, frame, i, depth - 1);
        if (kind == BUSTER_TYPED_STORE)
        {
            tier0_put(writer, tier0_x87_register(X86_FORM_FLD_ST, 0));
        }
        tier0_put(writer, tier0_instruction(X86_FORM_FSTP_M80, 0, tier0_integer_depths[depth - 2], BUSTER_X86_MEMORY_BASE, 0, 0));
        if (kind == BUSTER_TYPED_STORE)
        {
            tier0_put(writer, tier0_memory_slot(X86_FORM_FSTP_M80, frame, depth - 2, 0));
        }
    }
    else if (kind == BUSTER_TYPED_DUP)
    {
        tier0_x87_operand(writer, entries, frame, i, depth - 1);
        tier0_put(writer, tier0_memory_slot(X86_FORM_FSTP_M80, frame, depth, 0));
    }
    else if (kind == BUSTER_TYPED_LOCAL || kind == BUSTER_TYPED_STORE_LOCAL || kind == BUSTER_TYPED_SET_LOCAL)
    {
        // The object's first 10 bytes into slot d, or slot d − 1's into them (tier0_value_object's).
        const Tier0Home home = homes[function->values[i]];
        const bool local = kind == BUSTER_TYPED_LOCAL;
        if (local)
        {
            tier0_put(writer, tier0_instruction(X86_FORM_FLD_M80, 0, home.reg, home.mode, home.displacement, 0));
        }
        else
        {
            tier0_x87_operand(writer, entries, frame, i, depth - 1);
        }
        tier0_put(writer, local ? tier0_memory_slot(X86_FORM_FSTP_M80, frame, depth, 0)
                                : tier0_instruction(X86_FORM_FSTP_M80, 0, home.reg, home.mode, home.displacement, 0));
    }
    else if (kind == BUSTER_TYPED_NEG)
    {
        tier0_x87_operand(writer, entries, frame, i, depth - 1);
        tier0_put(writer, tier0_instruction(X86_FORM_FCHS, 0, 0, 0, 0, 0));
        tier0_put(writer, tier0_memory_slot(X86_FORM_FSTP_M80, frame, depth - 1, 0));
    }
    else if (kind >= BUSTER_TYPED_ADD && kind <= BUSTER_TYPED_DIV)
    {
        static const uint16_t operations[4] = { X86_FORM_FADDP_ST_ST0, X86_FORM_FSUBP_ST_ST0, X86_FORM_FMULP_ST_ST0, X86_FORM_FDIVP_ST_ST0 };
        tier0_x87_operand(writer, entries, frame, i, depth - 2);
        tier0_x87_operand(writer, entries, frame, i, depth - 1);
        tier0_put(writer, tier0_x87_register(operations[kind - BUSTER_TYPED_ADD], 1));
        tier0_put(writer, tier0_memory_slot(X86_FORM_FSTP_M80, frame, depth - 2, 0));
    }
    else if (kind >= BUSTER_TYPED_EQ && kind <= BUSTER_TYPED_GE)
    {
        // st0 the first operand (a, at d − 2) for EQ, NE, GT and GE, the last (b) for LT and LE.
        const bool swapped = kind == BUSTER_TYPED_LT || kind == BUSTER_TYPED_LE;
        // C's relational operators raise invalid for a quiet NaN too; equality raises it only for a signaling NaN.
        const bool quiet = kind == BUSTER_TYPED_EQ || kind == BUSTER_TYPED_NE;
        const uint8_t result = tier0_integer_depths[depth - 2];
        const uint8_t scratch = tier0_integer_depths[depth - 1];
        tier0_x87_operand(writer, entries, frame, i, swapped ? depth - 2 : depth - 1);
        tier0_x87_operand(writer, entries, frame, i, swapped ? depth - 1 : depth - 2);
        tier0_put(writer, tier0_x87_register(quiet ? X86_FORM_FUCOMIP_ST0_ST : X86_FORM_FCOMIP_ST0_ST, 1));
        tier0_put(writer, tier0_x87_register(X86_FORM_FSTP_ST, 0));
        if (quiet)
        {
            const bool equal = kind == BUSTER_TYPED_EQ;
            tier0_put(writer, tier0_instruction(equal ? X86_FORM_SETE_RM8 : X86_FORM_SETNE_RM8, 0, result, BUSTER_X86_REGISTER_DIRECT, 0, 0));
            tier0_put(writer, tier0_instruction(equal ? X86_FORM_SETNP_RM8 : X86_FORM_SETP_RM8, 0, scratch, BUSTER_X86_REGISTER_DIRECT, 0, 0));
            tier0_put(writer, tier0_instruction(equal ? X86_FORM_AND_RM8_R8 : X86_FORM_OR_RM8_R8, scratch, result, BUSTER_X86_REGISTER_DIRECT, 0, 0));
        }
        else
        {
            const bool strict = kind == BUSTER_TYPED_GT || kind == BUSTER_TYPED_LT;
            tier0_put(writer, tier0_instruction(strict ? X86_FORM_SETA_RM8 : X86_FORM_SETAE_RM8, 0, result, BUSTER_X86_REGISTER_DIRECT, 0, 0));
        }
        tier0_put(writer, tier0_instruction(X86_FORM_MOVZX_R32_RM8, result, result, BUSTER_X86_REGISTER_DIRECT, 0, 0));
    }
    else if (tier0_class_x87(class))
    {
        // CONVERT to F80 from the operand's class (the variant).
        const uint32_t from = entries->variants[i];
        if (from == BUSTER_TYPED_CLASS_F32 || from == BUSTER_TYPED_CLASS_F64)
        {
            const bool single = from == BUSTER_TYPED_CLASS_F32;
            tier0_put(writer, tier0_red_zone(writer, single ? X86_FORM_MOVSS_XM32_X : X86_FORM_MOVSD_XM64_X, (uint8_t)(floating - 1), 0));
            tier0_put(writer, tier0_red_zone(writer, single ? X86_FORM_FLD_M32 : X86_FORM_FLD_M64, 0, 0));
            tier0_put(writer, tier0_memory_slot(X86_FORM_FSTP_M80, frame, depth, 0));
        }
        else if (!tier0_class_x87(from))
        {
            // An integer operand is in its depth's register; a float's isn't, and its depth can pass the table's (#4741).
            const uint8_t operand = tier0_integer_depths[depth - 1];
            const bool wide = from == BUSTER_TYPED_CLASS_U32 || tier0_class_bytes(from) == 8;
            if (tier0_class_bytes(from) < 4)
            {
                tier0_put(writer, tier0_instruction(tier0_load_form(from), operand, operand, BUSTER_X86_REGISTER_DIRECT, 0, 0));
            }
            else if (from == BUSTER_TYPED_CLASS_U32)
            {
                tier0_put(writer, tier0_instruction(X86_FORM_MOV_R32_RM32, operand, operand, BUSTER_X86_REGISTER_DIRECT, 0, 0));
            }
            tier0_put(writer, tier0_red_zone(writer, wide ? X86_FORM_MOV_RM64_R64 : X86_FORM_MOV_RM32_R32, operand, 0));
            tier0_put(writer, tier0_red_zone(writer, wide ? X86_FORM_FILD_M64 : X86_FORM_FILD_M32, 0, 0));
            if (from == BUSTER_TYPED_CLASS_U64)
            {
                // 2^64 as a float (0x5f800000) where the top bit is set, else 0: sar makes the bit a mask.
                tier0_put(writer, tier0_instruction(X86_FORM_SAR_RM64_IMM8, 0, operand, BUSTER_X86_REGISTER_DIRECT, 0, 63));
                tier0_put(writer, tier0_instruction(X86_FORM_AND_RM32_IMM32, 0, operand, BUSTER_X86_REGISTER_DIRECT, 0, 0x5f800000));
                tier0_put(writer, tier0_red_zone(writer, X86_FORM_MOV_RM32_R32, operand, 1));
                tier0_put(writer, tier0_red_zone(writer, X86_FORM_FADD_M32, 0, 1));
            }
            tier0_put(writer, tier0_memory_slot(X86_FORM_FSTP_M80, frame, depth - 1, 0));
        }
    }
    else if (tier0_class_floating(class))
    {
        // CONVERT from F80 to float or double.
        const bool single = class == BUSTER_TYPED_CLASS_F32;
        tier0_x87_operand(writer, entries, frame, i, depth - 1);
        tier0_put(writer, tier0_red_zone(writer, single ? X86_FORM_FSTP_M32 : X86_FORM_FSTP_M64, 0, 0));
        tier0_put(writer, tier0_red_zone(writer, single ? X86_FORM_MOVSS_X_XM32 : X86_FORM_MOVSD_X_XM64, (uint8_t)floating, 0));
    }
    else
    {
        // CONVERT from F80 to an integer class, truncating.
        const uint8_t result = tier0_integer_depths[depth - 1];
        tier0_x87_truncate(writer, result);
        tier0_x87_operand(writer, entries, frame, i, depth - 1);
        if (class == BUSTER_TYPED_CLASS_U64)
        {
            const uint8_t high = tier0_integer_depths[depth];
            X86Instruction limit = tier0_red_zone(writer, X86_FORM_MOV_RM32_IMM32, 0, 3);
            limit.immediate = 0x5f000000;
            tier0_put(writer, limit);
            tier0_put(writer, tier0_red_zone(writer, X86_FORM_FLD_M32, 0, 3));
            tier0_put(writer, tier0_x87_register(X86_FORM_FUCOMI_ST0_ST, 1));
            tier0_put(writer, tier0_instruction(X86_FORM_SETBE_RM8, 0, high, BUSTER_X86_REGISTER_DIRECT, 0, 0));
            tier0_put(writer, tier0_instruction(X86_FORM_FLDZ, 0, 0, 0, 0, 0));
            tier0_put(writer, tier0_x87_register(X86_FORM_FCMOVBE_ST0_ST, 1));
            tier0_put(writer, tier0_x87_register(X86_FORM_FSTP_ST, 1));
            tier0_put(writer, tier0_x87_register(X86_FORM_FSUBP_ST_ST0, 1));
            tier0_put(writer, tier0_red_zone(writer, X86_FORM_FISTP_M64, 0, 2));
            tier0_put(writer, tier0_red_zone(writer, X86_FORM_FLDCW_M16, 0, 0));
            tier0_put(writer, tier0_instruction(X86_FORM_MOVZX_R32_RM8, high, high, BUSTER_X86_REGISTER_DIRECT, 0, 0));
            tier0_put(writer, tier0_instruction(X86_FORM_SHL_RM64_IMM8, 0, high, BUSTER_X86_REGISTER_DIRECT, 0, 63));
            tier0_put(writer, tier0_red_zone(writer, X86_FORM_XOR_R64_RM64, high, 2));
            tier0_put(writer, tier0_instruction(X86_FORM_MOV_R64_RM64, result, high, BUSTER_X86_REGISTER_DIRECT, 0, 0));
        }
        else
        {
            // A narrow type stores through the next signed width (#4804, #4848): fistp's indefinite value at that
            // width (out of range, NaN, Inf) is the result's, where the 64-bit store truncated to the low bits
            // instead; I8 and U8 store at m16, I16 at m16 and U16 at m32, as clang's code does, the load then
            // reading at the class's width and extending as a load of the class does.
            const bool narrow = class == BUSTER_TYPED_CLASS_I8 || class == BUSTER_TYPED_CLASS_I16 || class == BUSTER_TYPED_CLASS_I32 ||
                                class == BUSTER_TYPED_CLASS_U8 || class == BUSTER_TYPED_CLASS_U16;
            const uint32_t fistp = class == BUSTER_TYPED_CLASS_I32 || class == BUSTER_TYPED_CLASS_U16 ? X86_FORM_FISTP_M32 :
                                   narrow ? X86_FORM_FISTP_M16 : X86_FORM_FISTP_M64;
            tier0_put(writer, tier0_red_zone(writer, fistp, 0, 2));
            tier0_put(writer, tier0_red_zone(writer, X86_FORM_FLDCW_M16, 0, 0));
            tier0_put(writer, tier0_red_zone(writer, narrow ? tier0_load_form(class) : X86_FORM_MOV_R64_RM64, result, 2));
        }
    }
}

// How many records tier0_emit_x87 writes for entry i, without writing them (tier0_count_deferred's).
static uint32_t tier0_count_x87(const Tier0Entries* entries, uint32_t i)
{
    const uint32_t kind = entries->key_kinds[i];
    const uint32_t class = entries->key_classes[i];
    uint32_t count = 0;
    if (kind == BUSTER_TYPED_CONST && entries->x87_sources != NULL)
    {
        count = entries->x87_sources[i][0].form != 0 ? 2 : 0;
    }
    else if (kind == BUSTER_TYPED_CONST || kind == BUSTER_TYPED_NEG)
    {
        count = 3;
    }
    else if (kind == BUSTER_TYPED_LOAD || kind == BUSTER_TYPED_SET || kind == BUSTER_TYPED_DUP || kind == BUSTER_TYPED_LOCAL || kind == BUSTER_TYPED_STORE_LOCAL ||
             kind == BUSTER_TYPED_SET_LOCAL)
    {
        count = 2;
    }
    else if (kind == BUSTER_TYPED_STORE || (kind >= BUSTER_TYPED_ADD && kind <= BUSTER_TYPED_DIV))
    {
        count = 4;
    }
    else if (kind >= BUSTER_TYPED_EQ && kind <= BUSTER_TYPED_GE)
    {
        count = kind == BUSTER_TYPED_EQ || kind == BUSTER_TYPED_NE ? 8 : 6;
    }
    else if (tier0_class_x87(class))
    {
        const uint32_t from = entries->variants[i];
        count = tier0_class_x87(from) ? 0 : tier0_class_floating(from) ? 3 : from == BUSTER_TYPED_CLASS_U64 ? 7 : tier0_class_bytes(from) < 4 || from == BUSTER_TYPED_CLASS_U32 ? 4 : 3;
    }
    else if (tier0_class_floating(class))
    {
        count = 3;
    }
    else
    {
        count = BUSTER_TIER0_X87_TRUNCATE_RECORDS + 1 + (class == BUSTER_TYPED_CLASS_U64 ? 14 : 3);
    }
    return count;
}

// A 128-bit integer entry's records, in its plan's registers (tier0_int128_plan; s0, s1 and s2 below): its operands from
// their slots (an I128 or U128 operand at integer depth d in slot d, its low half at 0 and its high half at 8), its result
// into its own slot, or for an integer result, its register. With d the entry's integer depth:
//   - CONST: the value's halves stored into slot d as sign-extended immediates, the low one through s0 (movabs) where it
//     is past one; DUP: slot d − 1 copied into slot d through s0; LOAD: the 16 bytes at the address in the register at
//     d − 1 into slot d − 1, through s0; STORE and SET: slot d − 1 to the address in the register at d − 2, through s0,
//     STORE's into slot d − 2 too; LOCAL: its object's 16 bytes into slot d, through s0; STORE_LOCAL and SET_LOCAL: slot
//     d − 1 into its object, through s0;
//   - NEG: the low half's neg, the carry added into the high half (adc 0), then its neg, in place; NOT: each half's not;
//   - ADD, SUB, AND, OR, XOR: each half of the last operand through s0 into the first's, in place, the high halves with
//     the carry (adc, sbb), which mov leaves alone;
//   - MUL: the cross products' low halves (imul, into s0 and s1) summed, the low halves' whole product (mul, into rdx and
//     rax), its high half plus the sum, into slot d − 2; or where both operands' high halves extend their low ones alike
//     (tier0_int128_product), the low halves' product alone, by mul or imul; rax and rdx saved in the fixed slots where
//     they hold values;
//   - SHL and SHR: the value's halves into s0 (low) and s1 (high), shifted by cl as halves (shld or shrd, then shl, shr or
//     sar), then for a count of 64 or more (test cl, 64) the halves moved up or down and the vacated one filled from s2
//     (zero, or for a signed SHR the sign, sar 63, which neither shift by cl changes), by cmovne; the count moved into
//     rcx first, and rcx saved in a fixed slot where it holds a value; the shifts by cl take the count's low 6 bits. By a
//     constant count k (tier0_int128_constant_shift, its low 7 bits), the value in slot d − 1: nothing for 0; below 64,
//     the halves through s0 and s1 shifted by k as immediates; from 64 on, the half that moves through s0, shifted by
//     k − 64 into the other, and the vacated one filled (zero, or the sign: sar 63);
//   - EQ and NE: the halves' differences (xor) ORed into s0, the result's register at d − 2, then sete or setne;
//   - LT and GE: the first operand less the last as a cmp of the low halves and an sbb of the high ones, into s0, then
//     setl or setge (setb or setae for U128); GT and LE: LT and GE with the operands swapped;
//   - CONVERT from an integer class at d − 1: the value sign- or zero-extended to 64 bits in its register, stored as the
//     low half, then its sign (sar 63) or zero as the high half; to an integer class, the low half loaded into the
//     register at d − 1, whose low bits the class keeps; between I128 and U128, nothing.
static void tier0_emit_int128(const Tier0Function* function, const Tier0Entries* entries, const Tier0Frame* frame, const Tier0Home* homes, uint32_t i,
                              Tier0Writer* writer)
{
    const uint32_t kind = entries->key_kinds[i];
    const uint32_t class = entries->key_classes[i];
    const uint32_t depth = entries->depths[i];
    const Tier0Int128Plan plan = tier0_int128_plan(function, entries, i);
    const uint8_t s0 = plan.scratch[0];
    const uint8_t s1 = plan.scratch[1];
    const uint8_t s2 = plan.scratch[2];
    const uint8_t direct = BUSTER_X86_REGISTER_DIRECT;
    if (kind == BUSTER_TYPED_CONST)
    {
        const uint64_t value = function->values[i];
        X86Instruction low = tier0_memory_slot(X86_FORM_MOV_RM64_IMM32, frame, depth, 0);
        X86Instruction high = tier0_memory_slot(X86_FORM_MOV_RM64_IMM32, frame, depth, 8);
        high.immediate = class == BUSTER_TYPED_CLASS_I128 && (int64_t)value < 0 ? -1 : 0;
        if (tier0_fits_int32((int64_t)value))
        {
            low.immediate = (int32_t)value;
            tier0_put(writer, low);
        }
        else
        {
            tier0_put(writer, tier0_instruction(X86_FORM_MOV_R64_IMM64, 0, s0, direct, (int32_t)(value >> 32), (int32_t)(uint32_t)value));
            tier0_put(writer, tier0_int128_half(X86_FORM_MOV_RM64_R64, frame, depth, 0, s0));
        }
        tier0_put(writer, high);
    }
    else if (kind == BUSTER_TYPED_DUP || kind == BUSTER_TYPED_LOAD)
    {
        const uint8_t address = tier0_integer_depths[depth - 1];
        for (uint32_t half = 0; half < 2; half += 1)
        {
            if (kind == BUSTER_TYPED_DUP)
            {
                tier0_put(writer, tier0_int128_half(X86_FORM_MOV_R64_RM64, frame, depth - 1, half, s0));
            }
            else
            {
                tier0_put(writer, tier0_instruction(X86_FORM_MOV_R64_RM64, s0, address, BUSTER_X86_MEMORY_BASE, 8 * (int32_t)half, 0));
            }
            tier0_put(writer, tier0_int128_half(X86_FORM_MOV_RM64_R64, frame, kind == BUSTER_TYPED_DUP ? depth : depth - 1, half, s0));
        }
    }
    else if (kind == BUSTER_TYPED_STORE || kind == BUSTER_TYPED_SET)
    {
        const uint8_t address = tier0_integer_depths[depth - 2];
        for (uint32_t half = 0; half < 2; half += 1)
        {
            tier0_put(writer, tier0_int128_half(X86_FORM_MOV_R64_RM64, frame, depth - 1, half, s0));
            tier0_put(writer, tier0_instruction(X86_FORM_MOV_RM64_R64, s0, address, BUSTER_X86_MEMORY_BASE, 8 * (int32_t)half, 0));
            if (kind == BUSTER_TYPED_STORE)
            {
                tier0_put(writer, tier0_int128_half(X86_FORM_MOV_RM64_R64, frame, depth - 2, half, s0));
            }
        }
    }
    else if (kind == BUSTER_TYPED_LOCAL || kind == BUSTER_TYPED_STORE_LOCAL || kind == BUSTER_TYPED_SET_LOCAL)
    {
        // The object's first 16 bytes into slot d, or slot d − 1's into them (tier0_value_object's).
        const Tier0Home home = homes[function->values[i]];
        const bool local = kind == BUSTER_TYPED_LOCAL;
        for (uint32_t half = 0; half < 2; half += 1)
        {
            const int32_t displacement = home.displacement + 8 * (int32_t)half;
            tier0_put(writer, local ? tier0_instruction(X86_FORM_MOV_R64_RM64, s0, home.reg, home.mode, displacement, 0)
                                    : tier0_int128_half(X86_FORM_MOV_R64_RM64, frame, depth - 1, half, s0));
            tier0_put(writer, local ? tier0_int128_half(X86_FORM_MOV_RM64_R64, frame, depth, half, s0)
                                    : tier0_instruction(X86_FORM_MOV_RM64_R64, s0, home.reg, home.mode, displacement, 0));
        }
    }
    else if (kind == BUSTER_TYPED_NEG)
    {
        X86Instruction carry = tier0_memory_slot(X86_FORM_ADC_RM64_IMM8, frame, depth - 1, 8);
        carry.immediate = 0;
        tier0_put(writer, tier0_memory_slot(X86_FORM_NEG_RM64, frame, depth - 1, 0));
        tier0_put(writer, carry);
        tier0_put(writer, tier0_memory_slot(X86_FORM_NEG_RM64, frame, depth - 1, 8));
    }
    else if (kind == BUSTER_TYPED_NOT)
    {
        tier0_put(writer, tier0_memory_slot(X86_FORM_NOT_RM64, frame, depth - 1, 0));
        tier0_put(writer, tier0_memory_slot(X86_FORM_NOT_RM64, frame, depth - 1, 8));
    }
    else if (kind == BUSTER_TYPED_MUL)
    {
        if (plan.save_rax)
        {
            tier0_spill(writer, frame, X86_REGISTER_RAX, frame->fixed_area, false);
        }
        if (plan.save_rdx)
        {
            tier0_spill(writer, frame, X86_REGISTER_RDX, frame->fixed_area + 8, false);
        }
        const uint32_t product = tier0_int128_product(function, entries, i);
        if (product != 0)
        {
            tier0_put(writer, tier0_int128_half(X86_FORM_MOV_R64_RM64, frame, depth - 2, 0, X86_REGISTER_RAX));
            tier0_put(writer, tier0_memory_slot(product == BUSTER_TIER0_INT128_ZERO ? X86_FORM_MUL_RM64 : X86_FORM_IMUL_RM64, frame, depth - 1, 0));
        }
        else
        {
            tier0_put(writer, tier0_int128_half(X86_FORM_MOV_R64_RM64, frame, depth - 2, 1, s0));
            tier0_put(writer, tier0_int128_half(X86_FORM_IMUL_R64_RM64, frame, depth - 1, 0, s0));
            tier0_put(writer, tier0_int128_half(X86_FORM_MOV_R64_RM64, frame, depth - 1, 1, s1));
            tier0_put(writer, tier0_int128_half(X86_FORM_IMUL_R64_RM64, frame, depth - 2, 0, s1));
            tier0_put(writer, tier0_instruction(X86_FORM_ADD_R64_RM64, s0, s1, direct, 0, 0));
            tier0_put(writer, tier0_int128_half(X86_FORM_MOV_R64_RM64, frame, depth - 2, 0, X86_REGISTER_RAX));
            tier0_put(writer, tier0_memory_slot(X86_FORM_MUL_RM64, frame, depth - 1, 0));
            tier0_put(writer, tier0_instruction(X86_FORM_ADD_R64_RM64, X86_REGISTER_RDX, s0, direct, 0, 0));
        }
        tier0_put(writer, tier0_int128_half(X86_FORM_MOV_RM64_R64, frame, depth - 2, 0, X86_REGISTER_RAX));
        tier0_put(writer, tier0_int128_half(X86_FORM_MOV_RM64_R64, frame, depth - 2, 1, X86_REGISTER_RDX));
        if (plan.save_rax)
        {
            tier0_spill(writer, frame, X86_REGISTER_RAX, frame->fixed_area, true);
        }
        if (plan.save_rdx)
        {
            tier0_spill(writer, frame, X86_REGISTER_RDX, frame->fixed_area + 8, true);
        }
    }
    else if (tier0_int128_constant_shift(entries, i))
    {
        const uint32_t shift = (uint32_t)function->values[i - 1] & 127;
        const bool right = kind == BUSTER_TYPED_SHR;
        const bool arithmetic = right && class == BUSTER_TYPED_CLASS_I128;
        const uint32_t by = !right ? X86_FORM_SHL_RM64_IMM8 : arithmetic ? X86_FORM_SAR_RM64_IMM8 : X86_FORM_SHR_RM64_IMM8;
        if (shift != 0 && shift < 64)
        {
            tier0_put(writer, tier0_int128_half(X86_FORM_MOV_R64_RM64, frame, depth - 1, 0, s0));
            tier0_put(writer, tier0_int128_half(X86_FORM_MOV_R64_RM64, frame, depth - 1, 1, s1));
            tier0_put(writer, right ? tier0_instruction(X86_FORM_SHRD_RM64_R64_IMM8, s1, s0, direct, 0, (int32_t)shift)
                                    : tier0_instruction(X86_FORM_SHLD_RM64_R64_IMM8, s0, s1, direct, 0, (int32_t)shift));
            tier0_put(writer, tier0_instruction(by, 0, right ? s1 : s0, direct, 0, (int32_t)shift));
            tier0_put(writer, tier0_int128_half(X86_FORM_MOV_RM64_R64, frame, depth - 1, 0, s0));
            tier0_put(writer, tier0_int128_half(X86_FORM_MOV_RM64_R64, frame, depth - 1, 1, s1));
        }
        else if (shift >= 64)
        {
            // The half that moves, into the other, then the vacated one filled.
            const uint32_t moved = right ? 1 : 0;
            tier0_put(writer, tier0_int128_half(X86_FORM_MOV_R64_RM64, frame, depth - 1, moved, s0));
            if (shift != 64)
            {
                tier0_put(writer, tier0_instruction(by, 0, s0, direct, 0, (int32_t)(shift - 64)));
            }
            tier0_put(writer, tier0_int128_half(X86_FORM_MOV_RM64_R64, frame, depth - 1, 1 - moved, s0));
            if (arithmetic)
            {
                tier0_put(writer, tier0_instruction(X86_FORM_SAR_RM64_IMM8, 0, s0, direct, 0, 63));
                tier0_put(writer, tier0_int128_half(X86_FORM_MOV_RM64_R64, frame, depth - 1, moved, s0));
            }
            else
            {
                tier0_put(writer, tier0_memory_slot(X86_FORM_MOV_RM64_IMM32, frame, depth - 1, 8 * (int32_t)moved));
            }
        }
    }
    else if (kind == BUSTER_TYPED_SHL || kind == BUSTER_TYPED_SHR)
    {
        const uint8_t count = tier0_integer_depths[depth - 1];
        const bool right = kind == BUSTER_TYPED_SHR;
        if (plan.save_rcx)
        {
            tier0_spill(writer, frame, X86_REGISTER_RCX, frame->fixed_area, false);
        }
        if (count != X86_REGISTER_RCX)
        {
            tier0_put(writer, tier0_instruction(X86_FORM_MOV_R32_RM32, X86_REGISTER_RCX, count, direct, 0, 0));
        }
        tier0_put(writer, tier0_int128_half(X86_FORM_MOV_R64_RM64, frame, depth - 2, 0, s0));
        tier0_put(writer, tier0_int128_half(X86_FORM_MOV_R64_RM64, frame, depth - 2, 1, s1));
        if (right && class == BUSTER_TYPED_CLASS_I128)
        {
            tier0_put(writer, tier0_instruction(X86_FORM_SHRD_RM64_R64_CL, s1, s0, direct, 0, 0));
            tier0_put(writer, tier0_instruction(X86_FORM_MOV_R64_RM64, s2, s1, direct, 0, 0));
            tier0_put(writer, tier0_instruction(X86_FORM_SAR_RM64_IMM8, 0, s2, direct, 0, 63));
            tier0_put(writer, tier0_instruction(X86_FORM_SAR_RM64_CL, 0, s1, direct, 0, 0));
        }
        else if (right)
        {
            tier0_put(writer, tier0_instruction(X86_FORM_SHRD_RM64_R64_CL, s1, s0, direct, 0, 0));
            tier0_put(writer, tier0_instruction(X86_FORM_SHR_RM64_CL, 0, s1, direct, 0, 0));
            tier0_put(writer, tier0_instruction(X86_FORM_XOR_R32_RM32, s2, s2, direct, 0, 0));
        }
        else
        {
            tier0_put(writer, tier0_instruction(X86_FORM_SHLD_RM64_R64_CL, s0, s1, direct, 0, 0));
            tier0_put(writer, tier0_instruction(X86_FORM_SHL_RM64_CL, 0, s0, direct, 0, 0));
            tier0_put(writer, tier0_instruction(X86_FORM_XOR_R32_RM32, s2, s2, direct, 0, 0));
        }
        // From a count of 64 on, the half that moved holds the whole value's bits: a right shift's low half takes the high
        // one, and a left shift's high half the low one, the other filled.
        const uint8_t moved = right ? s0 : s1;
        const uint8_t vacated = right ? s1 : s0;
        tier0_put(writer, tier0_instruction(X86_FORM_TEST_RM8_IMM8, 0, X86_REGISTER_RCX, direct, 0, 64));
        tier0_put(writer, tier0_instruction(X86_FORM_CMOVNE_R64_RM64, moved, vacated, direct, 0, 0));
        tier0_put(writer, tier0_instruction(X86_FORM_CMOVNE_R64_RM64, vacated, s2, direct, 0, 0));
        tier0_put(writer, tier0_int128_half(X86_FORM_MOV_RM64_R64, frame, depth - 2, 0, s0));
        tier0_put(writer, tier0_int128_half(X86_FORM_MOV_RM64_R64, frame, depth - 2, 1, s1));
        if (plan.save_rcx)
        {
            tier0_spill(writer, frame, X86_REGISTER_RCX, frame->fixed_area, true);
        }
    }
    else if (kind == BUSTER_TYPED_EQ || kind == BUSTER_TYPED_NE)
    {
        tier0_put(writer, tier0_int128_half(X86_FORM_MOV_R64_RM64, frame, depth - 2, 0, s0));
        tier0_put(writer, tier0_int128_half(X86_FORM_XOR_R64_RM64, frame, depth - 1, 0, s0));
        tier0_put(writer, tier0_int128_half(X86_FORM_MOV_R64_RM64, frame, depth - 2, 1, s1));
        tier0_put(writer, tier0_int128_half(X86_FORM_XOR_R64_RM64, frame, depth - 1, 1, s1));
        tier0_put(writer, tier0_instruction(X86_FORM_OR_R64_RM64, s0, s1, direct, 0, 0));
        tier0_put(writer, tier0_instruction(kind == BUSTER_TYPED_EQ ? X86_FORM_SETE_RM8 : X86_FORM_SETNE_RM8, 0, s0, direct, 0, 0));
        tier0_put(writer, tier0_instruction(X86_FORM_MOVZX_R32_RM8, s0, s0, direct, 0, 0));
    }
    else if (kind >= BUSTER_TYPED_LT && kind <= BUSTER_TYPED_GE)
    {
        const bool swapped = kind == BUSTER_TYPED_GT || kind == BUSTER_TYPED_LE;
        const bool less = kind == BUSTER_TYPED_LT || kind == BUSTER_TYPED_GT;
        const bool is_signed = class == BUSTER_TYPED_CLASS_I128;
        const uint32_t first = swapped ? depth - 1 : depth - 2;
        const uint32_t last = swapped ? depth - 2 : depth - 1;
        const uint32_t set = less ? (is_signed ? X86_FORM_SETL_RM8 : X86_FORM_SETB_RM8) : (is_signed ? X86_FORM_SETGE_RM8 : X86_FORM_SETAE_RM8);
        tier0_put(writer, tier0_int128_half(X86_FORM_MOV_R64_RM64, frame, first, 0, s0));
        tier0_put(writer, tier0_int128_half(X86_FORM_CMP_R64_RM64, frame, last, 0, s0));
        tier0_put(writer, tier0_int128_half(X86_FORM_MOV_R64_RM64, frame, first, 1, s0));
        tier0_put(writer, tier0_int128_half(X86_FORM_SBB_R64_RM64, frame, last, 1, s0));
        tier0_put(writer, tier0_instruction(set, 0, s0, direct, 0, 0));
        tier0_put(writer, tier0_instruction(X86_FORM_MOVZX_R32_RM8, s0, s0, direct, 0, 0));
    }
    else if (kind >= BUSTER_TYPED_ADD && kind <= BUSTER_TYPED_XOR)
    {
        // ADD, SUB, AND, OR and XOR (no 128-bit entry divides).
        const uint32_t low = kind == BUSTER_TYPED_ADD   ? X86_FORM_ADD_RM64_R64
                             : kind == BUSTER_TYPED_SUB ? X86_FORM_SUB_RM64_R64
                             : kind == BUSTER_TYPED_AND ? X86_FORM_AND_RM64_R64
                             : kind == BUSTER_TYPED_OR  ? X86_FORM_OR_RM64_R64
                                                        : X86_FORM_XOR_RM64_R64;
        const uint32_t high = kind == BUSTER_TYPED_ADD ? X86_FORM_ADC_RM64_R64 : kind == BUSTER_TYPED_SUB ? X86_FORM_SBB_RM64_R64 : low;
        for (uint32_t half = 0; half < 2; half += 1)
        {
            tier0_put(writer, tier0_int128_half(X86_FORM_MOV_R64_RM64, frame, depth - 1, half, s0));
            tier0_put(writer, tier0_int128_half(half == 0 ? low : high, frame, depth - 2, half, s0));
        }
    }
    else if (tier0_class_int128(class) && !tier0_class_int128(entries->variants[i]))
    {
        // CONVERT from an integer class: its value in s0, the register at d − 1.
        const uint32_t from = entries->variants[i];
        if (tier0_class_bytes(from) < 8)
        {
            static const uint16_t extensions[BUSTER_TYPED_CLASS_U32 + 1] = {
                [BUSTER_TYPED_CLASS_I8] = X86_FORM_MOVSX_R64_RM8,   [BUSTER_TYPED_CLASS_U8] = X86_FORM_MOVZX_R32_RM8,
                [BUSTER_TYPED_CLASS_I16] = X86_FORM_MOVSX_R64_RM16, [BUSTER_TYPED_CLASS_U16] = X86_FORM_MOVZX_R32_RM16,
                [BUSTER_TYPED_CLASS_I32] = X86_FORM_MOVSXD_R64_RM32, [BUSTER_TYPED_CLASS_U32] = X86_FORM_MOV_R32_RM32,
            };
            tier0_put(writer, tier0_instruction(extensions[from], s0, s0, direct, 0, 0));
        }
        tier0_put(writer, tier0_int128_half(X86_FORM_MOV_RM64_R64, frame, depth - 1, 0, s0));
        if (tier0_class_signed(from))
        {
            tier0_put(writer, tier0_instruction(X86_FORM_SAR_RM64_IMM8, 0, s0, direct, 0, 63));
            tier0_put(writer, tier0_int128_half(X86_FORM_MOV_RM64_R64, frame, depth - 1, 1, s0));
        }
        else
        {
            tier0_put(writer, tier0_memory_slot(X86_FORM_MOV_RM64_IMM32, frame, depth - 1, 8));
        }
    }
    else if (!tier0_class_int128(class))
    {
        // CONVERT to an integer class.
        tier0_put(writer, tier0_int128_half(X86_FORM_MOV_R64_RM64, frame, depth - 1, 0, s0));
    }
}

// How many records tier0_emit_int128 writes for entry i, without writing them (tier0_count_deferred's).
static uint32_t tier0_count_int128(const Tier0Function* function, const Tier0Entries* entries, uint32_t i)
{
    const uint32_t kind = entries->key_kinds[i];
    const uint32_t class = entries->key_classes[i];
    const Tier0Int128Plan plan = tier0_int128_plan(function, entries, i);
    uint32_t count = 0;
    if (kind == BUSTER_TYPED_CONST)
    {
        count = tier0_fits_int32((int64_t)function->values[i]) ? 2 : 3;
    }
    else if (kind == BUSTER_TYPED_DUP || kind == BUSTER_TYPED_LOAD || kind == BUSTER_TYPED_SET || kind == BUSTER_TYPED_LOCAL || kind == BUSTER_TYPED_STORE_LOCAL ||
             kind == BUSTER_TYPED_SET_LOCAL)
    {
        count = 4;
    }
    else if (kind == BUSTER_TYPED_STORE)
    {
        count = 6;
    }
    else if (kind == BUSTER_TYPED_NEG || kind == BUSTER_TYPED_NOT)
    {
        count = kind == BUSTER_TYPED_NEG ? 3 : 2;
    }
    else if (kind == BUSTER_TYPED_MUL)
    {
        count = (tier0_int128_product(function, entries, i) != 0 ? 4 : 10) + 2 * ((plan.save_rax ? 1u : 0u) + (plan.save_rdx ? 1u : 0u));
    }
    else if (tier0_int128_constant_shift(entries, i))
    {
        const uint32_t shift = (uint32_t)function->values[i - 1] & 127;
        const bool arithmetic = kind == BUSTER_TYPED_SHR && class == BUSTER_TYPED_CLASS_I128;
        count = shift == 0 ? 0 : shift < 64 ? 6 : 2 + (shift != 64 ? 1u : 0u) + (arithmetic ? 2u : 1u);
    }
    else if (kind == BUSTER_TYPED_SHL || kind == BUSTER_TYPED_SHR)
    {
        const bool arithmetic = kind == BUSTER_TYPED_SHR && class == BUSTER_TYPED_CLASS_I128;
        const bool moved = tier0_integer_depths[entries->depths[i] - 1] != X86_REGISTER_RCX;
        count = (plan.save_rcx ? 2u : 0u) + (moved ? 1u : 0u) + 2 + (arithmetic ? 4u : 3u) + 3 + 2;
    }
    else if (kind == BUSTER_TYPED_EQ || kind == BUSTER_TYPED_NE)
    {
        count = 7;
    }
    else if (kind >= BUSTER_TYPED_LT && kind <= BUSTER_TYPED_GE)
    {
        count = 6;
    }
    else if (kind >= BUSTER_TYPED_ADD && kind <= BUSTER_TYPED_XOR)
    {
        count = 4;
    }
    else if (tier0_class_int128(class) && !tier0_class_int128(entries->variants[i]))
    {
        const uint32_t from = entries->variants[i];
        count = (tier0_class_bytes(from) < 8 ? 1u : 0u) + 1 + (tier0_class_signed(from) ? 2u : 1u);
    }
    else if (!tier0_class_int128(class))
    {
        count = 1;
    }
    return count;
}

// Whether entry i is a vector's (tier0_emit_vector_entry's): an X86 entry, or one keyed by class VECTOR, or a mask's
// (tier0_mask_entry's, #179: keyed by class MASK, or a conversion from one). A call is tier0_emit_call's, and none passes
// or returns a VECTOR value or a mask.
static bool tier0_vector_entry(const Tier0Entries* entries, uint32_t i)
{
    return entries->key_kinds[i] == BUSTER_TYPED_X86 || entries->key_classes[i] >= BUSTER_TYPED_CLASS_VECTOR ||
           (entries->key_kinds[i] == BUSTER_TYPED_CONVERT && entries->variants[i] == BUSTER_TYPED_CLASS_MASK);
}

// A vector's slot of integer depth `depth`, from rsp (or rbp with a frame pointer), as the memory operand of `form`, with
// vector register `reg`.
static X86Instruction tier0_vector_slot(uint32_t form, const Tier0Frame* frame, uint32_t depth, uint8_t reg)
{
    const int64_t displacement = (int64_t)frame->vector_area + BUSTER_TIER0_VECTOR_SLOT_BYTES * (int64_t)depth + frame->bias;
    return tier0_instruction(form, reg, frame->base, BUSTER_X86_MEMORY_BASE, (int32_t)displacement, 0);
}

// The register a VECTOR entry copies its value through (tier0_emit_vector_value's): zmm16, which only EVEX forms name, so
// that no value of the floating stack's is in it.
#define BUSTER_TIER0_VECTOR_SCRATCH 16

// The load and store of a vector's `bytes`, which take any address and any of the 32 vector registers: vmovdqu64's of
// 16, 32 or 64, and the EVEX forms of vmovd and vmovq of 4 and 8, whose loads zero the register past them.
static uint32_t tier0_vector_load(uint32_t bytes)
{
    return bytes == 4    ? X86_FORM_VMOVD_X_RM32_EVEX
           : bytes == 8  ? X86_FORM_VMOVQ_X_XM64_EVEX
           : bytes == 16 ? X86_FORM_VMOVDQU64_X_XM128
           : bytes == 32 ? X86_FORM_VMOVDQU64_Y_YM256
                         : X86_FORM_VMOVDQU64_Z_ZM512;
}

static uint32_t tier0_vector_store(uint32_t bytes)
{
    return bytes == 4    ? X86_FORM_VMOVD_RM32_X_EVEX
           : bytes == 8  ? X86_FORM_VMOVQ_XM64_X_EVEX
           : bytes == 16 ? X86_FORM_VMOVDQU64_XM128_X
           : bytes == 32 ? X86_FORM_VMOVDQU64_YM256_Y
                         : X86_FORM_VMOVDQU64_ZM512_Z;
}

// A non-EVEX function's exact-width moves. Loads of 4 or 8 bytes zero the remaining XMM bytes; a VEX load also
// zeroes the upper YMM bytes. Wider values' transport is split by tier0_emit_vector_baseline, never read past them.
static uint32_t tier0_vector_target_load(const Tier0Function* function, uint32_t bytes)
{
    const bool avx = function->vector_bytes == 32;
    return tier0_vector_evex(function) ? tier0_vector_load(bytes) :
           bytes == 4 ? (avx ? X86_FORM_VMOVD_X_RM32 : X86_FORM_MOVD_X_RM32) :
           bytes == 8 ? (avx ? X86_FORM_VMOVQ_X_XM64 : X86_FORM_MOVQ_X_XM64) :
           bytes == 16 ? (avx ? X86_FORM_VMOVUPS_X_XM128 : X86_FORM_MOVUPS_X_XM) : X86_FORM_VMOVDQU_Y_YM256;
}

static uint32_t tier0_vector_target_store(const Tier0Function* function, uint32_t bytes)
{
    const bool avx = function->vector_bytes == 32;
    return tier0_vector_evex(function) ? tier0_vector_store(bytes) :
           bytes == 4 ? (avx ? X86_FORM_VMOVD_RM32_X : X86_FORM_MOVD_RM32_X) :
           bytes == 8 ? (avx ? X86_FORM_VMOVQ_XM64_X : X86_FORM_MOVQ_XM64_X) :
           bytes == 16 ? (avx ? X86_FORM_VMOVUPS_XM128_X : X86_FORM_MOVUPS_XM_X) : X86_FORM_VMOVDQU_YM256_Y;
}

// The 8-byte words of vector constant k that its bytes reach: a constant of 4 bytes has its word's low half, and the
// slot's bytes past a value's are unspecified, so its word is stored whole.
static uint32_t tier0_vector_words(const Tier0Function* function, uint64_t k)
{
    return (function->vector_constant_bytes[k] + 7) / 8;
}

// Whether constant k's word w is a sign-extended imm32, which one mov qword [slot], imm32 stores; any other takes two
// mov dword.
static bool tier0_vector_word_fits(const Tier0Function* function, uint64_t k, uint32_t w)
{
    return x86_immediate_encodes(X86_FORM_MOV_RM64_IMM32, (int64_t)function->vector_constants[8 * k + w]);
}

// Whether constant k is all zeros up to its bytes, which vpxord and one store make.
static bool tier0_vector_zero(const Tier0Function* function, uint64_t k)
{
    uint64_t bits = 0;
    for (uint32_t w = 0; w < tier0_vector_words(function, k); w += 1)
    {
        bits |= function->vector_constants[8 * k + w];
    }
    return bits == 0;
}

#include "tier0_vector_baseline.inc"

// A deep stack window may spill or fill registers between adjacent entries. Its slots already carry the value
// across those transitions. Otherwise a unary vector row's VECTOR(0) is the first free floating register at all three entries.
static bool tier0_vector_in_register(const Tier0Entries* entries, uint32_t i)
{
    bool direct = entries->variants[i] == BUSTER_TIER0_VARIANT_VECTOR_REGISTER;
    if (direct && entries->deep != NULL)
    {
        const uint32_t kind = entries->key_kinds[i];
        const uint32_t load = kind == BUSTER_TYPED_LOAD ? i : kind == BUSTER_TYPED_X86 ? i - 1 : i - 2;
        direct = (entries->deep[load] | entries->deep[load + 1] | entries->deep[load + 2]) == 0;
    }
    return direct;
}

// A VECTOR entry's records (tier0_vector_entry's but X86's), its value through zmm16 (BUSTER_TIER0_VECTOR_SCRATCH), with
// d the entry's integer depth:
//   - CONST: zeros by vpxord and a store into slot d; any other constant, its words up to its bytes stored into slot d as
//     immediates, a mov qword of a sign-extended imm32 or two mov dword each;
//   - DUP: slot d − 1 copied into slot d;
//   - LOAD: the value's bytes at the address in the register at d − 1 into slot d − 1; STORE and SET: slot d − 1's into
//     the bytes at the address in the register at d − 2, STORE's kept in slot d − 2 too;
//   - LOCAL: its object's bytes into slot d; STORE_LOCAL and SET_LOCAL: slot d − 1's into them.
// A slot's copies move all 64 bytes, whose bytes past the value's are unspecified, as a narrow integer's register's are.
static void tier0_emit_vector_value(const Tier0Function* function, const Tier0Entries* entries, const Tier0Frame* frame, const Tier0Home* homes, uint32_t i,
                                    Tier0Writer* writer)
{
    const uint32_t kind = entries->key_kinds[i];
    const uint32_t depth = entries->depths[i];
    const uint64_t value = function->values[i];
    const uint8_t scratch = BUSTER_TIER0_VECTOR_SCRATCH;
    if (tier0_vector_in_register(entries, i))
    {
        const bool load = kind == BUSTER_TYPED_LOAD;
        const uint32_t form = load ? tier0_vector_target_load(function, (uint32_t)value) : tier0_vector_target_store(function, (uint32_t)value);
        const uint8_t base = tier0_integer_depths[depth - (load ? 1 : 2)];
        tier0_put(writer, tier0_instruction(form, entries->floating_depths[i], base, BUSTER_X86_MEMORY_BASE, 0, 0));
    }
    else if (!tier0_vector_evex(function) && (kind != BUSTER_TYPED_CONST || tier0_vector_zero(function, value)))
    {
        tier0_emit_vector_baseline(function, entries, frame, homes, i, writer);
    }
    else if (kind == BUSTER_TYPED_CONST && tier0_vector_zero(function, value))
    {
        // The xmm form zeroes the whole register; a target without AVX512VL has only the zmm one (#3880).
        const uint32_t zero = function->vector_bytes == BUSTER_TIER0_VECTOR_WIDE ? X86_FORM_VPXORD_Z_Z_ZM512 : X86_FORM_VPXORD_X_X_XM128;
        tier0_put(writer, (X86Instruction){ .form = zero, .reg = scratch, .vvvv = scratch, .rm = scratch });
        tier0_put(writer, tier0_vector_slot(X86_FORM_VMOVDQU64_ZM512_Z, frame, depth, scratch));
    }
    else if (kind == BUSTER_TYPED_CONST)
    {
        for (uint32_t w = 0; w < tier0_vector_words(function, value); w += 1)
        {
            const uint64_t word = function->vector_constants[8 * value + w];
            const bool fits = tier0_vector_word_fits(function, value, w);
            for (uint32_t half = 0; half < (fits ? 1u : 2u); half += 1)
            {
                X86Instruction record = tier0_vector_slot(fits ? X86_FORM_MOV_RM64_IMM32 : X86_FORM_MOV_RM32_IMM32, frame, depth, 0);
                record.displacement += (int32_t)(8 * w + 4 * half);
                record.immediate = (int32_t)(uint32_t)(word >> (32 * half));
                tier0_put(writer, record);
            }
        }
    }
    else if (kind == BUSTER_TYPED_DUP)
    {
        tier0_put(writer, tier0_vector_slot(X86_FORM_VMOVDQU64_Z_ZM512, frame, depth - 1, scratch));
        tier0_put(writer, tier0_vector_slot(X86_FORM_VMOVDQU64_ZM512_Z, frame, depth, scratch));
    }
    else if (kind == BUSTER_TYPED_LOAD)
    {
        tier0_put(writer, tier0_instruction(tier0_vector_load((uint32_t)value), scratch, tier0_integer_depths[depth - 1], BUSTER_X86_MEMORY_BASE, 0, 0));
        tier0_put(writer, tier0_vector_slot(X86_FORM_VMOVDQU64_ZM512_Z, frame, depth - 1, scratch));
    }
    else if (kind == BUSTER_TYPED_STORE || kind == BUSTER_TYPED_SET)
    {
        tier0_put(writer, tier0_vector_slot(X86_FORM_VMOVDQU64_Z_ZM512, frame, depth - 1, scratch));
        tier0_put(writer, tier0_instruction(tier0_vector_store((uint32_t)value), scratch, tier0_integer_depths[depth - 2], BUSTER_X86_MEMORY_BASE, 0, 0));
        if (kind == BUSTER_TYPED_STORE)
        {
            tier0_put(writer, tier0_vector_slot(X86_FORM_VMOVDQU64_ZM512_Z, frame, depth - 2, scratch));
        }
    }
    else
    {
        // LOCAL, STORE_LOCAL and SET_LOCAL: all of the object's bytes (tier0_vector_object's).
        const Tier0Home home = homes[value];
        const uint32_t bytes = function->local_sizes[value];
        if (kind == BUSTER_TYPED_LOCAL)
        {
            tier0_put(writer, tier0_instruction(tier0_vector_load(bytes), scratch, home.reg, home.mode, home.displacement, 0));
            tier0_put(writer, tier0_vector_slot(X86_FORM_VMOVDQU64_ZM512_Z, frame, depth, scratch));
        }
        else
        {
            tier0_put(writer, tier0_vector_slot(X86_FORM_VMOVDQU64_Z_ZM512, frame, depth - 1, scratch));
            tier0_put(writer, tier0_instruction(tier0_vector_store(bytes), scratch, home.reg, home.mode, home.displacement, 0));
        }
    }
}

// How many records tier0_emit_vector_value writes for entry i, without writing them (tier0_count_deferred's).
static uint32_t tier0_count_vector_value(const Tier0Function* function, const Tier0Entries* entries, uint32_t i)
{
    const uint32_t kind = entries->key_kinds[i];
    const uint64_t value = function->values[i];
    uint32_t count = kind == BUSTER_TYPED_STORE ? 3 : 2;
    if (tier0_vector_in_register(entries, i))
    {
        count = 1;
    }
    else if (kind == BUSTER_TYPED_CONST && !tier0_vector_zero(function, value))
    {
        count = 0;
        for (uint32_t w = 0; w < tier0_vector_words(function, value); w += 1)
        {
            count += tier0_vector_word_fits(function, value, w) ? 1 : 2;
        }
    }
    else if (!tier0_vector_evex(function))
    {
        const uint32_t bytes = tier0_vector_baseline_copy_bytes(function, kind, value);
        const uint32_t chunks = (bytes + function->vector_bytes - 1) / function->vector_bytes;
        count = kind == BUSTER_TYPED_CONST ? 1 + chunks : chunks * (kind == BUSTER_TYPED_STORE ? 3 : 2);
    }
    return count;
}

// A mask's entry's records (tier0_mask_entry's, but X86's), with d its integer depth and m its mask stack's depth before
// it (Tier0Entries.mask_depths), each mask in its register (k1 to k7) or past them in its slot, computed in its register
// or in k0 (tier0_mask_working):
//   - CONVERT to a mask: the integer at d − 1, extended first where it is narrower than the mask (tier0_mask_extension),
//     into mask m by the mask's kmov; from a mask: mask m − 1 into the register at d by its kmov, which zeroes it past the
//     mask, or past the registers its slot's 8 bytes by a mov;
//   - LOAD: the mask's bytes at the address in the register at d − 1 into mask m; STORE and SET: mask m − 1 into the
//     bytes at the address in the register at d − 1, STORE's kept where it is;
//   - LOCAL: its object's bytes into mask m; STORE_LOCAL and SET_LOCAL: mask m − 1 into them;
//   - DUP: mask m − 1 copied into mask m;
//   - AND, OR and XOR: masks m − 2 and m − 1 into m − 2, the second through k0 where it is in its slot, and with both in
//     their slots k1 too, saved into slot 0 and loaded back around them; NOT: mask m − 1 complemented in place.
static void tier0_emit_mask(const Tier0Function* function, const Tier0Entries* entries, const Tier0Frame* frame, const Tier0Home* homes, uint32_t i,
                            Tier0Writer* writer)
{
    const uint32_t kind = entries->key_kinds[i];
    const uint32_t depth = entries->depths[i];
    const uint32_t mask = entries->mask_depths[i];
    const uint64_t value = function->values[i];
    if (kind == BUSTER_TYPED_CONVERT && tier0_class_mask(entries->key_classes[i]))
    {
        const uint8_t reg = tier0_integer_depths[depth - 1];
        const uint32_t extension = tier0_mask_extension(entries->variants[i], value);
        const uint8_t working = tier0_mask_working(mask);
        if (extension != X86_FORM_NONE)
        {
            tier0_put(writer, tier0_instruction(extension, reg, reg, 0, 0, 0));
        }
        tier0_put(writer, tier0_instruction(tier0_mask_form(value, X86_FORM_KMOVB_K_R32, X86_FORM_KMOVW_K_R32, X86_FORM_KMOVD_K_R32, X86_FORM_KMOVQ_K_R64), working, reg,
                                            0, 0, 0));
        tier0_mask_give(writer, frame, mask, working);
    }
    else if (kind == BUSTER_TYPED_CONVERT)
    {
        const uint8_t reg = tier0_integer_depths[depth];
        if (tier0_mask_in_register(mask - 1))
        {
            tier0_put(writer, tier0_instruction(tier0_mask_form(value, X86_FORM_KMOVB_R32_K, X86_FORM_KMOVW_R32_K, X86_FORM_KMOVD_R32_K, X86_FORM_KMOVQ_R64_K), reg,
                                                tier0_mask_register(mask - 1), 0, 0, 0));
        }
        else
        {
            tier0_put(writer, tier0_mask_slot(X86_FORM_MOV_R64_RM64, frame, mask - 1, reg));
        }
    }
    else if (kind == BUSTER_TYPED_LOAD || kind == BUSTER_TYPED_LOCAL)
    {
        const uint32_t bytes = kind == BUSTER_TYPED_LOAD ? (uint32_t)value : function->local_sizes[value];
        const uint8_t working = tier0_mask_working(mask);
        const uint32_t form = tier0_mask_form(bytes, X86_FORM_KMOVB_K_M8, X86_FORM_KMOVW_K_M16, X86_FORM_KMOVD_K_M32, X86_FORM_KMOVQ_K_M64);
        const Tier0Home home = kind == BUSTER_TYPED_LOCAL ? homes[value] : (Tier0Home){ 0, tier0_integer_depths[depth - 1], BUSTER_X86_MEMORY_BASE, 0, 0 };
        tier0_put(writer, tier0_instruction(form, working, home.reg, home.mode, home.displacement, 0));
        tier0_mask_give(writer, frame, mask, working);
    }
    else if (kind == BUSTER_TYPED_STORE || kind == BUSTER_TYPED_SET || kind == BUSTER_TYPED_STORE_LOCAL || kind == BUSTER_TYPED_SET_LOCAL)
    {
        const bool local = kind == BUSTER_TYPED_STORE_LOCAL || kind == BUSTER_TYPED_SET_LOCAL;
        const uint32_t bytes = local ? function->local_sizes[value] : (uint32_t)value;
        const uint8_t working = tier0_mask_working(mask - 1);
        const uint32_t form = tier0_mask_form(bytes, X86_FORM_KMOVB_M8_K, X86_FORM_KMOVW_M16_K, X86_FORM_KMOVD_M32_K, X86_FORM_KMOVQ_M64_K);
        const Tier0Home home = local ? homes[value] : (Tier0Home){ 0, tier0_integer_depths[depth - 1], BUSTER_X86_MEMORY_BASE, 0, 0 };
        tier0_mask_take(writer, frame, mask - 1, working);
        tier0_put(writer, tier0_instruction(form, working, home.reg, home.mode, home.displacement, 0));
    }
    else if (kind == BUSTER_TYPED_DUP)
    {
        // Through the copy's register where it has one, the source's where only it does, k0 between two slots.
        const uint8_t working = tier0_mask_in_register(mask) ? tier0_mask_register(mask) : tier0_mask_working(mask - 1);
        tier0_mask_take(writer, frame, mask - 1, working);
        tier0_mask_give(writer, frame, mask, working);
    }
    else if (kind == BUSTER_TYPED_NOT)
    {
        const uint8_t working = tier0_mask_working(mask - 1);
        tier0_mask_take(writer, frame, mask - 1, working);
        tier0_put(writer, tier0_instruction(tier0_mask_form(value, X86_FORM_KNOTB_K_K, X86_FORM_KNOTW_K_K, X86_FORM_KNOTD_K_K, X86_FORM_KNOTQ_K_K), working, working, 0, 0, 0));
        tier0_mask_give(writer, frame, mask - 1, working);
    }
    else
    {
        // AND, OR and XOR of masks m − 2 and m − 1.
        const uint32_t form = kind == BUSTER_TYPED_AND  ? tier0_mask_form(value, X86_FORM_KANDB_K_K_K, X86_FORM_KANDW_K_K_K, X86_FORM_KANDD_K_K_K, X86_FORM_KANDQ_K_K_K)
                              : kind == BUSTER_TYPED_OR ? tier0_mask_form(value, X86_FORM_KORB_K_K_K, X86_FORM_KORW_K_K_K, X86_FORM_KORD_K_K_K, X86_FORM_KORQ_K_K_K)
                                                        : tier0_mask_form(value, X86_FORM_KXORB_K_K_K, X86_FORM_KXORW_K_K_K, X86_FORM_KXORD_K_K_K, X86_FORM_KXORQ_K_K_K);
        const bool both = !tier0_mask_in_register(mask - 2);
        const uint8_t first = tier0_mask_working(mask - 2);
        const uint8_t second = both ? tier0_mask_register(0) : tier0_mask_in_register(mask - 1) ? tier0_mask_register(mask - 1) : BUSTER_TIER0_MASK_SCRATCH;
        if (both)
        {
            tier0_put(writer, tier0_mask_slot(X86_FORM_KMOVQ_M64_K, frame, 0, second));
        }
        tier0_mask_take(writer, frame, mask - 1, second);
        tier0_mask_take(writer, frame, mask - 2, first);
        X86Instruction record = tier0_instruction(form, first, second, 0, 0, 0);
        record.vvvv = first;
        tier0_put(writer, record);
        tier0_mask_give(writer, frame, mask - 2, first);
        if (both)
        {
            tier0_put(writer, tier0_mask_slot(X86_FORM_KMOVQ_K_M64, frame, 0, second));
        }
    }
}

// How many records tier0_emit_mask writes for entry i, without writing them (tier0_count_deferred's).
static uint32_t tier0_count_mask(const Tier0Function* function, const Tier0Entries* entries, uint32_t i)
{
    const uint32_t kind = entries->key_kinds[i];
    const uint32_t mask = entries->mask_depths[i];
    const uint64_t value = function->values[i];
    uint32_t count = 0;
    if (kind == BUSTER_TYPED_CONVERT && tier0_class_mask(entries->key_classes[i]))
    {
        count = (tier0_mask_extension(entries->variants[i], value) != X86_FORM_NONE ? 1u : 0u) + 1 + tier0_count_mask_move(mask, tier0_mask_working(mask));
    }
    else if (kind == BUSTER_TYPED_CONVERT)
    {
        count = 1;
    }
    else if (kind == BUSTER_TYPED_LOAD || kind == BUSTER_TYPED_LOCAL)
    {
        count = 1 + tier0_count_mask_move(mask, tier0_mask_working(mask));
    }
    else if (kind == BUSTER_TYPED_STORE || kind == BUSTER_TYPED_SET || kind == BUSTER_TYPED_STORE_LOCAL || kind == BUSTER_TYPED_SET_LOCAL)
    {
        count = tier0_count_mask_move(mask - 1, tier0_mask_working(mask - 1)) + 1;
    }
    else if (kind == BUSTER_TYPED_DUP)
    {
        const uint8_t working = tier0_mask_in_register(mask) ? tier0_mask_register(mask) : tier0_mask_working(mask - 1);
        count = tier0_count_mask_move(mask - 1, working) + tier0_count_mask_move(mask, working);
    }
    else if (kind == BUSTER_TYPED_NOT)
    {
        const uint8_t working = tier0_mask_working(mask - 1);
        count = 2 * tier0_count_mask_move(mask - 1, working) + 1;
    }
    else
    {
        const bool both = !tier0_mask_in_register(mask - 2);
        const uint8_t first = tier0_mask_working(mask - 2);
        const uint8_t second = both ? tier0_mask_register(0) : tier0_mask_in_register(mask - 1) ? tier0_mask_register(mask - 1) : BUSTER_TIER0_MASK_SCRATCH;
        count = (both ? 2u : 0u) + tier0_count_mask_move(mask - 1, second) + 2 * tier0_count_mask_move(mask - 2, first) + 1;
    }
    return count;
}

static Tier0Placement tier0_operation_placement(const Tier0Operation* operation, int32_t depth, int32_t floating)
{
    Tier0Placement placement;
    memset(&placement, 0, sizeof(placement));
    uint32_t integers = 0;
    uint32_t floatings = 0;
    for (uint32_t j = 0; j < operation->operand_count; j += 1)
    {
        const uint32_t stack = tier0_stack(operation->operand_classes[j]);
        integers += stack == 1 ? 1 : 0;
        floatings += stack == 2 ? 1 : 0;
    }
    const int32_t integer_first = depth - (int32_t)integers;
    const int32_t floating_first = floating - (int32_t)floatings;
    uint32_t integer = 0;
    uint32_t floating_index = 0;
    for (uint32_t j = 0; j < operation->operand_count; j += 1)
    {
        const uint32_t class = operation->operand_classes[j];
        const int32_t at = tier0_stack(class) == 2 ? floating_first + (int32_t)floating_index : integer_first + (int32_t)integer;
        const bool in_table = at >= 0 && at < BUSTER_TIER0_INTEGER_DEPTHS;
        placement.operands[j] = (uint8_t)(tier0_stack(class) == 2 || tier0_class_vector(class) ? at : in_table ? tier0_integer_depths[at] : X86_REGISTER_RAX);
        integer += tier0_stack(class) == 1 ? 1 : 0;
        floating_index += tier0_stack(class) == 2 ? 1 : 0;
    }
    const uint32_t result = operation->result_class;
    const bool integer_result = tier0_class_integer(result);
    const bool floating_result = tier0_stack(result) == 2;
    placement.result_depth = floating_result ? floating_first : integer_first;
    placement.integer_result = integer_first >= 0 && integer_first < BUSTER_TIER0_INTEGER_DEPTHS ? tier0_integer_depths[integer_first] : X86_REGISTER_RAX;
    placement.floating_result = (uint8_t)floating_first;
    placement.scratch_depth = depth + (integer_result && integers == 0 ? 1 : 0);
    for (uint32_t k = 0; k < BUSTER_TIER0_SCRATCH; k += 1)
    {
        const int32_t at = placement.scratch_depth + (int32_t)k;
        placement.scratch[k] = at < BUSTER_TIER0_INTEGER_DEPTHS ? tier0_integer_depths[at] : X86_REGISTER_RAX;
    }
    placement.vector = (uint8_t)(floating + (floating_result && floatings == 0 ? 1 : 0));
    return placement;
}

// What a row's records reach (tier0_operation_reach), with the loads and the store tier0_emit_operation writes around
// them: one past the highest VECTOR register any form names, a VECTOR operand j's load writes (VECTOR(j)) or a VECTOR
// result's store reads (VECTOR(0)), and one past the highest a VEX form names (an /is4 operand's among them), and one
// past the highest scratch register; 0 for none. A row of no records writes its operands' registers too (#556's review:
// a floating home in one of them was lost).
typedef struct Tier0Reach Tier0Reach;
struct Tier0Reach
{
    uint32_t vectors;
    uint32_t vex_vectors;
    uint32_t scratch;
};

static Tier0Reach tier0_operation_reach(const Tier0Operation* operation)
{
    Tier0Reach reach = { 0, 0, 0 };
    for (uint32_t r = 0; r < operation->record_count; r += 1)
    {
        X86Instruction record = operation->records[r];
        const Tier0Fields fields = tier0_operation_fields(&record);
        // A VEX form's vector registers are below 16, and so are a legacy one's (SHA's, SSE4A's).
        const bool vex = x86_form_description(record.form)->family != BUSTER_X86_FAMILY_EVEX;
        for (uint32_t k = 0; k < fields.count; k += 1)
        {
            const uint8_t role = *fields.bytes[k];
            const bool vector = tier0_vector_register_class(fields.classes[k]) && role < BUSTER_TIER0_ROLE_FLOATING(0);
            const bool scratch = tier0_general_register_class(fields.classes[k]) && role >= BUSTER_TIER0_ROLE_SCRATCH(0);
            const uint32_t past = (uint32_t)(role & 15) + 1;
            reach.vectors = vector && past > reach.vectors ? past : reach.vectors;
            reach.vex_vectors = vector && vex && past > reach.vex_vectors ? past : reach.vex_vectors;
            reach.scratch = scratch && (uint32_t)(role & 3) + 1 > reach.scratch ? (uint32_t)(role & 3) + 1 : reach.scratch;
        }
        if (fields.is4)
        {
            const uint32_t past = ((uint32_t)record.immediate >> 4 & 15) + 1;
            reach.vectors = past > reach.vectors ? past : reach.vectors;
            reach.vex_vectors = vex && past > reach.vex_vectors ? past : reach.vex_vectors;
        }
    }
    for (uint32_t j = 0; j < operation->operand_count; j += 1)
    {
        reach.vectors = tier0_class_vector(operation->operand_classes[j]) && j + 1 > reach.vectors ? j + 1 : reach.vectors;
    }
    reach.vectors = tier0_class_vector(operation->result_class) && reach.vectors == 0 ? 1 : reach.vectors;
    return reach;
}

// Where a row's masks are (tier0_operation_mask_plan), from the mask stack's depth before it, m: its n mask operands at
// depths m − n to m − 1, its mask result at m − n (m with no mask operand), and its mask scratch registers from m on
// (from m + 1 where a result without operands takes m's). Where all of those are k1 to k7 (`fits`), each is its depth's
// register; past them, the row borrows the mask stack's first `borrowed` registers, its operands from k1 on, its result
// k1 and its scratch past both, whose masks it saves into their slots first and loads back last (tier0_emit_operation).
typedef struct Tier0MaskPlan Tier0MaskPlan;
struct Tier0MaskPlan
{
    Tier0Masks masks;
    uint32_t depth;
    uint32_t base;
    uint32_t scratch_depth;
    uint32_t borrowed;
    bool fits;
};

static Tier0MaskPlan tier0_operation_mask_plan(const Tier0Operation* operation, uint32_t depth)
{
    Tier0MaskPlan plan;
    memset(&plan, 0, sizeof(plan));
    plan.masks = tier0_operation_masks(operation);
    plan.depth = depth;
    plan.base = depth - plan.masks.operands;
    plan.scratch_depth = depth + (plan.masks.result && plan.masks.operands == 0 ? 1 : 0);
    int32_t highest = plan.masks.operands != 0 ? (int32_t)depth - 1 : -1;
    highest = plan.masks.result && (int32_t)plan.base > highest ? (int32_t)plan.base : highest;
    highest = plan.masks.scratch != 0 && (int32_t)(plan.scratch_depth + plan.masks.scratch - 1) > highest ? (int32_t)(plan.scratch_depth + plan.masks.scratch - 1) : highest;
    plan.fits = highest < BUSTER_TIER0_MASK_DEPTHS;
    const uint32_t width = plan.masks.operands > (plan.masks.result ? 1u : 0u) ? plan.masks.operands : (plan.masks.result ? 1u : 0u);
    plan.borrowed = plan.fits ? 0 : width + plan.masks.scratch;
    return plan;
}

// The opmask registers of `plan` into `placement`'s mask roles (tier0_operation_place's).
static void tier0_operation_mask_place(const Tier0Operation* operation, const Tier0MaskPlan* plan, Tier0Placement* placement)
{
    uint32_t index = 0;
    for (uint32_t j = 0; j < operation->operand_count; j += 1)
    {
        if (tier0_class_mask(operation->operand_classes[j]))
        {
            placement->masks[j] = plan->fits ? tier0_mask_register(plan->base + index) : (uint8_t)(1 + index);
            index += 1;
        }
    }
    const uint32_t width = plan->masks.operands > (plan->masks.result ? 1u : 0u) ? plan->masks.operands : (plan->masks.result ? 1u : 0u);
    placement->mask_result = plan->fits ? tier0_mask_register(plan->base) : 1;
    for (uint32_t k = 0; k < BUSTER_TIER0_SCRATCH; k += 1)
    {
        const uint32_t reg = plan->fits ? tier0_mask_register(plan->scratch_depth + k) : 1 + width + k;
        placement->mask_scratch[k] = (uint8_t)(reg < 8 ? reg : 0);
    }
}

// The masks a row's records would overwrite, saved into their slots before it (`before`) or loaded back after it: a row
// that names opmask registers by number, the masks those hold; a row past the registers (a plan that doesn't fit), the
// masks its borrowed registers hold, with its mask operands moved into them before, its result moved into its place
// after. Nothing for a row that fits.
static void tier0_emit_operation_masks(const Tier0Operation* operation, const Tier0Frame* frame, const Tier0MaskPlan* plan, bool before, Tier0Writer* writer)
{
    const uint32_t live = plan->depth < BUSTER_TIER0_MASK_DEPTHS ? plan->depth : BUSTER_TIER0_MASK_DEPTHS;
    if (plan->masks.named != 0)
    {
        for (uint32_t d = 0; d < live; d += 1)
        {
            if ((plan->masks.named >> tier0_mask_register(d) & 1) != 0)
            {
                tier0_put(writer, tier0_mask_slot(before ? X86_FORM_KMOVQ_M64_K : X86_FORM_KMOVQ_K_M64, frame, d, tier0_mask_register(d)));
            }
        }
    }
    else if (!plan->fits && before)
    {
        for (uint32_t d = 0; d < plan->borrowed && d < live; d += 1)
        {
            tier0_put(writer, tier0_mask_slot(X86_FORM_KMOVQ_M64_K, frame, d, tier0_mask_register(d)));
        }
        uint32_t index = 0;
        for (uint32_t j = 0; j < operation->operand_count; j += 1)
        {
            if (tier0_class_mask(operation->operand_classes[j]))
            {
                tier0_mask_take(writer, frame, plan->base + index, (uint8_t)(1 + index));
                index += 1;
            }
        }
    }
    else if (!plan->fits)
    {
        const uint32_t after = plan->base + (plan->masks.result ? 1 : 0);
        if (plan->masks.result && plan->base < plan->borrowed)
        {
            tier0_put(writer, tier0_mask_slot(X86_FORM_KMOVQ_M64_K, frame, plan->base, 1));
        }
        else if (plan->masks.result)
        {
            tier0_mask_give(writer, frame, plan->base, 1);
        }
        for (uint32_t d = 0; d < plan->borrowed && d < after && d < BUSTER_TIER0_MASK_DEPTHS; d += 1)
        {
            tier0_put(writer, tier0_mask_slot(X86_FORM_KMOVQ_K_M64, frame, d, tier0_mask_register(d)));
        }
    }
}

// How many records tier0_emit_operation_masks writes.
static uint32_t tier0_count_operation_masks(const Tier0Operation* operation, const Tier0MaskPlan* plan, bool before)
{
    const uint32_t live = plan->depth < BUSTER_TIER0_MASK_DEPTHS ? plan->depth : BUSTER_TIER0_MASK_DEPTHS;
    uint32_t count = 0;
    if (plan->masks.named != 0)
    {
        for (uint32_t d = 0; d < live; d += 1)
        {
            count += (plan->masks.named >> tier0_mask_register(d) & 1) != 0 ? 1 : 0;
        }
    }
    else if (!plan->fits && before)
    {
        count += plan->borrowed < live ? plan->borrowed : live;
        uint32_t index = 0;
        for (uint32_t j = 0; j < operation->operand_count; j += 1)
        {
            if (tier0_class_mask(operation->operand_classes[j]))
            {
                count += tier0_count_mask_move(plan->base + index, (uint8_t)(1 + index));
                index += 1;
            }
        }
    }
    else if (!plan->fits)
    {
        const uint32_t after = plan->base + (plan->masks.result ? 1 : 0);
        count += plan->masks.result && plan->base < plan->borrowed ? 1 : plan->masks.result ? tier0_count_mask_move(plan->base, 1) : 0;
        for (uint32_t d = 0; d < plan->borrowed && d < after && d < BUSTER_TIER0_MASK_DEPTHS; d += 1)
        {
            count += 1;
        }
    }
    return count;
}

// An X86 entry's records (tier0_vector_entry's): each VECTOR operand j's slot loaded into VECTOR(j) at its width, which
// zeroes the register past the operand's bytes, so that a form that reads it wider reads zeros rather than the slot's
// unspecified bytes past the value (#556's review); the row's records with their roles placed
// (tier0_operation_placement, and its masks' by tier0_operation_mask_plan in a function with masks, around which
// tier0_emit_operation_masks saves and loads back the masks the records would overwrite); and a VECTOR result stored
// whole from VECTOR(0) into its slot. For a register-resident piece the adjacent LOAD and SET supply both moves.
static void tier0_emit_operation(const Tier0Function* function, const Tier0Entries* entries, const Tier0Frame* frame, uint32_t i, Tier0Writer* writer)
{
    const bool in_register = tier0_vector_in_register(entries, i);
    const Tier0Operation* operation = &function->operations[function->values[i]];
    Tier0Placement placement = tier0_operation_placement(operation, entries->depths[i], entries->floating_depths[i]);
    Tier0MaskPlan plan;
    memset(&plan, 0, sizeof(plan));
    plan.fits = true;
    if (entries->mask_depths != 0)
    {
        plan = tier0_operation_mask_plan(operation, entries->mask_depths[i]);
        tier0_operation_mask_place(operation, &plan, &placement);
        tier0_emit_operation_masks(operation, frame, &plan, true, writer);
    }
    if (!in_register)
    {
        for (uint32_t j = 0; j < operation->operand_count; j += 1)
        {
            if (tier0_class_vector(operation->operand_classes[j]))
            {
                tier0_put(writer, tier0_vector_slot(tier0_vector_target_load(function, operation->operand_bytes[j]), frame, placement.operands[j], (uint8_t)(placement.vector + j)));
            }
        }
    }
    for (uint32_t r = 0; r < operation->record_count; r += 1)
    {
        tier0_put(writer, tier0_operation_place(operation->records[r], &placement));
    }
    if (!in_register && tier0_class_vector(operation->result_class))
    {
        tier0_put(writer, tier0_vector_slot(tier0_vector_target_store(function, tier0_vector_evex(function) ? 64 : operation->result_bytes), frame, (uint32_t)placement.result_depth, placement.vector));
    }
    if (entries->mask_depths != 0)
    {
        tier0_emit_operation_masks(operation, frame, &plan, false, writer);
    }
}

// How many records tier0_emit_operation writes for entry i (tier0_count_deferred's).
static uint32_t tier0_count_operation(const Tier0Function* function, const Tier0Entries* entries, uint32_t i)
{
    const bool in_register = tier0_vector_in_register(entries, i);
    const Tier0Operation* operation = &function->operations[function->values[i]];
    uint32_t count = operation->record_count;
    if (!in_register)
    {
        count += tier0_class_vector(operation->result_class) ? 1 : 0;
        for (uint32_t j = 0; j < operation->operand_count; j += 1)
        {
            count += tier0_class_vector(operation->operand_classes[j]) ? 1 : 0;
        }
    }
    if (entries->mask_depths != 0)
    {
        const Tier0MaskPlan plan = tier0_operation_mask_plan(operation, entries->mask_depths[i]);
        count += tier0_count_operation_masks(operation, &plan, true) + tier0_count_operation_masks(operation, &plan, false);
    }
    return count;
}

// The records of a vector's entry (tier0_vector_entry's).
static void tier0_emit_vector_entry(const Tier0Function* function, const Tier0Entries* entries, const Tier0Frame* frame, const Tier0Home* homes, uint32_t i,
                                    Tier0Writer* writer)
{
    if (entries->key_kinds[i] == BUSTER_TYPED_X86)
    {
        tier0_emit_operation(function, entries, frame, i, writer);
    }
    else if (tier0_mask_entry(entries, i))
    {
        tier0_emit_mask(function, entries, frame, homes, i, writer);
    }
    else
    {
        tier0_emit_vector_value(function, entries, frame, homes, i, writer);
    }
}

static uint32_t tier0_count_vector_entry(const Tier0Function* function, const Tier0Entries* entries, uint32_t i)
{
    return entries->key_kinds[i] == BUSTER_TYPED_X86 ? tier0_count_operation(function, entries, i)
           : tier0_mask_entry(entries, i)            ? tier0_count_mask(function, entries, i)
                                                     : tier0_count_vector_value(function, entries, i);
}

// What a vector's entry (tier0_vector_entry's) writes besides its slots, both selections', as the stacks' tops: an X86
// entry's integer result's register and its scratch registers, and its floating result's and the VECTOR registers that are
// the floating stack's (below 16); a VEX form's past 16, or any form's past 32, take the floating stack's top past its
// table, so that selection refuses the function (TIER0_ERROR_DEPTH). And into `slot_top` the slot it writes at its own
// depth: a leaf's (CONST, DUP, LOCAL) and an X86 entry's VECTOR result's without operands on the integer stack. Every
// other slot it writes is one at a depth an operand's register had first, as the memory classes' are (tier0_memory_tops).
static void tier0_vector_tops(const Tier0Function* function, const Tier0Entries* entries, uint32_t i, int32_t* integer_top, int32_t* floating_top, int32_t* slot_top)
{
    const uint32_t kind = entries->key_kinds[i];
    const int32_t depth = entries->depths[i];
    int32_t integer = -1;
    int32_t floating = -1;
    int32_t slot = kind == BUSTER_TYPED_CONST || kind == BUSTER_TYPED_DUP || kind == BUSTER_TYPED_LOCAL ? depth : -1;
    if (kind != BUSTER_TYPED_X86 && tier0_mask_entry(entries, i))
    {
        // A mask's entry (#179) writes no vector slot, and of the integer stack only a conversion from a mask's result.
        slot = -1;
        integer = kind == BUSTER_TYPED_CONVERT && !tier0_class_mask(entries->key_classes[i]) ? depth : -1;
    }
    else if (kind == BUSTER_TYPED_X86)
    {
        const Tier0Operation* operation = &function->operations[function->values[i]];
        const Tier0Placement placement = tier0_operation_placement(operation, depth, entries->floating_depths[i]);
        const Tier0Reach reach = tier0_operation_reach(operation);
        const uint32_t result = operation->result_class;
        integer = tier0_class_integer(result) ? placement.result_depth : -1;
        integer = reach.scratch != 0 && placement.scratch_depth + (int32_t)reach.scratch - 1 > integer ? placement.scratch_depth + (int32_t)reach.scratch - 1 : integer;
        floating = tier0_stack(result) == 2 ? placement.result_depth : -1;
        const int32_t vectors = reach.vectors != 0 ? placement.vector + (int32_t)reach.vectors - 1 : -1;
        const bool fits = placement.vector + reach.vex_vectors <= BUSTER_TIER0_FLOATING_DEPTHS &&
                          placement.vector + reach.vectors <= (tier0_vector_evex(function) ? 32u : BUSTER_TIER0_FLOATING_DEPTHS);
        floating = !fits ? BUSTER_TIER0_FLOATING_DEPTHS : vectors > floating ? (vectors < BUSTER_TIER0_FLOATING_DEPTHS ? vectors : BUSTER_TIER0_FLOATING_DEPTHS - 1) : floating;
        slot = tier0_class_vector(result) && placement.result_depth == depth ? depth : -1;
    }
    else if (!tier0_vector_evex(function) && (kind != BUSTER_TYPED_CONST || tier0_vector_zero(function, function->values[i])))
    {
        // The first free floating register, not xmm16: selection reserves it against floating homes and the deep
        // path windows/spills a full floating stack before emission, just as it does for a row's VECTOR registers.
        floating = entries->floating_depths[i];
    }
    *integer_top = integer > *integer_top ? integer : *integer_top;
    *floating_top = floating > *floating_top ? floating : *floating_top;
    *slot_top = slot > *slot_top ? slot : *slot_top;
}

// Whether a conversion between U64 and F32 or F64, at the stacks' depths before it (`depth` and `floating`), takes the
// register form of tier0_emit_u64_convert: where its scratch registers exist, the integer stack's at `depth` to F32 or
// F64 (its operand's is at depth − 1), and to U64 the integer stack's at depth + 1 (its result's is at depth) and the
// floating stack's at `floating` (its operand's is at floating − 1). The integer table has `depth_count` depths
// (tier0_integer_depth_count's: 15, 14 with a frame pointer, 13 in a realigned frame that moves rsp). Elsewhere the red
// zone form takes its place, which needs no register but its operand's and its result's, so that every depth that has
// room for the conversion's value takes it (#429's review).
static bool tier0_u64_convert_registers(bool to_u64, uint32_t depth, uint32_t floating, int32_t depth_count)
{
    const uint32_t integer = to_u64 ? depth + 1 : depth;
    return integer < (uint32_t)depth_count && (!to_u64 || floating < BUSTER_TIER0_FLOATING_DEPTHS);
}

// A conversion's registers in a selection's tops (both selections'): its result's, the integer stack's at its depth to
// U64 and the floating stack's free one to F32 or F64, into `tops`; and the register form's scratch registers into
// `scratch`, by whether the function's entries move rsp ([1]) or not ([0]), which a selection knows only once it has
// seen every entry, in a frame `realigned` or not (known before).
static void tier0_select_u64_convert(bool to_u64, int32_t depth, int32_t floating, bool realigned, Tier0Tops* tops, Tier0Tops* scratch)
{
    tops->integer = to_u64 && depth > tops->integer ? depth : tops->integer;
    tops->floating = !to_u64 && floating > tops->floating ? floating : tops->floating;
    for (uint32_t moves = 0; moves < 2; moves += 1)
    {
        const bool registers = tier0_u64_convert_registers(to_u64, (uint32_t)depth, (uint32_t)floating, tier0_integer_depth_count(realigned, moves != 0));
        const int32_t integer = to_u64 ? depth + 1 : depth;
        scratch[moves].integer = registers && integer > scratch[moves].integer ? integer : scratch[moves].integer;
        scratch[moves].floating = registers && to_u64 && floating > scratch[moves].floating ? floating : scratch[moves].floating;
    }
}

// A conversion between U64 and F32 or F64, which SSE has no instruction for before AVX-512: deferred, with no branch, in
// one of two forms of as many records, so that measuring needn't know which (tier0_u64_convert_registers chooses).
// The register form uses the operand's and the result's registers and the stacks' first free ones, and no memory:
//   - To F32 or F64 from U64, x in the register at d − 1, the result in the floating stack's free register: a signed
//     conversion of x where its top bit is clear, and otherwise of x halved with its lowest bit kept, (x >> 1) | (x & 1),
//     which rounds as x does (made in the register at d, then cmovns chooses), then the result's exponent raised by x's
//     top bit (added at the exponent's lowest bit, 52 or 23, through the register at d): the result doubled, exactly,
//     where it was halved, as clang's code does with a branch. The result's register is zeroed first, which breaks
//     cvtsi2sd's dependence on the value it held.
//   - To U64 from F32 or F64, the value in the floating stack's top register, the result in the register at d: one signed
//     truncation, of the value less a bias, 2^63 where the value is at least that and 0 below it (cmovae from the compare
//     with 2^63, which the register at d + 1 and the floating stack's free register hold), then the top bit set back from
//     the compare's result, which setae keeps in the register at d + 1 (a shift by 63 keeps its lowest bit alone, so
//     the rest of the register needn't be cleared). The subtraction is exact (Sterbenz's lemma from 2^63, and of 0 below
//     it) and the truncation's operand is below 2^63, so a value in U64's range raises no invalid exception, and an
//     inexact one only where it has a fraction, as C's conversion does (#429's review): truncating both ways and choosing
//     raised them for nothing. A value out of U64's range (C leaves it undefined) gives the signed truncation's result,
//     its top bit flipped.
// Both forms zero the result's register before the conversion, which breaks its dependence on the value the register
// held (#3308). The red zone form keeps to the operand's and the result's registers, its scratch values in red zone temporaries 0 to 2
// instead: from U64, x's copy in temporary 0 and the result's bits in temporary 1; to U64, 2^63 in temporary 0, setae's
// byte in temporary 1 (shifted into the top bit in place) and the bias in temporary 2. It is as exact, and raises the
// same exceptions, but its loads wait for the stores before them: as the only form, it took a conversion-heavy loop to
// twice clang -O0's time on the 9700X, so it takes only the depths the register form has no room at.
// The operand's register is the conversion's to overwrite: it consumes the value.
#define BUSTER_TIER0_FROM_U64_RECORDS 14
#define BUSTER_TIER0_TO_U64_RECORDS 11
// `registers` is the form, which tier0_emit_u64_convert gives as tier0_u64_convert_registers chooses it at the entry's
// depths, and a deep entry's emission (tier0_emit_deep_deferred) at its depths before its window's.
static void tier0_emit_u64_convert_form(const Tier0Entries* entries, bool registers, uint32_t i, Tier0Writer* writer)
{
    const uint32_t class = entries->key_classes[i];
    const uint32_t depth = entries->depths[i];
    const uint32_t floating = entries->floating_depths[i];
    const uint8_t direct = BUSTER_X86_REGISTER_DIRECT;
    const bool to_u64 = !tier0_class_floating(class);
    if (!to_u64 && registers)
    {
        const bool single = class == BUSTER_TYPED_CLASS_F32;
        const uint8_t x = tier0_integer_depths[depth - 1];
        const uint8_t halved = tier0_integer_depths[depth];
        const uint8_t result = (uint8_t)floating;
        tier0_put(writer, tier0_instruction(X86_FORM_MOV_R64_RM64, halved, x, direct, 0, 0));
        tier0_put(writer, tier0_instruction(X86_FORM_AND_RM32_IMM8, 0, halved, direct, 0, 1));
        tier0_put(writer, tier0_instruction(X86_FORM_ADD_R32_RM32, halved, halved, direct, 0, 0));
        tier0_put(writer, tier0_instruction(X86_FORM_OR_R64_RM64, halved, x, direct, 0, 0));
        tier0_put(writer, tier0_instruction(X86_FORM_SHR_RM64_IMM8, 0, halved, direct, 0, 1));
        tier0_put(writer, tier0_instruction(X86_FORM_TEST_RM64_R64, x, x, direct, 0, 0));
        tier0_put(writer, tier0_instruction(X86_FORM_CMOVNS_R64_RM64, halved, x, direct, 0, 0));
        tier0_put(writer, tier0_instruction(X86_FORM_XORPS_X_XM128, result, result, direct, 0, 0));
        tier0_put(writer, tier0_instruction(single ? X86_FORM_CVTSI2SS_X_RM64 : X86_FORM_CVTSI2SD_X_RM64, result, halved, direct, 0, 0));
        tier0_put(writer, tier0_instruction(X86_FORM_SHR_RM64_IMM8, 0, x, direct, 0, 63));
        tier0_put(writer, tier0_instruction(X86_FORM_SHL_RM64_IMM8, 0, x, direct, 0, single ? 23 : 52));
        tier0_put(writer, tier0_instruction(single ? X86_FORM_MOVD_RM32_X : X86_FORM_MOVQ_RM64_X, result, halved, direct, 0, 0));
        tier0_put(writer, tier0_instruction(single ? X86_FORM_ADD_R32_RM32 : X86_FORM_ADD_R64_RM64, halved, x, direct, 0, 0));
        tier0_put(writer, tier0_instruction(single ? X86_FORM_MOVD_X_RM32 : X86_FORM_MOVQ_X_RM64, result, halved, direct, 0, 0));
    }
    else if (!to_u64)
    {
        // x halved in its own register (x's copy in temporary 0), and the exponent raised in the result's bits in
        // temporary 1. x's sign needs no test of its own: a shift by 1 sets OF to its operand's top bit, x's (the or kept
        // it), and SF to 0, so ge (SF = OF) is x's sign clear; which leaves the record for the result's zero (#3308).
        const bool single = class == BUSTER_TYPED_CLASS_F32;
        const uint8_t x = tier0_integer_depths[depth - 1];
        const uint8_t result = (uint8_t)floating;
        tier0_put(writer, tier0_red_zone(writer, X86_FORM_MOV_RM64_R64, x, 0));
        tier0_put(writer, tier0_instruction(X86_FORM_AND_RM32_IMM8, 0, x, direct, 0, 1));
        tier0_put(writer, tier0_instruction(X86_FORM_ADD_R32_RM32, x, x, direct, 0, 0));
        tier0_put(writer, tier0_red_zone(writer, X86_FORM_OR_R64_RM64, x, 0));
        tier0_put(writer, tier0_instruction(X86_FORM_SHR_RM64_IMM8, 0, x, direct, 0, 1));
        tier0_put(writer, tier0_red_zone(writer, X86_FORM_CMOVGE_R64_RM64, x, 0));
        tier0_put(writer, tier0_instruction(X86_FORM_XORPS_X_XM128, result, result, direct, 0, 0));
        tier0_put(writer, tier0_instruction(single ? X86_FORM_CVTSI2SS_X_RM64 : X86_FORM_CVTSI2SD_X_RM64, result, x, direct, 0, 0));
        tier0_put(writer, tier0_red_zone(writer, X86_FORM_MOV_R64_RM64, x, 0));
        tier0_put(writer, tier0_instruction(X86_FORM_SHR_RM64_IMM8, 0, x, direct, 0, 63));
        tier0_put(writer, tier0_instruction(X86_FORM_SHL_RM64_IMM8, 0, x, direct, 0, single ? 23 : 52));
        tier0_put(writer, tier0_red_zone(writer, single ? X86_FORM_MOVSS_XM32_X : X86_FORM_MOVSD_XM64_X, result, 1));
        tier0_put(writer, tier0_red_zone(writer, single ? X86_FORM_ADD_RM32_R32 : X86_FORM_ADD_RM64_R64, x, 1));
        tier0_put(writer, tier0_red_zone(writer, single ? X86_FORM_MOVSS_X_XM32 : X86_FORM_MOVSD_X_XM64, result, 1));
    }
    else if (registers)
    {
        const bool single = entries->variants[i] == BUSTER_TYPED_CLASS_F32;
        const uint8_t value = (uint8_t)(floating - 1);
        const uint8_t limit = (uint8_t)floating;
        const uint8_t result = tier0_integer_depths[depth];
        const uint8_t bit = tier0_integer_depths[depth + 1];
        // 2^63, as a float (0x5f000000) or a double (0x43e0000000000000: immediate | displacement << 32).
        tier0_put(writer, single ? tier0_instruction(X86_FORM_MOV_R32_IMM32, 0, bit, 0, 0, 0x5f000000) : tier0_instruction(X86_FORM_MOV_R64_IMM64, 0, bit, 0, 0x43e00000, 0));
        tier0_put(writer, tier0_instruction(single ? X86_FORM_MOVD_X_RM32 : X86_FORM_MOVQ_X_RM64, limit, bit, direct, 0, 0));
        tier0_put(writer, tier0_instruction(single ? X86_FORM_UCOMISS_X_XM32 : X86_FORM_UCOMISD_X_XM64, value, limit, direct, 0, 0));
        // The bias: 0 (a mov, which keeps the flags), or 2^63 where the value is at least that.
        tier0_put(writer, tier0_instruction(X86_FORM_MOV_R32_IMM32, 0, result, 0, 0, 0));
        tier0_put(writer, tier0_instruction(single ? X86_FORM_CMOVAE_R32_RM32 : X86_FORM_CMOVAE_R64_RM64, result, bit, direct, 0, 0));
        tier0_put(writer, tier0_instruction(X86_FORM_SETAE_RM8, 0, bit, direct, 0, 0));
        tier0_put(writer, tier0_instruction(single ? X86_FORM_MOVD_X_RM32 : X86_FORM_MOVQ_X_RM64, limit, result, direct, 0, 0));
        tier0_put(writer, tier0_instruction(single ? X86_FORM_SUBSS_X_XM32 : X86_FORM_SUBSD_X_XM64, value, limit, direct, 0, 0));
        tier0_put(writer, tier0_instruction(single ? X86_FORM_CVTTSS2SI_R64_XM32 : X86_FORM_CVTTSD2SI_R64_XM64, result, value, direct, 0, 0));
        // The top bit back: the compare's result shifted into place.
        tier0_put(writer, tier0_instruction(X86_FORM_SHL_RM64_IMM8, 0, bit, direct, 0, 63));
        tier0_put(writer, tier0_instruction(X86_FORM_XOR_R64_RM64, result, bit, direct, 0, 0));
    }
    else
    {
        const bool single = entries->variants[i] == BUSTER_TYPED_CLASS_F32;
        const uint8_t value = (uint8_t)(floating - 1);
        const uint8_t result = tier0_integer_depths[depth];
        // 2^63 in temporary 0, through the result's register, which holds nothing yet.
        tier0_put(writer, single ? tier0_instruction(X86_FORM_MOV_R32_IMM32, 0, result, 0, 0, 0x5f000000) : tier0_instruction(X86_FORM_MOV_R64_IMM64, 0, result, 0, 0x43e00000, 0));
        tier0_put(writer, tier0_red_zone(writer, single ? X86_FORM_MOV_RM32_R32 : X86_FORM_MOV_RM64_R64, result, 0));
        tier0_put(writer, tier0_red_zone(writer, single ? X86_FORM_UCOMISS_X_XM32 : X86_FORM_UCOMISD_X_XM64, value, 0));
        tier0_put(writer, tier0_red_zone(writer, X86_FORM_SETAE_RM8, 0, 1));
        tier0_put(writer, tier0_instruction(X86_FORM_MOV_R32_IMM32, 0, result, 0, 0, 0));
        tier0_put(writer, tier0_red_zone(writer, single ? X86_FORM_CMOVAE_R32_RM32 : X86_FORM_CMOVAE_R64_RM64, result, 0));
        tier0_put(writer, tier0_red_zone(writer, single ? X86_FORM_MOV_RM32_R32 : X86_FORM_MOV_RM64_R64, result, 2));
        tier0_put(writer, tier0_red_zone(writer, single ? X86_FORM_SUBSS_X_XM32 : X86_FORM_SUBSD_X_XM64, value, 2));
        tier0_put(writer, tier0_instruction(single ? X86_FORM_CVTTSS2SI_R64_XM32 : X86_FORM_CVTTSD2SI_R64_XM64, result, value, direct, 0, 0));
        // The top bit back: setae's byte shifted into it in place (its lowest bit alone survives a shift by 63).
        X86Instruction top = tier0_red_zone(writer, X86_FORM_SHL_RM64_IMM8, 0, 1);
        top.immediate = 63;
        tier0_put(writer, top);
        tier0_put(writer, tier0_red_zone(writer, X86_FORM_XOR_R64_RM64, result, 1));
    }
}

static void tier0_emit_u64_convert(const Tier0Entries* entries, int32_t depth_count, uint32_t i, Tier0Writer* writer)
{
    const bool to_u64 = !tier0_class_floating(entries->key_classes[i]);
    tier0_emit_u64_convert_form(entries, tier0_u64_convert_registers(to_u64, entries->depths[i], entries->floating_depths[i], depth_count), i, writer);
}

// How many records tier0_emit_u64_convert writes for entry i (tier0_count_deferred's).
static uint32_t tier0_count_u64_convert(const Tier0Entries* entries, uint32_t i)
{
    return tier0_class_floating(entries->key_classes[i]) ? BUSTER_TIER0_FROM_U64_RECORDS : BUSTER_TIER0_TO_U64_RECORDS;
}

// ---------------------------------------------------------------------------------------------------------------------
// Deep entries

// A deep entry as its records see it (tier0_select_deep marks them), per stack, the integer stack's at 0 and the floating
// stack's at 1: its depth before it, and at its exit (a JUMP_VALUE's at its target, which its value is on); the depth its
// own records are made at, which the depth columns hold for a stack it is deep on (its window: the values it reads, loaded
// into the stack's first registers); and whether it leaves a value at the exit's top.
typedef struct Tier0DeepEntry Tier0DeepEntry;
struct Tier0DeepEntry
{
    uint32_t before[2];
    uint32_t exit[2];
    uint32_t window[2];
    bool result[2];
};

static Tier0DeepEntry tier0_deep_entry(const Tier0Function* function, const Tier0Entries* entries, uint32_t i)
{
    const uint8_t kind = function->kinds[i];
    const uint32_t stack = tier0_stack(function->classes[i]);
    const Tier0Shape shape = tier0_shapes[kind];
    const bool jump_value = kind == BUSTER_TYPED_JUMP_VALUE;
    const uint32_t end = tier0_asm_result_end(function, i);
    // The stack the entry leaves a value on (1 or 2), or 0.
    const uint32_t leaves = end != i + 1 ? 0 : kind == BUSTER_TYPED_CALL || jump_value || shape.push == BUSTER_TIER0_STACK_CLASS ? stack
                            : shape.push == BUSTER_TIER0_STACK_INTEGER                                     ? 1
                                                                                                           : 0;
    Tier0DeepEntry deep;
    deep.before[0] = entries->deep_depths[i];
    deep.before[1] = entries->deep_floating_depths[i];
    deep.exit[0] = entries->deep_depths[end] + (jump_value && stack == 1 ? 1 : 0);
    deep.exit[1] = entries->deep_floating_depths[end] + (jump_value && stack == 2 ? 1 : 0);
    deep.window[0] = entries->depths[i];
    deep.window[1] = entries->floating_depths[i];
    deep.result[0] = leaves == 1;
    deep.result[1] = leaves == 2;
    return deep;
}

// The register of depth d of a stack (0, the integer one, or 1).
static uint32_t tier0_stack_register(uint32_t stack, uint32_t d)
{
    return stack == 0 ? tier0_integer_depths[d] : BUSTER_TIER0_XMM(d);
}

// Value `index` of a stack's deep slot, as tier0_spill takes its offset.
static uint32_t tier0_deep_slot(const Tier0Frame* frame, uint32_t stack, uint32_t index)
{
    return frame->deep_area + 8 * ((stack == 0 ? 0 : frame->deep_slots) + index);
}

// A deep entry's records before its own: the registers of each stack its flags spill stored into their slots, then the
// window of each stack it is deep on loaded from its slots into the stack's first registers.
static void tier0_deep_enter(Tier0Writer* writer, const Tier0Frame* frame, const Tier0DeepEntry* deep, uint32_t flags)
{
    for (uint32_t s = 0; s < 2; s += 1)
    {
        const bool spill = (flags & (s == 0 ? BUSTER_TIER0_DEEP_SPILL_INTEGER : BUSTER_TIER0_DEEP_SPILL_FLOATING)) != 0;
        for (uint32_t d = 0; spill && d < deep->before[s]; d += 1)
        {
            tier0_spill(writer, frame, tier0_stack_register(s, d), tier0_deep_slot(frame, s, d), false);
        }
    }
    for (uint32_t s = 0; s < 2; s += 1)
    {
        const bool window = (flags & (s == 0 ? BUSTER_TIER0_DEEP_INTEGER : BUSTER_TIER0_DEEP_FLOATING)) != 0;
        const uint32_t base = deep->before[s] - deep->window[s];
        for (uint32_t d = 0; window && d < deep->window[s]; d += 1)
        {
            tier0_spill(writer, frame, tier0_stack_register(s, d), tier0_deep_slot(frame, s, base + d), true);
        }
    }
}

// A deep entry's records after its own: the value it leaves on each stack it is deep on stored from its register at the
// window's depth into its slot, then the registers of each stack its flags fill loaded back from their slots.
static void tier0_deep_leave(Tier0Writer* writer, const Tier0Frame* frame, const Tier0DeepEntry* deep, uint32_t flags)
{
    for (uint32_t s = 0; s < 2; s += 1)
    {
        const bool window = (flags & (s == 0 ? BUSTER_TIER0_DEEP_INTEGER : BUSTER_TIER0_DEEP_FLOATING)) != 0;
        if (window && deep->result[s])
        {
            const uint32_t top = deep->exit[s] - 1;
            const uint32_t base = deep->before[s] - deep->window[s];
            tier0_spill(writer, frame, tier0_stack_register(s, top - base), tier0_deep_slot(frame, s, top), false);
        }
    }
    for (uint32_t s = 0; s < 2; s += 1)
    {
        const bool fill = (flags & (s == 0 ? BUSTER_TIER0_DEEP_FILL_INTEGER : BUSTER_TIER0_DEEP_FILL_FLOATING)) != 0;
        for (uint32_t d = 0; fill && d < deep->exit[s]; d += 1)
        {
            tier0_spill(writer, frame, tier0_stack_register(s, d), tier0_deep_slot(frame, s, d), true);
        }
    }
}

// The template of a slot for entry i's homes: a home-dependent slot's case (A and B each a register or memory: the
// first template's index plus A's bit plus twice B's).
static inline __attribute__((always_inline)) uint32_t tier0_home_case(const Tier0Function* function, const Tier0Home* homes, uint32_t i, uint16_t entry)
{
    uint32_t index = entry & BUSTER_TIER0_SLOT_TEMPLATE;
    if ((entry & BUSTER_TIER0_SLOT_HOME_DEPENDENT) != 0)
    {
        const Tier0TemplateInfo* first = &tier0_template_infos[index];
        const uint8_t kind = function->kinds[i];
        const bool own = kind == BUSTER_TYPED_LOCAL || kind == BUSTER_TYPED_LOCAL_ADDRESS || kind == BUSTER_TYPED_STORE_LOCAL || kind == BUSTER_TYPED_SET_LOCAL;
        const bool a_register = first->a_offset != BUSTER_TIER0_NO_OFFSET && homes[function->values[i - first->a_offset]].is_register != 0;
        const bool b_register = first->b_offset != BUSTER_TIER0_NO_OFFSET ? homes[function->values[i - first->b_offset]].is_register != 0
                                                                          : own && homes[function->values[i]].is_register != 0;
        index += (a_register ? 1u : 0u) + (b_register ? 2u : 0u);
    }
    return index;
}

// Whether a deep entry's slot has a template at the depth of its window (`depth`), or its records are its deferred
// emitter's at that depth.
static bool tier0_deep_template(uint16_t slot, uint32_t depth)
{
    const bool template = slot != BUSTER_TIER0_SLOT_DEFERRED && slot != BUSTER_TIER0_SLOT_UNSUPPORTED;
    const uint32_t required = template ? tier0_template_infos[slot & BUSTER_TIER0_SLOT_TEMPLATE].required_depth : BUSTER_TIER0_ANY_DEPTH;
    return template && (required == BUSTER_TIER0_ANY_DEPTH || required == depth);
}

// A deep branch's record, with its column's entry: its record's index and its target's first record.
static void tier0_put_branch(Tier0Writer* writer, const Tier0Entries* entries, X86Instruction record, uint32_t target)
{
    if (writer->records != 0)
    {
        writer->branches[writer->branch_count] = writer->count;
        writer->targets[writer->branch_count] = entries->positions[target];
    }
    writer->branch_count += 1;
    tier0_put(writer, record);
}

static uint16_t tier0_choice_context(const X86Instruction* record, uint8_t live);

// A deep call (BUSTER_TIER0_DEEP_CALL): every value in its slot, the stacks its flags spill stored there first; each
// argument read from its slot, a stack one through rax into its place in the outgoing area, then each register one
// straight into its register; an indirect call's callee into r11; then the call as tier0_emit_call makes it, its result
// stored into its slot, and the stacks its flags fill loaded back. Nothing below the arguments is saved around it: it is
// in the slots. Aggregate copies run before any ABI register is populated, so their scratch registers are free;
// register parts then load from the saved addresses, without the ordinary path's parallel-move conflicts. A long double
// argument goes from its slot of the memory classes, at its true depth, into its place by fld and fstp, and a long double
// result from st0 into its depth's, as tier0_emit_call moves them. A deep tail call ends with tier0_emit_tail's records
// in the call's place, and fills nothing (tier0_select_deep gives it no fill).
static void tier0_deep_snapshot(const Tier0Entries* entries, const Tier0Frame* frame, uint32_t call, uint32_t i, uint32_t below, uint32_t floating_below,
                                bool restore, Tier0Writer* writer);

static void tier0_emit_deep_call(const Tier0Function* function, const Tier0Entries* entries, const Tier0Frame* frame, const Tier0Home* homes, uint32_t i,
                                 Tier0Writer* writer)
{
    const uint32_t flags = entries->deep[i];
    const uint32_t call = (uint32_t)function->values[i];
    const uint32_t first = function->call_first[call];
    const uint32_t count = function->call_argument_counts[call];
    const bool indirect = function->call_targets[call] == 0;
    const Tier0DeepEntry deep = tier0_deep_entry(function, entries, i);
    uint32_t integer_arguments = 0;
    uint32_t floating_arguments = 0;
    for (uint32_t a = 0; a < count; a += 1)
    {
        const bool floating = tier0_class_floating(function->argument_classes[first + a]);
        integer_arguments += floating ? 0 : 1;
        floating_arguments += floating ? 1 : 0;
    }
    const uint32_t below = deep.before[0] - integer_arguments - (indirect ? 1 : 0);
    const uint32_t floating_below = deep.before[1] - floating_arguments;
    tier0_deep_enter(writer, frame, &deep, flags & (BUSTER_TIER0_DEEP_SPILL_INTEGER | BUSTER_TIER0_DEEP_SPILL_FLOATING));
    // The masks in their registers (#179), as tier0_emit_call saves them.
    const uint32_t masks = tier0_saved_masks(entries, i);
    for (uint32_t d = 0; d < masks; d += 1)
    {
        tier0_put(writer, tier0_mask_slot(X86_FORM_KMOVQ_M64_K, frame, d, tier0_mask_register(d)));
    }
    const bool snapshot = __builtin_expect(frame->snapshot_bytes != 0, 0) && function->kinds[i] != BUSTER_TYPED_TAIL_CALL;
    if (snapshot)
    {
        tier0_deep_snapshot(entries, frame, call, i, below, floating_below, false, writer);
    }
    for (uint32_t pass = 0; pass < 2; pass += 1)
    {
        uint32_t integer = 0;
        uint32_t floating = 0;
        uint32_t temporary = 0;
        for (uint32_t a = 0; a < count; a += 1)
        {
            const uint32_t class = function->argument_classes[first + a];
            const uint32_t size = function->argument_sizes != 0 ? function->argument_sizes[first + a] : 0;
            const AbiLocation location = function->argument_locations[first + a];
            const bool is_floating = tier0_class_floating(class);
            const uint32_t depth = below + (indirect ? 1 : 0) + integer;
            const uint32_t slot = is_floating ? tier0_deep_slot(frame, 1, floating_below + floating) : tier0_deep_slot(frame, 0, depth);
            integer += is_floating ? 0 : 1;
            floating += is_floating ? 1 : 0;
            if (size != 0)
            {
                const bool whole = tier0_aggregate_whole(location);
                Tier0Part parts[BUSTER_ABI_SWIFT_MAX_PARTS];
                const uint32_t part_count = whole ? 0 : tier0_location_parts(location, size, parts);
                if (pass == 0 && whole)
                {
                    tier0_spill(writer, frame, X86_REGISTER_RAX, slot, true);
                    tier0_copy(writer, X86_REGISTER_RSP, (int32_t)location.stack_offset, X86_REGISTER_RAX, 0, tier0_whole_bytes(location, size),
                               X86_REGISTER_R10, 0, false);
                }
                else if (!whole && part_count != 0)
                {
                    tier0_spill(writer, frame, X86_REGISTER_RAX, slot, true);
                    for (uint32_t k = 0; k < part_count; k += 1)
                    {
                        const Tier0Part part = parts[k];
                        if (pass == 0 && part.reg == BUSTER_TIER0_PART_STACK)
                        {
                            tier0_copy(writer, X86_REGISTER_RSP, (int32_t)(location.stack_offset + part.stack), X86_REGISTER_RAX, part.offset, part.bytes,
                                       X86_REGISTER_R10, 0, false);
                        }
                        else if (pass == 0 && part.load == BUSTER_TIER0_PART_TEMPORARY)
                        {
                            tier0_copy(writer, tier0_temporary_base(writer), tier0_temporary(writer, temporary), X86_REGISTER_RAX, part.offset, part.bytes,
                                       X86_REGISTER_R10, 0, false);
                        }
                        else if (pass != 0 && part.reg != BUSTER_TIER0_PART_STACK)
                        {
                            tier0_load_part(writer, part, X86_REGISTER_RAX, temporary);
                        }
                        temporary += part.reg != BUSTER_TIER0_PART_STACK && part.load == BUSTER_TIER0_PART_TEMPORARY ? 1 : 0;
                    }
                }
            }
            else if (pass == 0 && location.kind == BUSTER_ABI_LOCATION_STACK && tier0_class_x87(class))
            {
                tier0_put(writer, tier0_memory_slot(X86_FORM_FLD_M80, frame, depth, 0));
                tier0_put(writer, tier0_instruction(X86_FORM_FSTP_M80, 0, X86_REGISTER_RSP, BUSTER_X86_MEMORY_BASE, (int32_t)location.stack_offset, 0));
            }
            else if (pass == 0 && location.kind == BUSTER_ABI_LOCATION_STACK)
            {
                tier0_spill(writer, frame, X86_REGISTER_RAX, slot, true);
                tier0_extend(writer, class, X86_REGISTER_RAX);
                const uint32_t form = tier0_argument_slot(location) == 4 ? X86_FORM_MOV_RM32_R32 : X86_FORM_MOV_RM64_R64;
                tier0_put(writer, tier0_instruction(form, X86_REGISTER_RAX, X86_REGISTER_RSP, BUSTER_X86_MEMORY_BASE, (int32_t)location.stack_offset, 0));
            }
            else if (pass == 1 && location.kind == BUSTER_ABI_LOCATION_REGISTERS)
            {
                const uint32_t destination = tier0_abi_register(location.registers[0]);
                tier0_spill(writer, frame, destination, slot, true);
                tier0_extend(writer, class, destination);
            }
        }
    }
    if (indirect)
    {
        tier0_spill(writer, frame, X86_REGISTER_R11, tier0_deep_slot(frame, 0, below), true);
    }
    const uint32_t object = function->call_result_objects != 0 ? function->call_result_objects[call] : 0;
    const AbiReturn returned = function->calls[call].result;
    if (function->kinds[i] == BUSTER_TYPED_TAIL_CALL)
    {
        tier0_emit_tail(function, frame, homes, call, writer);
    }
    else
    {
        if (object != 0 && returned.kind == BUSTER_ABI_RESULT_MEMORY)
        {
            tier0_emit_hidden_pointer(homes, object, abi_hidden_register(returned), writer);
        }
        if (function->call_variadic[call])
        {
            tier0_put(writer, tier0_instruction(X86_FORM_MOV_R32_IMM32, 0, X86_REGISTER_RAX, 0, 0, function->calls[call].vector_registers));
        }
        tier0_emit_call_record(function, entries, frame, homes, i, writer);
        const Tier0AsmBody* body = tier0_call_body(function, call);
        const bool asm_results = body != NULL && body->result_registers != 0;
        if (asm_results)
        {
            tier0_emit_asm_results(function, homes, i, body, writer);
        }
        if (snapshot)
        {
            tier0_deep_snapshot(entries, frame, call, i, below, floating_below, true, writer);
        }
        const uint32_t result = tier0_stack(function->classes[i]);
        if (object != 0 && returned.kind == BUSTER_ABI_RESULT_REGISTERS)
        {
            tier0_store_result(writer, returned, homes[object - 1]);
        }
        else if (tier0_class_x87(function->classes[i]))
        {
            tier0_put(writer, tier0_memory_slot(X86_FORM_FSTP_M80, frame, below, 0));
        }
        else if (result != 0 && !asm_results)
        {
            // An integer result from its register: rax, or an asm body's own (#2144).
            const uint32_t stack = result - 1;
            const uint8_t from = stack == 0 ? tier0_call_result_register(function, call) : (uint8_t)tier0_stack_register(stack, 0);
            tier0_spill(writer, frame, from, tier0_deep_slot(frame, stack, stack == 0 ? below : floating_below), false);
        }
    }
    for (uint32_t d = 0; d < masks; d += 1)
    {
        tier0_put(writer, tier0_mask_slot(X86_FORM_KMOVQ_K_M64, frame, d, tier0_mask_register(d)));
    }
    tier0_deep_leave(writer, frame, &deep, flags & (BUSTER_TIER0_DEEP_FILL_INTEGER | BUSTER_TIER0_DEEP_FILL_FLOATING));
}

// A deep call's snapshot in a setjmp caller (#2465): its values below its arguments are in their deep slots, the masks'
// in theirs (tier0_returns_twice_snapshot). Out of line: such functions are rare.
static __attribute__((noinline)) void tier0_deep_snapshot(const Tier0Entries* entries, const Tier0Frame* frame, uint32_t call, uint32_t i, uint32_t below,
                                                          uint32_t floating_below, bool restore, Tier0Writer* writer)
{
    const Tier0Held held = { below, entries->mask_depths != 0 ? entries->mask_depths[i] : 0, { below, floating_below } };
    tier0_returns_twice_snapshot(frame, call, held, restore, writer);
}

// A deep entry's own records where its slot has no template at its window's depth: its deferred emitter's at that depth.
// A memory class's or a vector's entry (tier0_memory_uses) names its operands' and its result's slots by the depths from
// its window's, which are its values' true depths less the window's base: its emitter takes a frame whose areas of those
// slots start that many slots on.
static void tier0_emit_deep_deferred(const Tier0Function* function, const Tier0Entries* entries, const Tier0Frame* frame, const Tier0Home* homes, uint32_t i,
                                     Tier0Writer* writer)
{
    const uint32_t kind = entries->key_kinds[i];
    if (frame->memory && (tier0_vector_entry(entries, i) || tier0_memory_entry(entries, i)))
    {
        const uint32_t base = (entries->deep[i] & BUSTER_TIER0_DEEP_INTEGER) != 0 ? (uint32_t)entries->deep_depths[i] - entries->depths[i] : 0;
        Tier0Frame shifted = *frame;
        shifted.memory_area += BUSTER_TIER0_MEMORY_SLOT_BYTES * base;
        shifted.vector_area += BUSTER_TIER0_VECTOR_SLOT_BYTES * base;
        if (tier0_vector_entry(entries, i))
        {
            tier0_emit_vector_entry(function, entries, &shifted, homes, i, writer);
        }
        else if (tier0_int128_entry(entries, i))
        {
            tier0_emit_int128(function, entries, &shifted, homes, i, writer);
        }
        else
        {
            tier0_emit_x87(function, entries, &shifted, homes, i, writer);
        }
    }
    else if (kind == BUSTER_TYPED_DIV || kind == BUSTER_TYPED_MOD)
    {
        tier0_emit_division(function, entries, frame, homes, i, writer);
    }
    else if (kind == BUSTER_TYPED_COPY)
    {
        tier0_emit_copy(function, entries, i, writer);
    }
    else if (tier0_moves_stack(kind))
    {
        tier0_emit_stack(function, entries, frame, i, writer);
    }
    else if (kind == BUSTER_TYPED_CONVERT)
    {
        // Its form at its depths before its window's, where selection counted its registers and tier0_deferred_uses
        // found them (so a deep conversion to U64 is always the red zone's, and one from U64 deep on the floating stack
        // alone the registers' where its integer depth has room).
        const bool to_u64 = !tier0_class_floating(entries->key_classes[i]);
        const bool registers = tier0_u64_convert_registers(to_u64, entries->deep_depths[i], entries->deep_floating_depths[i], frame->depth_count);
        tier0_emit_u64_convert_form(entries, registers, i, writer);
    }
    else
    {
        tier0_emit_shift(entries, frame, i, writer);
    }
}

// A deep entry's records (tier0_select_deep's), in place of its template's or its deferred emitter's: those, at the
// depths of its windows, between tier0_deep_enter's and tier0_deep_leave's; a template's branch, its last record, after
// them, whose loads keep the flags its compare set; its choice request with the templates' (the writer's). Out of line:
// the deep entries are rare, and the deferred entries' dispatch inlines what it calls.
static __attribute__((noinline)) void tier0_emit_deep(const Tier0Function* function, const Tier0Entries* entries, const Tier0Frame* frame, const Tier0Home* homes, uint32_t i, Tier0Writer* writer)
{
    const uint32_t flags = entries->deep[i];
    if ((flags & BUSTER_TIER0_DEEP_CALL) != 0)
    {
        tier0_emit_deep_call(function, entries, frame, homes, i, writer);
    }
    else
    {
        const Tier0DeepEntry deep = tier0_deep_entry(function, entries, i);
        tier0_deep_enter(writer, frame, &deep, flags);
        const uint16_t slot = tier0_slot(entries->key_kinds[i], entries->key_classes[i], entries->variants[i]);
        X86Instruction branch;
        memset(&branch, 0, sizeof(branch));
        uint32_t target = UINT32_MAX;
        if (tier0_deep_template(slot, entries->depths[i]))
        {
            const uint32_t index = tier0_home_case(function, homes, i, slot);
            const Tier0TemplateInfo* info = &tier0_template_infos[index];
            const Tier0Holes holes = tier0_holes_scalar(function, entries, homes, i, info);
            for (uint32_t r = 0; r < info->length; r += 1)
            {
                const X86Instruction record = tier0_record_scalar(&tier0_templates[index].specs[r], &holes);
                if (r == info->choice && writer->choices != 0)
                {
                    Tier0Choices* choices = writer->choices;
                    choices->records[choices->count] = writer->count;
                    choices->rows[choices->count] = info->choice_row;
                    choices->values[choices->count] = info->choice_static != 0 ? (int64_t)info->choice_immediate : (int64_t)holes.k;
                    choices->contexts[choices->count] = tier0_choice_context(&record, info->choice_live);
                    choices->count += 1;
                }
                writer->choice_count += r == info->choice ? 1 : 0;
                if (r == info->fixup)
                {
                    if (writer->records != 0)
                    {
                        writer->references[writer->reference_count] = (LinkReference){
                            .instruction = writer->count,
                            .field = info->fixup_field,
                            .kind = info->fixup_kind,
                            .target = (SymbolId)function->values[i],
                            .addend = 0,
                        };
                    }
                    writer->reference_count += 1;
                }
                if (r == info->branch)
                {
                    branch = record;
                    target = info->end != 0 ? function->count : (uint32_t)function->values[i];
                }
                else
                {
                    tier0_put(writer, record);
                }
            }
        }
        else
        {
            tier0_emit_deep_deferred(function, entries, frame, homes, i, writer);
        }
        tier0_deep_leave(writer, frame, &deep, flags);
        if (target != UINT32_MAX)
        {
            tier0_put_branch(writer, entries, branch, target);
        }
    }
}

// The records of a deferred entry (into `writer`, which counts them when it has no records). `memory` is
// Tier0Frame.memory: a constant at each of tier0_emit_deferred's two uses, so that a function without values of the
// memory classes has its deferred entries' code without a look for theirs, and one with them has its own, out of line
// (#423's measurements).
static inline __attribute__((always_inline)) void tier0_emit_deferred_entry(const Tier0Function* function, const Tier0Entries* entries, const Tier0Frame* frame,
                                                                            const Tier0Home* homes, uint32_t i, bool memory, Tier0Writer* writer)
{
    const uint32_t kind = entries->key_kinds[i];
    if (kind == BUSTER_TYPED_CALL && memory)
    {
        tier0_emit_call(function, entries, frame, homes, i, function->argument_sizes != 0, true, false, writer);
    }
    else if (kind == BUSTER_TYPED_CALL && function->argument_sizes != 0)
    {
        tier0_emit_call(function, entries, frame, homes, i, true, false, false, writer);
    }
    else if (kind == BUSTER_TYPED_CALL)
    {
        tier0_emit_call(function, entries, frame, homes, i, false, false, false, writer);
    }
    else if (kind == BUSTER_TYPED_TAIL_CALL)
    {
        tier0_emit_tail_call(function, entries, frame, homes, i, writer);
    }
    else if (kind == BUSTER_TYPED_FENCE)
    {
        tier0_emit_fence(function->values[i], writer);
    }
    else if (kind == BUSTER_TYPED_ATOMIC_RMW)
    {
        tier0_emit_atomic_rmw(function, entries, i, writer);
    }
    else if (kind == BUSTER_TYPED_ATOMIC_CAS)
    {
        tier0_emit_atomic_cas(function, entries, homes, i, writer);
    }
    else if (memory && tier0_vector_entry(entries, i))
    {
        tier0_emit_vector_entry(function, entries, frame, homes, i, writer);
    }
    else if (memory && tier0_int128_entry(entries, i))
    {
        tier0_emit_int128(function, entries, frame, homes, i, writer);
    }
    else if (memory && tier0_memory_entry(entries, i))
    {
        tier0_emit_x87(function, entries, frame, homes, i, writer);
    }
    else if (kind == BUSTER_TYPED_DIV || kind == BUSTER_TYPED_MOD)
    {
        tier0_emit_division(function, entries, frame, homes, i, writer);
    }
    else if (kind == BUSTER_TYPED_COPY)
    {
        tier0_emit_copy(function, entries, i, writer);
    }
    else if (tier0_moves_stack(kind))
    {
        tier0_emit_stack(function, entries, frame, i, writer);
    }
    else if (kind == BUSTER_TYPED_CONVERT)
    {
        tier0_emit_u64_convert(entries, frame->depth_count, i, writer);
    }
    else
    {
        tier0_emit_shift(entries, frame, i, writer);
    }
}

static __attribute__((noinline)) void tier0_emit_deferred_memory(const Tier0Function* function, const Tier0Entries* entries, const Tier0Frame* frame,
                                                              const Tier0Home* homes, uint32_t i, Tier0Writer* writer)
{
    tier0_emit_deferred_entry(function, entries, frame, homes, i, true, writer);
}

static void tier0_emit_deferred(const Tier0Function* function, const Tier0Entries* entries, const Tier0Frame* frame, const Tier0Home* homes, uint32_t i,
                                Tier0Writer* writer)
{
    if (frame->memory)
    {
        tier0_emit_deferred_memory(function, entries, frame, homes, i, writer);
    }
    else
    {
        tier0_emit_deferred_entry(function, entries, frame, homes, i, false, writer);
    }
}

// A deferred entry of a function with deep entries: a deep entry's records (tier0_emit_deep's), or another's as in any
// function. Only measuring's and emission's versions for such functions call it, so that the others don't test for deep
// entries.
static void tier0_emit_deferred_deep(const Tier0Function* function, const Tier0Entries* entries, const Tier0Frame* frame, const Tier0Home* homes, uint32_t i,
                                     Tier0Writer* writer)
{
    if (entries->deep[i] != 0)
    {
        tier0_emit_deep(function, entries, frame, homes, i, writer);
    }
    else
    {
        tier0_emit_deferred(function, entries, frame, homes, i, writer);
    }
}

// How many records a call takes, and its reference (tier0_count_deferred's). `sized`, `memory` and `tail` are
// tier0_emit_call's: a tail call's moves are a call's, and its call's place has tier0_emit_tail's records, its stack
// arguments' copy and the function's tail finish (Tier0Entries.tail_finish).
static inline __attribute__((always_inline)) uint32_t tier0_count_call(const Tier0Function* function, const Tier0Entries* entries, uint32_t i, bool sized,
                                                                       bool memory, bool tail, uint32_t* references)
{
    uint32_t count = 0;
    const uint32_t call = (uint32_t)function->values[i];
    const uint32_t first = function->call_first[call];
    const uint32_t arguments = function->call_argument_counts[call];
    // One pass from the last argument back: an argument's register is its stack's depth less the arguments of its
    // stack after it, so the counts before it aren't needed first. An indirect call's callee is past the first. An
    // aggregate's copies and loads are counted by its parts (tier0_aggregate_records); the addresses that wait for
    // their general parts in a register of their own (tier0_emit_call's) are known once every register the call
    // writes is (tier0_call_written).
    const bool indirect = function->call_targets[call] == 0;
    uint8_t to[2 * BUSTER_TIER0_MAX_CALL_ARGUMENTS + 1];
    uint8_t from[2 * BUSTER_TIER0_MAX_CALL_ARGUMENTS + 1];
    uint8_t addresses[BUSTER_TIER0_MAX_CALL_ARGUMENTS];
    uint8_t owns[BUSTER_TIER0_MAX_CALL_ARGUMENTS];
    uint32_t own_sets[BUSTER_TIER0_MAX_CALL_ARGUMENTS];
    uint32_t moves = 0;
    uint32_t aggregate_count = 0;
    uint32_t integer_after = 0;
    uint32_t floating_after = 0;
    const uint32_t depth = entries->depths[i];
    const uint32_t floating_depth = entries->floating_depths[i];
    for (uint32_t a = arguments; a > 0; a -= 1)
    {
        const uint32_t class = function->argument_classes[first + a - 1];
        const AbiLocation location = function->argument_locations[first + a - 1];
        const uint32_t size = sized ? function->argument_sizes[first + a - 1] : 0;
        const bool is_floating = tier0_class_floating(class);
        const uint32_t source = is_floating ? BUSTER_TIER0_XMM(floating_depth - 1 - floating_after) : tier0_integer_depths[depth - 1 - integer_after];
        integer_after += is_floating ? 0 : 1;
        floating_after += is_floating ? 1 : 0;
        if (size == 0)
        {
            count += tier0_class_integer(class) && tier0_class_bytes(class) < 4 ? 1 : 0;
            const uint8_t destination = tier0_abi_register(location.registers[0]);
            to[moves] = destination;
            from[moves] = (uint8_t)source;
            moves += location.kind == BUSTER_ABI_LOCATION_REGISTERS && destination != source ? 1 : 0;
            count += location.kind == BUSTER_ABI_LOCATION_STACK ? (memory && tier0_class_x87(class) ? 2u : 1u) : 0u;
        }
        else
        {
            count += tier0_aggregate_records(location, size, &owns[aggregate_count], &own_sets[aggregate_count]);
            addresses[aggregate_count] = (uint8_t)source;
            aggregate_count += 1;
        }
    }
    const uint32_t written = aggregate_count != 0 ? tier0_call_written(function, call) : 0;
    for (uint32_t g = 0; g < aggregate_count; g += 1)
    {
        const bool waits = owns[g] != BUSTER_TIER0_PART_STACK && (written >> addresses[g] & 1) != 0 && (own_sets[g] >> addresses[g] & 1) == 0;
        to[moves] = owns[g];
        from[moves] = addresses[g];
        moves += waits ? 1 : 0;
    }
    const uint32_t below = depth - integer_after - (indirect ? 1 : 0);
    // (A direct call's `below` may be past the table: no move reads it then.)
    const uint8_t callee = indirect ? tier0_integer_depths[below] : X86_REGISTER_R11;
    to[moves] = X86_REGISTER_R11;
    from[moves] = callee;
    moves += callee != X86_REGISTER_R11 ? 1 : 0;
    const uint32_t floating_below = floating_depth - floating_after;
    const uint32_t saved = tier0_call_saved(function, call, below);
    count += 2 * (saved + floating_below + (memory ? tier0_saved_masks(entries, i) : 0));
    // A setjmp caller's snapshot of the slots below the call and the masks', an FILD and an FISTP a word, taken and put back.
    count += !tail ? tier0_snapshot_records(entries, i, below, 0, false) : 0;
    // The cycles among the moves, as tier0_parallel_moves finds them: the paths' moves taken away, what is left.
    uint8_t source_of[32];
    uint32_t pending = 0;
    uint32_t sources = 0;
    for (uint32_t k = 0; k < moves; k += 1)
    {
        source_of[to[k]] = from[k];
        pending |= 1u << to[k];
        sources |= 1u << from[k];
    }
    uint32_t ready = pending & ~sources;
    while (ready != 0)
    {
        const uint32_t destination = (uint32_t)__builtin_ctz(ready);
        pending &= ~(1u << destination);
        sources &= ~(1u << source_of[destination]);
        ready = pending & ~sources;
    }
    uint32_t cycles = 0;
    while (pending != 0)
    {
        uint32_t at = (uint32_t)__builtin_ctz(pending);
        cycles += 1;
        while ((pending >> at & 1) != 0)
        {
            pending &= ~(1u << at);
            at = source_of[at];
        }
    }
    count += moves - cycles;
    count += function->call_variadic[call] ? 1 : 0;
    count += !tail ? tier0_count_call_record(function, entries, i, references) : tier0_tail_finish(function, entries, call);
    // A result object: its address in rdi for a hidden pointer, or a store per part of the result's registers, which
    // take the result's move's place.
    const uint32_t object = function->call_result_objects != 0 ? function->call_result_objects[call] : 0;
    const bool stored = object != 0 && function->calls[call].result.kind == BUSTER_ABI_RESULT_REGISTERS;
    count += object != 0 ? tier0_result_object_records(function->calls[call].result) : 0;
    // A long double's result is stored into its slot at every depth.
    const uint32_t result = tier0_stack(function->classes[i]);
    // An integer result is moved from its register (rax, or an asm body's own: #2144) where its depth's register is another.
    const bool moved = below < BUSTER_TIER0_INTEGER_DEPTHS && tier0_integer_depths[below] != tier0_call_result_register(function, call);
    const Tier0AsmBody* body = tier0_call_body(function, call);
    count += body != NULL && body->result_registers != 0 ? (uint32_t)__builtin_popcount(body->result_registers) :
             !stored && ((result == 1 && (moved || (memory && tier0_class_x87(function->classes[i])))) || (result == 2 && floating_below != 0)) ? 1u : 0u;
    *references += tail && !indirect ? 1 : 0;
    return count;
}

// How many records a tail call takes (tier0_count_call's with `tail`), out of line, as its emitter is.
static __attribute__((noinline)) uint32_t tier0_count_tail_call(const Tier0Function* function, const Tier0Entries* entries, uint32_t i, bool memory,
                                                                uint32_t* references)
{
    return tier0_count_call(function, entries, i, function->argument_sizes != 0, memory, true, references);
}

// How many records a deferred entry takes (and references: a call's one), counted from what its emitter decides rather
// than by running it: the vector path's measuring. Each term mirrors its emitter's step: a call's saves and restores,
// argument extensions, stack stores, its register moves (one per move but the last of each cycle, which the xchg
// before it resolves), al, the call and the result's move; division's saves, moves, extension and divide; a shift's
// swaps or its saved rcx; the entries that move rsp, their fixed counts; the emitter must write as many (test-tier0's
// programs check each function's positions). `memory` is tier0_emit_deferred_entry's: a constant at each of
// tier0_measure_vector's two instances.
static inline __attribute__((always_inline)) uint32_t tier0_count_deferred(const Tier0Function* function, const Tier0Entries* entries, uint32_t i, bool memory,
                                                                           uint32_t* references, uint32_t* branches)
{
    const uint32_t kind = entries->key_kinds[i];
    uint32_t count = 0;
    if (kind == BUSTER_TYPED_CALL && memory)
    {
        count = tier0_count_call(function, entries, i, function->argument_sizes != 0, true, false, references);
    }
    else if (kind == BUSTER_TYPED_CALL && function->argument_sizes != 0)
    {
        count = tier0_count_call(function, entries, i, true, false, false, references);
    }
    else if (kind == BUSTER_TYPED_CALL)
    {
        count = tier0_count_call(function, entries, i, false, false, false, references);
    }
    else if (kind == BUSTER_TYPED_TAIL_CALL)
    {
        count = tier0_count_tail_call(function, entries, i, memory, references);
        const uint32_t guard = tier0_tail_guard(function, entries, (uint32_t)function->values[i]);
        *references += guard;
        *branches += guard;
    }
    else if (kind == BUSTER_TYPED_FENCE)
    {
        count = tier0_fence_records(function->values[i]);
    }
    else if (kind == BUSTER_TYPED_ATOMIC_RMW)
    {
        count = BUSTER_TIER0_ATOMIC_RMW_RECORDS;
    }
    else if (kind == BUSTER_TYPED_ATOMIC_CAS)
    {
        count = tier0_atomic_cas_records(entries->depths[i]);
    }
    else if (memory && tier0_vector_entry(entries, i))
    {
        count = tier0_count_vector_entry(function, entries, i);
    }
    else if (memory && tier0_int128_entry(entries, i))
    {
        count = tier0_count_int128(function, entries, i);
    }
    else if (memory && tier0_memory_entry(entries, i))
    {
        count = tier0_count_x87(entries, i);
    }
    else if (kind == BUSTER_TYPED_DIV || kind == BUSTER_TYPED_MOD)
    {
        const bool home = entries->variants[i] == BUSTER_TIER0_VARIANT_HOME;
        const uint32_t depth = entries->depths[i];
        const uint32_t dividend = tier0_integer_depths[depth - (home ? 1 : 2)];
        const uint32_t result = kind == BUSTER_TYPED_MOD ? X86_REGISTER_RDX : X86_REGISTER_RAX;
        // rax is depth 0's register and rdx depth 2's: live when the depth passes them.
        const bool save_rax = depth > 0 && dividend != X86_REGISTER_RAX;
        const bool save_rdx = depth > 2 && dividend != X86_REGISTER_RDX;
        count = 2 * ((save_rax ? 1u : 0u) + (save_rdx ? 1u : 0u)) + (dividend != X86_REGISTER_RAX ? 1 : 0) + 2 + (dividend != result ? 1 : 0);
    }
    else if (kind == BUSTER_TYPED_COPY)
    {
        count = tier0_count_copy(function, i);
    }
    else if (tier0_moves_stack(kind))
    {
        // A probed ALLOCA's loop (#177), its records and its three branches.
        const bool probed = kind == BUSTER_TYPED_ALLOCA && function->probe_stack;
        count = probed ? BUSTER_TIER0_PROBED_ALLOCA_RECORDS : kind == BUSTER_TYPED_ALLOCA ? BUSTER_TIER0_ALLOCA_RECORDS : BUSTER_TIER0_STACK_RECORDS;
        *branches += probed ? BUSTER_TIER0_PROBED_ALLOCA_BRANCHES : 0;
    }
    else if (kind == BUSTER_TYPED_CONVERT)
    {
        count = tier0_count_u64_convert(entries, i);
    }
    else
    {
        const uint32_t value = tier0_integer_depths[entries->depths[i] - 2];
        count = value == X86_REGISTER_RCX ? 3 : 4;
    }
    // An asm body's own branches (#1839).
    *branches += kind == BUSTER_TYPED_CALL ? tier0_count_call_branches(function, entries, i) : 0;
    return count;
}

// ---------------------------------------------------------------------------------------------------------------------
// The prologue and the epilogue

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

// The prologue's branches: a probed reservation's loop's, and a probed realignment's past a page.
static uint32_t tier0_prologue_branches(const Tier0Frame* frame)
{
    const bool probed = tier0_probes_reservation(frame->probe, frame->size, frame->alignment_log2, frame->moves);
    return (probed && frame->size >= BUSTER_TIER0_PAGE_BYTES ? 1 : 0) + (frame->probe && frame->alignment_log2 > BUSTER_TIER0_PROBE_ALIGN_TOUCH_LOG2 ? 2 : 0);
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

// A realigned frame's records after its reservation: rsp rounded down to its alignment, and with entries that move rsp
// r15 set to it, its base. Probed, a touch after the and, or past a page's alignment, tier0_emit_probed_alignment's
// loop. Out of line and cold, so that the prologue of a frame that isn't realigned keeps its code.
static __attribute__((cold, noinline)) void tier0_emit_realignment(const Tier0Frame* frame, Tier0Writer* writer)
{
    if (frame->probe && frame->alignment_log2 > BUSTER_TIER0_PROBE_ALIGN_TOUCH_LOG2)
    {
        tier0_emit_probed_alignment(frame->alignment_log2, writer);
    }
    else
    {
        tier0_put(writer, tier0_realignment(frame->alignment_log2));
        if (frame->probe)
        {
            tier0_put(writer, tier0_probe_touch());
        }
    }
    if (frame->based)
    {
        tier0_put(writer, tier0_instruction(X86_FORM_MOV_RM64_R64, X86_REGISTER_RSP, X86_REGISTER_R15, BUSTER_X86_REGISTER_DIRECT, 0, 0));
    }
}

// The prologue: with a frame pointer, rbp pushed and pointed at the push; the callee-saved registers the homes use
// pushed, the frame reserved, in a realigned frame rsp rounded down to its alignment (and with entries that move rsp,
// r15 set to it, its base), and the parameters moved from where they arrive to their homes (none for one that stays,
// or that arrives on the stack).
// An interrupt service routine's entry (#147, Tier0Function.interrupt), after its frame keeps every register: the
// direction flag cleared, as the interrupted code's may be set (LLVM's x86_intrcc's cld), then its parameters where their
// System V locations, rdi and rsi, say they arrive: the processor's frame's address (the interrupted rip's place, past rbp's
// push and the error code) and the error code. Out of line and cold, as tier0_emit_preserve is.
static __attribute__((noinline, cold)) void tier0_emit_interrupt(const Tier0Frame* frame, Tier0Writer* writer)
{
    const bool error_code = frame->interrupt == BUSTER_TIER0_INTERRUPT_ERROR_CODE;
    tier0_put(writer, tier0_instruction(X86_FORM_CLD, 0, 0, 0, 0, 0));
    tier0_put(writer, tier0_instruction(X86_FORM_LEA_R64_M, X86_REGISTER_RDI, X86_REGISTER_RBP, BUSTER_X86_MEMORY_BASE, error_code ? 16 : 8, 0));
    if (error_code)
    {
        tier0_put(writer, tier0_instruction(X86_FORM_MOV_R64_RM64, X86_REGISTER_RSI, X86_REGISTER_RBP, BUSTER_X86_MEMORY_BASE, 8, 0));
    }
}

static void tier0_emit_prologue(const Tier0Function* function, const Tier0Frame* frame, const Tier0Home* homes, const uint32_t* references, Tier0Writer* writer)
{
    if (frame->pointer)
    {
        tier0_put(writer, tier0_instruction(X86_FORM_PUSH_R64, 0, X86_REGISTER_RBP, 0, 0, 0));
        if (frame->swift_async)
        {
            const int32_t bytes = BUSTER_ABI_SWIFT_CONTEXT_FRAME_BYTES;
            // Swift's stack walker sees a tagged frame chain and the incoming context immediately below it. The
            // second saved rbp remains canonical for DWARF unwinding and the native epilogue.
            tier0_put(writer, tier0_instruction(X86_FORM_PUSH_R64, 0, X86_REGISTER_R14, 0, 0, 0));
            tier0_put(writer, tier0_instruction(X86_FORM_PUSH_R64, 0, X86_REGISTER_RBP, 0, 0, 0));
            tier0_put(writer, tier0_instruction(X86_FORM_OR_RM8_IMM8, 0, X86_REGISTER_RSP, BUSTER_X86_MEMORY_BASE, bytes + BUSTER_ABI_SWIFT_CONTEXT_FRAME_TAG_BIT / 8, 1u << (BUSTER_ABI_SWIFT_CONTEXT_FRAME_TAG_BIT % 8)));
            tier0_put(writer, tier0_instruction(X86_FORM_LEA_R64_M, X86_REGISTER_RBP, X86_REGISTER_RSP, BUSTER_X86_MEMORY_BASE, bytes, 0));
        }
        else
        {
            tier0_put(writer, tier0_instruction(X86_FORM_MOV_RM64_R64, X86_REGISTER_RSP, X86_REGISTER_RBP, BUSTER_X86_REGISTER_DIRECT, 0, 0));
        }
    }
    for (uint32_t c = 0; c < BUSTER_TIER0_CALLEE_SAVED; c += 1)
    {
        if ((frame->saved & 1u << c) != 0)
        {
            tier0_put(writer, tier0_instruction(X86_FORM_PUSH_R64, 0, tier0_callee_saved[c], 0, 0, 0));
        }
    }
    // An eh_return function's rdx and rax, which its __builtin_eh_return pops (Tier0Frame.eh_return).
    if (frame->eh_return)
    {
        tier0_put(writer, tier0_instruction(X86_FORM_PUSH_R64, 0, X86_REGISTER_RDX, 0, 0, 0));
        tier0_put(writer, tier0_instruction(X86_FORM_PUSH_R64, 0, X86_REGISTER_RAX, 0, 0, 0));
    }
    // A preserving function's general registers (#147, Tier0Frame.preserved), in their numbers' order, then its block of
    // vector and mask registers below them, before any move writes one.
    for (uint32_t r = 0; frame->preserved != 0 && r < BUSTER_TIER0_GENERAL_REGISTERS; r += 1)
    {
        if ((frame->preserved & 1u << r) != 0)
        {
            tier0_put(writer, tier0_instruction(X86_FORM_PUSH_R64, 0, (uint8_t)r, 0, 0, 0));
        }
    }
    if (frame->preserve_bytes != 0)
    {
        tier0_emit_preserve(function, frame, true, writer);
    }
    // The reservation, after every push: probed (#177), or a sub.
    if (tier0_probes_reservation(frame->probe, frame->size, frame->alignment_log2, frame->moves))
    {
        tier0_emit_probed_reservation(frame->size, writer);
    }
    else if (frame->size != 0)
    {
        const uint32_t form = tier0_immediate_form(X86_FORM_SUB_RM64_IMM8, X86_FORM_SUB_RM64_IMM32, frame->size);
        tier0_put(writer, tier0_instruction(form, 0, X86_REGISTER_RSP, 0, 0, (int32_t)frame->size));
    }
    if (frame->alignment_log2 != 0)
    {
        tier0_emit_realignment(frame, writer);
    }
    // Capture Swift's result pointer before the guard and aggregate stack copies use rax as scratch.
    const bool swift_hidden = abi_hidden_register(function->result) == BUSTER_ABI_RAX;
    if (swift_hidden && (references[0] != 0 || (function->local_flags[0] & BUSTER_TYPED_LOCAL_ADDRESS_TAKEN) != 0))
    {
        const Tier0Home home = homes[0];
        if (!home.is_register)
        {
            tier0_put(writer, tier0_instruction(X86_FORM_MOV_RM64_R64, X86_REGISTER_RAX, home.reg, home.mode, home.displacement, 0));
        }
        else if (home.reg != X86_REGISTER_RAX)
        {
            tier0_move(writer, home.reg, X86_REGISTER_RAX);
        }
    }
    // The stack protector's guard (#3558), once its place is reachable.
    if (frame->guard)
    {
        tier0_emit_guard_store(frame, writer);
    }
    if (function->incoming_variadic != 0)
    {
        // Snapshot before any parameter home move can overwrite an unnamed argument. Full unaligned baseline
        // XMM stores preserve all 128 bits without reading AL, adding branches or touching FP status/control. A variadic
        // interrupt service routine's are the interrupted code's registers, before its entry gives rdi and rsi its
        // parameters (#1447), as LLVM's x86_intrcc saves them.
        for (uint32_t general = 0; general < BUSTER_ABI_INTEGER_ARGUMENTS; general += 1)
        {
            tier0_put(writer, tier0_instruction(X86_FORM_MOV_RM64_R64, abi_integer_arguments[general], X86_REGISTER_RSP, BUSTER_X86_MEMORY_BASE,
                (int32_t)(frame->variadic_area + general * BUSTER_ABI_SLOT_BYTES), 0));
        }
        for (uint32_t vector = 0; vector < BUSTER_ABI_VECTOR_ARGUMENTS; vector += 1)
        {
            tier0_put(writer, tier0_instruction(X86_FORM_MOVUPS_XM_X, vector, X86_REGISTER_RSP, BUSTER_X86_MEMORY_BASE,
                (int32_t)(frame->variadic_area + BUSTER_ABI_SAVE_AREA_VECTOR_OFFSET + vector * BUSTER_ABI_SAVE_AREA_VECTOR_SLOT_BYTES), 0));
        }
    }
    if (frame->interrupt != 0)
    {
        tier0_emit_interrupt(frame, writer);
    }
    // Each parameter into its home: a register's moved or stored, and a register home of one on the stack loaded from its
    // incoming slot. No home is an arrival register (tier0_assign_homes), so the order doesn't matter. An aggregate's
    // parts in registers are stored in its object, each register whole; first, its bytes in stack slots that it doesn't
    // keep as its home (tier0_parameter_in_place) are copied there, through rax and xmm15, which no parameter arrives in
    // and no move to a home has written yet: a part's slot whole, or the slots of one on the stack whole. The incoming
    // slots are rsp's, or rbp's in a realigned frame (Tier0Frame.incoming_base).
    const uint8_t base = frame->incoming_base;
    const bool objects = frame->object_parameters;
    for (uint32_t p = 0; p < function->parameter_count && objects; p += 1)
    {
        if (tier0_is_object(function, p) && references[p] != 0)
        {
            const AbiLocation location = function->parameters[p];
            const int32_t incoming = (int32_t)((uint32_t)frame->incoming + location.stack_offset);
            Tier0Part parts[BUSTER_ABI_SWIFT_MAX_PARTS];
            const uint32_t count = tier0_location_parts(location, function->local_sizes[p], parts);
            for (uint32_t k = 0; k < count; k += 1)
            {
                if (parts[k].reg == BUSTER_TIER0_PART_STACK)
                {
                    const bool packed = tier0_argument_slot(location) == 4 || abi_location_flags(location) == BUSTER_ABI_FLAG_SWIFT_PAIR ||
                                        ((location.kind == BUSTER_ABI_LOCATION_STACK_PARTS || abi_swift_direct_location(location)) && parts[k].bytes == 4);
                    const bool vector = abi_swift_direct_location(location) && parts[k].bytes == 16;
                    const uint8_t reg = vector ? 15 : X86_REGISTER_RAX;
                    const uint32_t load = vector ? X86_FORM_MOVUPS_X_XM : packed ? X86_FORM_MOV_R32_RM32 : X86_FORM_MOV_R64_RM64;
                    const uint32_t store = abi_swift_direct_location(location) && parts[k].bytes <= 2 ? (parts[k].bytes == 1 ? X86_FORM_MOV_RM8_R8 : X86_FORM_MOV_RM16_R16) : vector ? X86_FORM_MOVUPS_XM_X : packed ? X86_FORM_MOV_RM32_R32 : X86_FORM_MOV_RM64_R64;
                    tier0_put(writer, tier0_instruction(load, reg, base, BUSTER_X86_MEMORY_BASE, incoming + parts[k].stack, 0));
                    tier0_put(writer, tier0_instruction(store, reg, homes[p].reg, homes[p].mode,
                                                       homes[p].displacement + parts[k].offset, 0));
                }
            }
            if (tier0_aggregate_whole(location) && !tier0_parameter_in_place(function, p))
            {
                tier0_copy(writer, homes[p].reg, homes[p].displacement, base, incoming, tier0_whole_bytes(location, function->local_sizes[p]), X86_REGISTER_RAX, 15, false);
            }
        }
    }
    for (uint32_t p = swift_hidden ? 1 : 0; p < function->parameter_count; p += 1)
    {
        const AbiLocation location = function->parameters[p];
        const uint32_t class = function->local_classes[p];
        const bool address_taken = (function->local_flags[p] & BUSTER_TYPED_LOCAL_ADDRESS_TAKEN) != 0;
        if (objects && tier0_is_object(function, p))
        {
            Tier0Part parts[BUSTER_ABI_SWIFT_MAX_PARTS];
            const uint32_t count = references[p] != 0 ? tier0_location_parts(location, function->local_sizes[p], parts) : 0;
            for (uint32_t k = 0; k < count; k += 1)
            {
                if (parts[k].reg != BUSTER_TIER0_PART_STACK)
                {
                    tier0_store_part(writer, parts[k].reg, parts[k].bytes, homes[p], parts[k].offset, abi_location_flags(location) == BUSTER_ABI_FLAG_SWIFT_PAIR || (abi_swift_direct_location(location) && parts[k].bytes <= 4));
                }
            }
        }
        else if (location.kind == BUSTER_ABI_LOCATION_STACK && homes[p].is_register)
        {
            const int32_t incoming = (int32_t)((uint32_t)frame->incoming + location.stack_offset);
            tier0_put(writer, tier0_instruction(tier0_value_load_form(class), homes[p].reg, base, BUSTER_X86_MEMORY_BASE, incoming, 0));
        }
        else if (location.kind == BUSTER_ABI_LOCATION_REGISTERS && (references[p] != 0 || address_taken))
        {
            const uint8_t arrival = location.registers[0];
            const bool floating = (arrival & BUSTER_ABI_REGISTER_VECTOR) != 0;
            const uint8_t from = (uint8_t)(arrival & 0x1f);
            const Tier0Home home = homes[p];
            if (home.is_register && home.reg != from)
            {
                tier0_move(writer, floating ? BUSTER_TIER0_XMM(home.reg) : home.reg, floating ? BUSTER_TIER0_XMM(from) : from);
            }
            else if (!home.is_register)
            {
                tier0_put(writer, tier0_instruction(tier0_store_form(class), from, home.reg, home.mode, home.displacement, 0));
            }
        }
    }
}

// How many records tier0_emit_prologue writes, without writing them: the pushes, a frame pointer's mov, the frame's sub,
// a realigned frame's and and its base's mov, an interrupt service routine's cld and parameters (tier0_emit_interrupt),
// and each parameter's move, store or load into its home (an aggregate's part stores and slot copies), after the incoming
// variadic saves (a store per argument register) when it has them. The epilogue's are tier0_count_epilogue's.
static uint32_t tier0_count_prologue(const Tier0Function* function, const Tier0Frame* frame, const Tier0Home* homes, const uint32_t* references)
{
    uint32_t count = frame->pushes + (frame->pointer ? 1 : 0) + frame->swift_async + tier0_reservation_records(frame->probe, frame->size, frame->alignment_log2, frame->moves) +
                     tier0_realignment_records(frame->probe, frame->alignment_log2) + (frame->based ? 1 : 0) + tier0_preserve_records(function, true) +
                     (frame->interrupt == 0 ? 0 : frame->interrupt == BUSTER_TIER0_INTERRUPT_ERROR_CODE ? 3 : 2) + (frame->guard ? BUSTER_TIER0_GUARD_STORE_RECORDS : 0);
    count += function->incoming_variadic != 0 ? BUSTER_ABI_INTEGER_ARGUMENTS + BUSTER_ABI_VECTOR_ARGUMENTS : 0;
    const bool objects = frame->object_parameters;
    for (uint32_t p = 0; p < function->parameter_count; p += 1)
    {
        const AbiLocation location = function->parameters[p];
        const bool address_taken = (function->local_flags[p] & BUSTER_TYPED_LOCAL_ADDRESS_TAKEN) != 0;
        const bool value = !objects || !tier0_is_object(function, p);
        const bool arrives = value && location.kind == BUSTER_ABI_LOCATION_REGISTERS && (references[p] != 0 || address_taken);
        const bool stays = homes[p].is_register && homes[p].reg == (location.registers[0] & 0x1f);
        count += value && location.kind == BUSTER_ABI_LOCATION_STACK && homes[p].is_register ? 1 : 0;
        count += arrives && !stays ? 1 : 0;
    }
    // An aggregate's: a store per part in a register, a load and a store for its part in a stack slot, and the copy of its
    // slots when it doesn't keep them.
    for (uint32_t p = 0; p < function->parameter_count && objects; p += 1)
    {
        if (tier0_is_object(function, p) && references[p] != 0)
        {
            const AbiLocation location = function->parameters[p];
            Tier0Part parts[BUSTER_ABI_SWIFT_MAX_PARTS];
            const uint32_t part_count = tier0_location_parts(location, function->local_sizes[p], parts);
            for (uint32_t k = 0; k < part_count; k += 1)
            {
                count += parts[k].reg == BUSTER_TIER0_PART_STACK ? 2 : tier0_store_records(parts[k].reg, parts[k].bytes, abi_swift_direct_location(location));
            }
            count += tier0_aggregate_whole(location) && !tier0_parameter_in_place(function, p) ? tier0_copy_records(tier0_whole_bytes(location, function->local_sizes[p]), false) : 0;
        }
    }
    return count;
}

// An aggregate result's registers (result_size) loaded from the address its RETURN leaves in rax (tier0_emit_epilogue's):
// the TEMPORARY parts' bytes copied to their red zone temporaries through rcx (no result register), the parts in other
// registers than rax, then rax's. Out of line: a function returning an aggregate in registers alone has them.
static __attribute__((noinline)) void tier0_load_result(const Tier0Function* function, Tier0Writer* writer)
{
    Tier0Part parts[BUSTER_ABI_RESULT_PARTS];
    // An x87 result's parts (a struct of a long double's) loaded from the last, so that st0 holds the first.
    const uint32_t x87 = tier0_x87_parts(function->result);
    for (uint32_t k = x87 + abi_swift_x87_results(function->result); k > 0; k -= 1)
    {
        tier0_put(writer, tier0_instruction(X86_FORM_FLD_M80, 0, X86_REGISTER_RAX, BUSTER_X86_MEMORY_BASE, abi_x87_result_offset(function->result, k - 1), 0));
    }
    if (tier0_element_x87(function->result))
    {
        // The third of three doubles into st0 (tier0_element_x87).
        tier0_put(writer, tier0_instruction(X86_FORM_FLD_M64, 0, X86_REGISTER_RAX, BUSTER_X86_MEMORY_BASE, 16, 0));
    }
    const uint32_t count = x87 == 0 ? tier0_result_parts(function->result, function->result_size, parts) : 0;
    for (uint32_t k = 0; k < count; k += 1)
    {
        if (parts[k].load == BUSTER_TIER0_PART_TEMPORARY)
        {
            tier0_copy(writer, tier0_temporary_base(writer), tier0_temporary(writer, k), X86_REGISTER_RAX, parts[k].offset, parts[k].bytes, X86_REGISTER_RCX, 0, false);
        }
    }
    for (uint32_t pass = 0; pass < 2; pass += 1)
    {
        for (uint32_t k = 0; k < count; k += 1)
        {
            if ((parts[k].reg == X86_REGISTER_RAX) == (pass == 1))
            {
                tier0_load_part(writer, parts[k], X86_REGISTER_RAX, k);
            }
        }
    }
}

// How many records tier0_load_result writes: each part's loads, and a TEMPORARY one's copy. Out of line, as it is.
static __attribute__((noinline)) uint32_t tier0_result_records(const Tier0Function* function)
{
    Tier0Part parts[BUSTER_ABI_RESULT_PARTS];
    const uint32_t x87 = tier0_x87_parts(function->result);
    const uint32_t count = x87 == 0 ? tier0_result_parts(function->result, function->result_size, parts) : 0;
    uint32_t records = x87 + abi_swift_x87_results(function->result) + (tier0_element_x87(function->result) ? 1u : 0u);
    for (uint32_t k = 0; k < count; k += 1)
    {
        records += tier0_part_records(parts[k]) + (parts[k].load == BUSTER_TIER0_PART_TEMPORARY ? tier0_copy_records(parts[k].bytes, false) : 0);
    }
    return records;
}

// Whether a dirty function's epilogue (Tier0Function.zero_upper) clears the upper state (#3335): but where its result is
// live in a ymm or zmm register (tier0_result_wide).
static bool tier0_epilogue_zeroes_upper(const Tier0Function* function)
{
    return __builtin_expect(function->zero_upper, 0) && !tier0_result_wide(function);
}

// The epilogue: a guarded frame's check of its guard (#3558, tier0_emit_guard_check); an aggregate result's registers
// loaded (tier0_load_result), or a long double's st0 from slot 0, while the frame they may be in (and what the body
// allocated) is still there; a preserving function's vector and mask registers loaded back (tier0_emit_preserve); then
// the frame released (with a frame pointer, rsp back from rbp, past what the body allocated), the saved registers popped
// (and rbp last: tier0_emit_teardown), ret.
static void tier0_emit_epilogue(const Tier0Function* function, const Tier0Entries* entries, const Tier0Frame* frame, const Tier0Home* homes, Tier0Writer* writer)
{
    // A guarded frame's check (#3558), first: every RETURN comes here, and the unwind tables find the preserve block's
    // loads and the teardown right before the ret.
    if (frame->guard)
    {
        tier0_emit_guard_check(function, frame, X86_REGISTER_R11, writer);
    }
    if (function->result_size != 0)
    {
        tier0_load_result(function, writer);
    }
    else if (frame->x87_result && entries->x87_sources != NULL && entries->x87_sources[function->count][0].form != 0)
    {
        tier0_put_x87_source(writer, entries->x87_sources[function->count][0], 0);
    }
    else if (frame->x87_result)
    {
        tier0_put(writer, tier0_memory_slot(X86_FORM_FLD_M80, frame, 0, 0));
    }
    if (function->swift_error_parameter != 0)
    {
        const Tier0Home home = homes[function->swift_error_parameter - 1];
        tier0_put(writer, tier0_instruction(X86_FORM_MOV_R64_RM64, X86_REGISTER_R12, home.reg, home.mode, home.displacement, 0));
    }
    // A preserving function's vector and mask registers loaded back (#147), none of them the result's.
    if (frame->preserve_bytes != 0)
    {
        tier0_emit_preserve(function, frame, false, writer);
    }
    // A dirty upper state cleared before the teardown (#3335), so that the unwind tables still find it right before the
    // ret, but where the result is live in a ymm or zmm register.
    if (tier0_epilogue_zeroes_upper(function))
    {
        tier0_put(writer, tier0_instruction(X86_FORM_VZEROUPPER, 0, 0, 0, 0, 0));
    }
    tier0_emit_teardown(frame, false, writer);
    // An interrupt service routine's (#147): the error code stepped over, then iretq.
    if (frame->interrupt == BUSTER_TIER0_INTERRUPT_ERROR_CODE)
    {
        tier0_put(writer, tier0_instruction(X86_FORM_ADD_RM64_IMM8, 0, X86_REGISTER_RSP, 0, 0, 8));
    }
    const uint32_t popped = (uint32_t)function->result.callee_pop_slots * BUSTER_ABI_SLOT_BYTES;
    const uint32_t form = frame->interrupt != 0 ? X86_FORM_IRETQ : popped != 0 ? X86_FORM_RET_IMM16 : X86_FORM_RET;
    tier0_put(writer, tier0_instruction(form, 0, 0, 0, 0, (int32_t)popped));
}

// How many records tier0_emit_epilogue writes, without writing them: a guarded frame's check, the result's loads
// (tier0_result_records), a preserving function's loads (tier0_preserve_records), the frame's release (an add, or with a
// frame pointer the lea or mov), the pops (tier0_count_teardown) and the ret (an interrupt service routine's iretq, after
// its add over the error code where it has one).
static uint32_t tier0_count_epilogue(const Tier0Function* function, const Tier0Frame* frame)
{
    const uint32_t records = tier0_count_teardown(frame) + 1 + tier0_preserve_records(function, false) +
                             (frame->interrupt == BUSTER_TIER0_INTERRUPT_ERROR_CODE ? 1 : 0) + (tier0_epilogue_zeroes_upper(function) ? 1 : 0) +
                             (frame->guard ? BUSTER_TIER0_GUARD_CHECK_RECORDS : 0);
    return records + (function->result_size != 0 ? tier0_result_records(function) : frame->x87_result ? 1 : 0) + (function->swift_error_parameter != 0);
}

// ---------------------------------------------------------------------------------------------------------------------
// The passes after fusion

// What a memory class's or a vector's deferred entry (tier0_memory_entry's or tier0_vector_entry's, but a call) uses of each
// stack, as tier0_deferred_uses gives it: its window, every operand it has on each stack (its shape's, the top DUP copies,
// an X86 entry's row's), so that the depths its records name from the window's keep their distances to its values' slots
// (tier0_emit_deep_deferred moves the frame's areas by the window's base); the highest depth it writes, the tops that
// tier0_memory_tops and tier0_vector_tops give at its depths; and whether it uses a stack's registers: those, or an operand
// in its register, an integer or a floating value rather than one in a slot. One that uses none (arithmetic of long
// doubles, a vector's constant) runs past the tables where it is, its records naming its slots by its own depths.
static void tier0_memory_uses(const Tier0Function* function, const Tier0Entries* entries, uint32_t i, bool* uses, uint32_t* window, int32_t* touch)
{
    const uint8_t kind = function->kinds[i];
    uint32_t operands[3] = { 0, 0, 0 };
    bool reads[3] = { false, false, false };
    if (kind == BUSTER_TYPED_X86)
    {
        const Tier0Operation* operation = &function->operations[function->values[i]];
        for (uint32_t j = 0; j < operation->operand_count; j += 1)
        {
            const uint32_t class = operation->operand_classes[j];
            operands[tier0_stack(class)] += 1;
            reads[tier0_stack(class)] |= !tier0_class_vector(class);
        }
    }
    else
    {
        // Its first operand (of its class, of the entry before it's or an address), its last (the entry before it's, but
        // a shift's absorbed constant count), and DUP's, the top of its class's stack.
        const uint8_t class = function->classes[i];
        const uint8_t operand = i > 0 ? function->classes[i - 1] : BUSTER_TYPED_CLASS_VOID;
        const Tier0Shape shape = tier0_shapes[kind];
        const uint32_t first = shape.first == BUSTER_TIER0_STACK_CLASS     ? class
                               : shape.first == BUSTER_TIER0_STACK_OPERAND ? operand
                               : shape.first == BUSTER_TIER0_STACK_INTEGER ? BUSTER_TYPED_CLASS_U64
                                                                           : BUSTER_TYPED_CLASS_VOID;
        const uint32_t classes[3] = {
            first,
            shape.last == BUSTER_TIER0_STACK_OPERAND && !tier0_int128_constant_shift(entries, i) ? operand : BUSTER_TYPED_CLASS_VOID,
            kind == BUSTER_TYPED_DUP ? class : BUSTER_TYPED_CLASS_VOID,
        };
        for (uint32_t k = 0; k < 3; k += 1)
        {
            operands[tier0_stack(classes[k])] += 1;
            reads[tier0_stack(classes[k])] |= !tier0_class_memory(classes[k]) && !tier0_class_vector(classes[k]);
        }
    }
    int32_t tops[2] = { -1, -1 };
    int32_t slot_top = -1;
    uint32_t clobbers = 0;
    bool fixed = false;
    if (tier0_vector_entry(entries, i))
    {
        tier0_vector_tops(function, entries, i, &tops[0], &tops[1], &slot_top);
    }
    else
    {
        tier0_memory_tops(function, entries, i, &tops[0], &tops[1], &slot_top, &clobbers, &fixed);
    }
    for (uint32_t s = 0; s < 2; s += 1)
    {
        window[s] = operands[s + 1];
        touch[s] = tops[s];
        uses[s] = reads[s + 1] || tops[s] >= 0;
    }
}

// What a deferred slot's emitter (but a call's) uses of each stack (0, the integer one, or 1): whether it uses its
// registers, how far below the depth it reads (its window) and the highest depth it writes, as tier0_select_deep reads a
// template's from its reach and window. `depth_count` is the function's integer depths (tier0_integer_depth_count).
static void tier0_deferred_uses(const Tier0Function* function, const Tier0Entries* entries, uint32_t i, const uint32_t* before, int32_t depth_count, bool* uses,
                                uint32_t* window, int32_t* touch)
{
    const uint32_t kind = entries->key_kinds[i];
    if (tier0_memory_function(function) && (tier0_vector_entry(entries, i) || tier0_memory_entry(entries, i)))
    {
        tier0_memory_uses(function, entries, i, uses, window, touch);
    }
    else if (kind == BUSTER_TYPED_FENCE)
    {
        // Neither stack: mfence or nothing.
    }
    else if (kind == BUSTER_TYPED_ATOMIC_RMW)
    {
        // Its address and its operand, whose registers it writes and no other.
        uses[0] = true;
        window[0] = 2;
        touch[0] = (int32_t)before[0] - 1;
    }
    else if (kind == BUSTER_TYPED_ATOMIC_CAS)
    {
        // Its expected and desired values, and its address in the register at the depth; rax it gives back.
        uses[0] = true;
        window[0] = 2;
        touch[0] = (int32_t)before[0];
    }
    else if (kind == BUSTER_TYPED_COPY)
    {
        // Its two addresses, and its scratch at the depth (an XMM register's above BUSTER_TIER0_COPY_NARROW_BYTES; a
        // move's, its pieces' from it).
        const bool wide = function->values[i] > BUSTER_TIER0_COPY_NARROW_BYTES;
        uses[0] = true;
        window[0] = 2;
        touch[0] = wide ? (int32_t)before[0] - 1 : (int32_t)before[0];
        uses[1] = wide;
        touch[1] = (int32_t)before[1] + (int32_t)tier0_copy_reach(function, i);
    }
    else if (kind == BUSTER_TYPED_CONVERT)
    {
        // A conversion between U64 and a floating class: its operand on one stack and its result on the other, and in its
        // register form the stacks' first free registers (to U64, the integer stack's next one too), where
        // tier0_u64_convert_registers chooses that form at these depths, as selection did and its emission does.
        const uint32_t to = tier0_class_floating(entries->key_classes[i]) ? 1 : 0;
        const bool registers = tier0_u64_convert_registers(to == 0, before[0], before[1], depth_count);
        uses[0] = true;
        uses[1] = true;
        window[1 - to] = 1;
        touch[0] = to == 0 ? (int32_t)before[0] + (registers ? 1 : 0) : (int32_t)before[0] - (registers ? 0 : 1);
        touch[1] = to == 0 ? (int32_t)before[1] - (registers ? 0 : 1) : (int32_t)before[1];
    }
    else
    {
        // ALLOCA, STACK_SAVE, STACK_RESTORE and FRAME_ADDRESS: an operand, a result, or both, at their depths.
        const bool operand = kind != BUSTER_TYPED_STACK_SAVE && kind != BUSTER_TYPED_FRAME_ADDRESS;
        uses[0] = true;
        window[0] = operand ? 1 : 0;
        touch[0] = operand ? (int32_t)before[0] - 1 : (int32_t)before[0];
    }
}

// Full-width depths for the cold path alone. Fusion has already folded each absorbed entry's effects into its
// consumer. An ordinary entry changes either depth by at most one upward and a few downward; a call can pop up to
// MAX_CALL_ARGUMENTS plus its indirect target. Its signed-byte delta greater than one is therefore a wrapped negative
// delta, not a push. The stream's MAX_ENTRIES bound keeps every prefix sum within int32_t. The extra element is the
// linear depth after the last entry; JUMP_VALUE reinstates its value separately at its taken exit.
_Static_assert(BUSTER_TIER0_MAX_CALL_ARGUMENTS < 255, "a call's byte effect must unwrap unambiguously");

// Inclusive prefix sum in sixteen dword lanes; the masks zero the lanes before each shift, not just the indices.
static __m512i tier0_wide_prefix(__m512i values)
{
    const __m512i lanes = _mm512_setr_epi32(0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15);
    for (uint32_t step = 1; step < 16; step *= 2)
    {
        const __m512i indices = _mm512_sub_epi32(lanes, _mm512_set1_epi32((int32_t)step));
        values = _mm512_add_epi32(values, _mm512_maskz_permutexvar_epi32((__mmask16)(0xffffu << step), indices, values));
    }
    return values;
}

// The same corrected effects, sixteen entries at a time, with masked tails. The ordinary 64-byte depth scan stays
// unchanged; only a function already sent to deep selection allocates or computes these wider columns.
static void tier0_wide_depths_vector(const Tier0Function* function, Tier0Entries* entries)
{
    const uint32_t count = function->count;
    const uint8_t* kinds = function->kinds;
    const int8_t* integer_effects = entries->integer_effects;
    const int8_t* floating_effects = entries->floating_effects;
    uint32_t* integer_depths = entries->deep_depths;
    uint32_t* floating_depths = entries->deep_floating_depths;
    int32_t integer = 0;
    int32_t floating = 0;
    const __m512i one = _mm512_set1_epi32(1);
    const __m512i wrap = _mm512_set1_epi32(256);
    for (uint32_t first = 0; first < count; first += 16)
    {
        const uint32_t remaining = count - first;
        const __mmask16 lanes = remaining >= 16 ? 0xffff : (__mmask16)((1u << remaining) - 1);
        const __m512i kind = _mm512_cvtepu8_epi32(_mm_maskz_loadu_epi8(lanes, kinds + first));
        const __mmask16 calls = _mm512_cmpeq_epi32_mask(kind, _mm512_set1_epi32(BUSTER_TYPED_CALL)) |
                               _mm512_cmpeq_epi32_mask(kind, _mm512_set1_epi32(BUSTER_TYPED_TAIL_CALL));
        __m512i integers = _mm512_cvtepi8_epi32(_mm_maskz_loadu_epi8(lanes, integer_effects + first));
        __m512i floats = _mm512_cvtepi8_epi32(_mm_maskz_loadu_epi8(lanes, floating_effects + first));
        integers = _mm512_mask_sub_epi32(integers, calls & _mm512_cmpgt_epi32_mask(integers, one), integers, wrap);
        floats = _mm512_mask_sub_epi32(floats, calls & _mm512_cmpgt_epi32_mask(floats, one), floats, wrap);
        const __m512i integer_sum = _mm512_add_epi32(tier0_wide_prefix(integers), _mm512_set1_epi32(integer));
        const __m512i floating_sum = _mm512_add_epi32(tier0_wide_prefix(floats), _mm512_set1_epi32(floating));
        _mm512_mask_storeu_epi32(integer_depths + first, lanes, _mm512_sub_epi32(integer_sum, integers));
        _mm512_mask_storeu_epi32(floating_depths + first, lanes, _mm512_sub_epi32(floating_sum, floats));
        integer = _mm_extract_epi32(_mm512_extracti32x4_epi32(integer_sum, 3), 3);
        floating = _mm_extract_epi32(_mm512_extracti32x4_epi32(floating_sum, 3), 3);
    }
    integer_depths[count] = (uint32_t)integer;
    floating_depths[count] = (uint32_t)floating;
}

// The deep entries of a function whose stacks go past the depth tables (selection's TIER0_ERROR_DEPTH): their values in
// the frame's deep slots. At each entry's start a stack's values are where its depth says, all in their registers up to
// the table's depth count (14 integer ones with a frame pointer, 15 without; 16 floating ones) and all in their slots
// past it, so that every way into a label agrees. An entry is deep on a stack where its exit (a JUMP_VALUE's at its
// target) and its start are on the two sides of that line, or where it uses the stack's registers past it or reaches
// past the table. It loads the values it reads (its window, 2 at most) from their slots into the stack's first
// registers, after storing the registers into their slots if they were there, makes its own records at that depth (the
// depth columns hold it from here on: tier0_emit_deep), stores its result into its slot, and loads the registers back
// if its exit is within the table. A call deep on either stack takes its arguments from their slots
// (tier0_emit_deep_call). Every deep entry is deferred, and counted in *deep_count. The memory classes' and the
// vectors' values keep their own slots, by their true depths, for as many depths as the stack reaches
// (Tier0Frame.memory_depths): a deep entry of theirs reads them from its window's depths, moved by the window's base
// (tier0_memory_uses). Full-width cold columns retain their true depths past 255; the byte columns only name register
// windows or representable memory depths. The frame and output arenas, not a fixed slot count, bound this path. A
// single entry whose window cannot fit still refuses.
static Tier0Error tier0_select_deep(const Tier0Function* function, Tier0Entries* entries, Tier0Frame* frame, Arena* scratch, uint32_t* deep_count)
{
    const uint32_t count = function->count;
    const uint32_t limits[2] = { (uint32_t)frame->depth_count, BUSTER_TIER0_FLOATING_DEPTHS };
    const uint8_t window_flags[2] = { BUSTER_TIER0_DEEP_INTEGER, BUSTER_TIER0_DEEP_FLOATING };
    const uint8_t spill_flags[2] = { BUSTER_TIER0_DEEP_SPILL_INTEGER, BUSTER_TIER0_DEEP_SPILL_FLOATING };
    const uint8_t fill_flags[2] = { BUSTER_TIER0_DEEP_FILL_INTEGER, BUSTER_TIER0_DEEP_FILL_FLOATING };
    entries->deep = BUSTER_ARENA_PUSH_ARRAY(scratch, uint8_t, (uint64_t)count + 1);
    entries->deep_depths = BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, (uint64_t)count + 1);
    entries->deep_floating_depths = BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, (uint64_t)count + 1);
    Tier0Error error = entries->deep != 0 && entries->deep_depths != 0 && entries->deep_floating_depths != 0 ? TIER0_OK : TIER0_ERROR_MEMORY;
    if (error == TIER0_OK)
    {
        tier0_wide_depths_vector(function, entries);
    }
    uint32_t slots[2] = { 0, 0 };
    uint32_t save_slots = 0;
    // The integer depths the stack's values take: an entry pushes one at its depth at most.
    uint32_t deepest = 0;
    for (uint32_t i = 0; i < count && error == TIER0_OK; i += 1)
    {
        const uint32_t before[2] = { entries->deep_depths[i], entries->deep_floating_depths[i] };
        deepest = before[0] + 1 > deepest ? before[0] + 1 : deepest;
        // The deferred reach helpers inspect bytes. Saturation preserves "past the register table" rather than
        // letting a wrapped zero look empty; a flagged entry replaces these with its small operand window below.
        entries->depths[i] = (uint8_t)(before[0] <= UINT8_MAX ? before[0] : UINT8_MAX);
        entries->floating_depths[i] = (uint8_t)(before[1] <= UINT8_MAX ? before[1] : UINT8_MAX);
        uint32_t flags = 0;
        uint32_t window[2] = { 0, 0 };
        if (entries->absorbed[i] == 0 && error == TIER0_OK)
        {
            const uint8_t kind = function->kinds[i];
            const uint32_t stack = tier0_stack(function->classes[i]);
            const bool jump_value = kind == BUSTER_TYPED_JUMP_VALUE;
            const uint32_t exit[2] = { entries->deep_depths[i + 1] + (jump_value && stack == 1 ? 1 : 0),
                                       entries->deep_floating_depths[i + 1] + (jump_value && stack == 2 ? 1 : 0) };
            if (kind == BUSTER_TYPED_CALL || kind == BUSTER_TYPED_TAIL_CALL)
            {
                const uint32_t call = (uint32_t)function->values[i];
                const uint32_t end = tier0_asm_result_end(function, i);
                const uint32_t after[2] = { entries->deep_depths[end], entries->deep_floating_depths[end] };
                // A tail call leaves the function: nothing after it to fill.
                const bool fills = kind == BUSTER_TYPED_CALL;
                bool aggregates = false;
                for (uint32_t a = 0; a < function->call_argument_counts[call] && function->argument_sizes != 0; a += 1)
                {
                    aggregates |= function->argument_sizes[function->call_first[call] + a] != 0;
                }
                const bool deep = before[0] > limits[0] || exit[0] > limits[0] || before[1] > limits[1] || exit[1] > limits[1] ||
                                  (aggregates && (before[0] >= limits[0] || before[1] >= limits[1]));
                if (!deep && fills)
                {
                    // The first selection used modulo-byte depths: a wrapped call can have a negative apparent
                    // prefix and an enormous save area. Only ordinary calls save registers; recompute their need.
                    const uint32_t below = exit[0] - (stack == 1 ? 1 : 0);
                    const uint32_t floating_below = exit[1] - (stack == 2 ? 1 : 0);
                    const uint32_t saved = tier0_call_saved(function, call, below);
                    const uint32_t needed = saved + floating_below;
                    save_slots = needed > save_slots ? needed : save_slots;
                }
                for (uint32_t s = 0; s < 2 && deep; s += 1)
                {
                    // An asm result group's SET_LOCAL rows are absorbed. Refill at the group's net exit, even when
                    // the primary's transient push put CALL past the line and its following SET_LOCAL came back.
                    flags |= BUSTER_TIER0_DEEP_CALL | (before[s] <= limits[s] ? spill_flags[s] : 0) | (after[s] <= limits[s] && fills ? fill_flags[s] : 0);
                    slots[s] = before[s] > slots[s] ? before[s] : slots[s];
                    slots[s] = exit[s] > slots[s] ? exit[s] : slots[s];
                }
            }
            else
            {
                bool uses[2] = { false, false };
                int32_t touch[2] = { -1, -1 };
                const uint16_t slot = tier0_slot(entries->key_kinds[i], entries->key_classes[i], entries->variants[i]);
                if (slot != BUSTER_TIER0_SLOT_DEFERRED && slot != BUSTER_TIER0_SLOT_UNSUPPORTED)
                {
                    // Its registers, or the values its window reads through its fixed registers alone (division's
                    // dividend in rax, with its divisor a local's home).
                    const Tier0TemplateInfo* info = &tier0_template_infos[slot & BUSTER_TIER0_SLOT_TEMPLATE];
                    window[0] = info->window & 3;
                    window[1] = info->window >> 2 & 3;
                    uses[0] = info->integer_reach != 0 || window[0] != 0;
                    uses[1] = info->floating_reach != 0 || window[1] != 0;
                    touch[0] = (int32_t)before[0] + info->integer_reach - 3;
                    touch[1] = (int32_t)before[1] + info->floating_reach - 3;
                }
                else
                {
                    tier0_deferred_uses(function, entries, i, before, frame->depth_count, uses, window, touch);
                }
                for (uint32_t s = 0; s < 2; s += 1)
                {
                    const bool crosses = (before[s] > limits[s]) != (exit[s] > limits[s]);
                    // A memory-only operation can use no depth register at all, but its slot still needs its
                    // true integer depth. Rebase it too when that depth no longer fits the compact column.
                    const bool wide_slot = s == 0 && before[0] > UINT8_MAX && tier0_memory_function(function) &&
                                           (tier0_vector_entry(entries, i) || tier0_memory_entry(entries, i));
                    const bool deep = crosses || wide_slot || (uses[s] && (before[s] > limits[s] || touch[s] >= (int32_t)limits[s]));
                    flags |= deep ? window_flags[s] | (before[s] <= limits[s] ? spill_flags[s] : 0) | (exit[s] <= limits[s] ? fill_flags[s] : 0) : 0;
                    slots[s] = deep && before[s] > slots[s] ? before[s] : slots[s];
                    slots[s] = deep && exit[s] > slots[s] ? exit[s] : slots[s];
                }
            }
        }
        entries->deep[i] = (uint8_t)flags;
        *deep_count += flags != 0 ? 1 : 0;
        if (flags != 0)
        {
            // Its depths, and the depths its records are made at on the stacks it is deep on: its windows'.
            entries->depths[i] = (flags & BUSTER_TIER0_DEEP_INTEGER) != 0 ? (uint8_t)window[0] : entries->depths[i];
            entries->floating_depths[i] = (flags & BUSTER_TIER0_DEEP_FLOATING) != 0 ? (uint8_t)window[1] : entries->floating_depths[i];
            if ((flags & BUSTER_TIER0_DEEP_CALL) == 0 && tier0_memory_function(function) && (tier0_vector_entry(entries, i) || tier0_memory_entry(entries, i)) &&
                tier0_slot(entries->key_kinds[i], entries->key_classes[i], entries->variants[i]) == BUSTER_TIER0_SLOT_DEFERRED)
            {
                // A memory class's or a vector's entry, whose window holds every operand (tier0_memory_uses), runs its own
                // records at its windows' depths, so its registers must be within the tables there.
                bool window_uses[2] = { false, false };
                uint32_t windows[2] = { 0, 0 };
                int32_t window_touch[2] = { -1, -1 };
                tier0_memory_uses(function, entries, i, window_uses, windows, window_touch);
                error = window_touch[0] >= (int32_t)limits[0] || window_touch[1] >= (int32_t)limits[1] ? TIER0_ERROR_DEPTH : error;
            }
            entries->words[i] |= BUSTER_TIER0_WORD_DEFERRED;
        }
    }
    if (error == TIER0_OK)
    {
        // The depth registers within the tables, which the deep entries' records keep to (never a frame pointer's rbp, or a
        // realigned frame's base, r15).
        frame->save_slots = save_slots;
        frame->deep_slots = slots[0];
        frame->deep_floating_slots = slots[1];
        frame->memory_depths = deepest;
        frame->integer_top = frame->integer_top < (int32_t)limits[0] ? frame->integer_top : (int32_t)limits[0] - 1;
        frame->floating_top = frame->floating_top < (int32_t)limits[1] ? frame->floating_top : (int32_t)limits[1] - 1;
        frame->clobbers &= (frame->pointer ? ~(1u << X86_REGISTER_RBP) : ~0u) & (frame->based ? ~(1u << X86_REGISTER_R15) : ~0u);
    }
    return error;
}

// The counts the output's columns need, after the homes: each entry's final template (a home-dependent slot's case
// for its homes) and length (a deferred entry's as its emitter counts it), and the branch records, references and
// choice requests.
typedef struct Tier0Counts Tier0Counts;
struct Tier0Counts
{
    uint32_t branches;
    uint32_t references;
    uint32_t choices;
    uint32_t ocl_cfa_count;
};

// How many records tier0_emit_deep writes for entry i, with its references and branch counted into `counts`, from what
// the emitter decides rather than by running it (tier0_count_deferred's way): the vector path's measuring.
static uint32_t tier0_count_deep(const Tier0Function* function, const Tier0Entries* entries, const Tier0Home* homes, uint32_t i, Tier0Counts* counts)
{
    const uint32_t flags = entries->deep[i];
    const Tier0DeepEntry deep = tier0_deep_entry(function, entries, i);
    uint32_t count = 0;
    count += (flags & BUSTER_TIER0_DEEP_SPILL_INTEGER) != 0 ? deep.before[0] : 0;
    count += (flags & BUSTER_TIER0_DEEP_SPILL_FLOATING) != 0 ? deep.before[1] : 0;
    count += (flags & BUSTER_TIER0_DEEP_FILL_INTEGER) != 0 ? deep.exit[0] : 0;
    count += (flags & BUSTER_TIER0_DEEP_FILL_FLOATING) != 0 ? deep.exit[1] : 0;
    if ((flags & BUSTER_TIER0_DEEP_CALL) != 0)
    {
        // Each argument's load (and its store, on the stack) with a narrow integer's extension, r11's, the hidden
        // pointer's lea, al, the call, and the result's store (or a result object's).
        const uint32_t call = (uint32_t)function->values[i];
        const uint32_t first = function->call_first[call];
        for (uint32_t a = 0; a < function->call_argument_counts[call]; a += 1)
        {
            const uint32_t class = function->argument_classes[first + a];
            const AbiLocation location = function->argument_locations[first + a];
            const uint32_t kind = location.kind;
            const uint32_t size = function->argument_sizes != 0 ? function->argument_sizes[first + a] : 0;
            const uint32_t extension = tier0_class_integer(class) && tier0_class_bytes(class) < 4 ? 1 : 0;
            if (size != 0)
            {
                uint8_t own = 0;
                uint32_t own_set = 0;
                count += tier0_aggregate_records(location, size, &own, &own_set);
                // Whole stack arguments need the address once; register/split arguments in both passes.
                Tier0Part parts[BUSTER_ABI_SWIFT_MAX_PARTS];
                count += tier0_aggregate_whole(location) ? 1 : tier0_location_parts(location, size, parts) != 0 ? 2 : 0;
            }
            else
            {
                count += kind == BUSTER_ABI_LOCATION_STACK ? 2 + extension : kind == BUSTER_ABI_LOCATION_REGISTERS ? 1 + extension : 0;
            }
        }
        const bool indirect = function->call_targets[call] == 0;
        const uint32_t object = function->call_result_objects != 0 ? function->call_result_objects[call] : 0;
        const bool stored = object != 0 && function->calls[call].result.kind == BUSTER_ABI_RESULT_REGISTERS;
        const bool tail = function->kinds[i] == BUSTER_TYPED_TAIL_CALL;
        count += indirect ? 1 : 0;
        count += object != 0 ? tier0_result_object_records(function->calls[call].result) : 0;
        count += function->call_variadic[call] ? 1 : 0;
        uint32_t references = tail && !indirect ? 1 : 0;
        count += !tail ? tier0_count_call_record(function, entries, i, &references) : tier0_tail_finish(function, entries, call);
        const Tier0AsmBody* body = tier0_call_body(function, call);
        count += body != NULL && body->result_registers != 0 ? (uint32_t)__builtin_popcount(body->result_registers) :
                 !stored && tier0_stack(function->classes[i]) != 0 ? 1u : 0u;
        count += 2 * tier0_saved_masks(entries, i);
        uint32_t integer_arguments = 0;
        uint32_t floating_arguments = 0;
        for (uint32_t a = 0; a < function->call_argument_counts[call]; a += 1)
        {
            const bool floating = tier0_class_floating(function->argument_classes[first + a]);
            integer_arguments += floating ? 0 : 1;
            floating_arguments += floating ? 1 : 0;
        }
        const uint32_t below = deep.before[0] - integer_arguments - (indirect ? 1 : 0);
        count += !tail ? tier0_snapshot_records(entries, i, below, deep.before[1] - floating_arguments, true) : 0;
        const uint32_t guard = tail ? tier0_tail_guard(function, entries, call) : 0;
        counts->references += references + guard;
        counts->branches += !tail ? tier0_count_call_branches(function, entries, i) : guard;
    }
    else
    {
        // Each window's loads and its result's store, and its own records.
        count += (flags & BUSTER_TIER0_DEEP_INTEGER) != 0 ? deep.window[0] + (deep.result[0] ? 1u : 0u) : 0;
        count += (flags & BUSTER_TIER0_DEEP_FLOATING) != 0 ? deep.window[1] + (deep.result[1] ? 1u : 0u) : 0;
        const uint16_t slot = tier0_slot(entries->key_kinds[i], entries->key_classes[i], entries->variants[i]);
        if (tier0_deep_template(slot, entries->depths[i]))
        {
            const Tier0TemplateInfo* info = &tier0_template_infos[tier0_home_case(function, homes, i, slot)];
            count += info->length;
            counts->references += info->fixup != 0xff ? 1 : 0;
            counts->branches += info->branch != 0xff ? 1 : 0;
            counts->choices += info->choice != 0xff ? 1 : 0;
        }
        else
        {
            count += tier0_count_deferred(function, entries, i, tier0_memory_function(function), &counts->references, &counts->branches);
        }
    }
    return count;
}

// The branch columns in record order, for the vector path, whose emission writes a block's deep entries' branches
// (tier0_emit_deep's) after its templates': an insertion sort, which moves only those.
static void tier0_sort_branches(uint32_t* branches, uint32_t* targets, uint32_t count)
{
    for (uint32_t k = 1; k < count; k += 1)
    {
        const uint32_t branch = branches[k];
        const uint32_t target = targets[k];
        uint32_t j = k;
        while (j > 0 && branches[j - 1] > branch)
        {
            branches[j] = branches[j - 1];
            targets[j] = targets[j - 1];
            j -= 1;
        }
        branches[j] = branch;
        targets[j] = target;
    }
}

// The next of the columns one push holds, `bytes` of them at `*offset` from its start, which then moves past them; 0 if
// the push failed (base 0). A body's columns take a push or two this way, not one each: each push cost Tier 0 about 10
// cycles, about 250 a body in all (#2874).
static void* tier0_column(uint8_t* base, uint64_t* offset, uint64_t bytes)
{
    void* column = base != 0 ? base + *offset : 0;
    *offset += bytes;
    return column;
}

// `bytes` rounded up to a cache line: where the next column of a push starts.
static uint64_t tier0_column_bytes(uint64_t bytes)
{
    return (bytes + 63) & ~(uint64_t)63;
}

// The output's columns, pushed from `output`: room for the records and, past them, the vector expansion's last store;
// and the entries' first records (`entries` of them and the epilogue's) when asked for (`positions` not null).
static bool tier0_push_output(Tier0Code* code, Arena* output, uint64_t records, Tier0Counts counts, const uint32_t* positions, uint32_t entries)
{
    // Both position passes accumulate in 64 bits. Refuse before allocation or publication when the record IDs,
    // including the vector emitter's padding, would wrap; narrowed scratch positions are never consumed then.
    bool room = records <= UINT32_MAX - BUSTER_TIER0_TEMPLATE_RECORDS;
    if (room)
    {
        // The columns in one push (tier0_column), each 8-byte aligned (LinkReference's addend).
        const uint64_t record_bytes = (records + BUSTER_TIER0_TEMPLATE_RECORDS) * sizeof(X86Instruction);
        // #892: 8 past the last branch — the vector emitter's compressed stores write whole vectors.
        const uint64_t branch_bytes = ((((uint64_t)counts.branches + 8) * sizeof(uint32_t)) + 7) & ~(uint64_t)7;
        const uint64_t reference_bytes = ((uint64_t)counts.references + 1) * sizeof(LinkReference);
        const uint64_t entry_bytes = positions != 0 ? ((uint64_t)entries + 1) * sizeof(uint32_t) : 0;
        _Static_assert(sizeof(X86Instruction) % 8 == 0 && sizeof(LinkReference) % 8 == 0 && _Alignof(LinkReference) <= 8, "each column 8-byte aligned in the push");
        uint8_t* base = arena_push(output, record_bytes + 2 * branch_bytes + reference_bytes + entry_bytes, 64);
        uint64_t offset = 0;
        code->records = tier0_column(base, &offset, record_bytes);
        code->branches = tier0_column(base, &offset, branch_bytes);
        code->targets = tier0_column(base, &offset, branch_bytes);
        code->references = tier0_column(base, &offset, reference_bytes);
        // The entries' positions are final once measured: emission writes each entry's records from its position.
        code->entry_records = positions != 0 ? tier0_column(base, &offset, entry_bytes) : 0;
        code->count = (uint32_t)records;
        code->entry_count = positions != 0 ? entries : 0;
        room = code->records != 0 && code->branches != 0 && code->targets != 0 && code->references != 0 && (positions == 0 || code->entry_records != 0);
        if (room && positions != 0)
        {
            memcpy(code->entry_records, positions, ((uint64_t)entries + 1) * sizeof(uint32_t));
        }
    }
    return room;
}

// A CHOICE record's context: whether its rm is a register (and rax), inc and dec allowed, and the flags live after it.
static uint16_t tier0_choice_context(const X86Instruction* record, uint8_t live)
{
    const bool reg = record->mode == BUSTER_X86_REGISTER_DIRECT;
    uint32_t context = tier0_inc_dec | live;
    context |= reg ? BUSTER_X86_CONTEXT_REGISTER : 0;
    context |= reg && record->rm == X86_REGISTER_RAX ? BUSTER_X86_CONTEXT_ACCUMULATOR : 0;
    return (uint16_t)context;
}

// Tier0Function.choice_requests: the requests copied into the code (from `output`), each with its record before the
// choice rewrites it. Returns false without room. Out of line and cold: a compile without the request runs none of it.
static __attribute__((cold, noinline)) bool tier0_copy_choices(Tier0Code* code, Arena* output, const Tier0Choices* choices)
{
    const uint32_t count = choices->count;
    code->choice_records = BUSTER_ARENA_PUSH_ARRAY(output, X86Instruction, (uint64_t)count + 1);
    code->choice_rows = BUSTER_ARENA_PUSH_ARRAY(output, uint16_t, (uint64_t)count + 1);
    code->choice_values = BUSTER_ARENA_PUSH_ARRAY(output, int64_t, (uint64_t)count + 1);
    code->choice_contexts = BUSTER_ARENA_PUSH_ARRAY(output, uint16_t, (uint64_t)count + 1);
    const bool room = code->choice_records != 0 && code->choice_rows != 0 && code->choice_values != 0 && code->choice_contexts != 0;
    for (uint32_t q = 0; room && q < count; q += 1)
    {
        code->choice_records[q] = code->records[choices->records[q]];
    }
    if (room)
    {
        memcpy(code->choice_rows, choices->rows, (uint64_t)count * sizeof(uint16_t));
        memcpy(code->choice_values, choices->values, (uint64_t)count * sizeof(int64_t));
        memcpy(code->choice_contexts, choices->contexts, (uint64_t)count * sizeof(uint16_t));
        code->choice_count = count;
    }
    return room;
}

// Every form's shape (BUSTER_TIER0_SHAPE_*). Returns false for an immediate past 8 bytes.
static bool tier0_build_choice_shapes(void)
{
    bool valid = true;
    for (uint32_t form = 0; form < X86_FORM_COUNT; form += 1)
    {
        const X86FormDescription* description = x86_form_description(form);
        const uint32_t syntax = description->syntax;
        valid &= description->immediate_bytes <= 8;
        uint32_t shape = description->immediate_bytes & BUSTER_TIER0_SHAPE_BYTES;
        shape |= syntax == X86_SYNTAX_ACC_IMM || syntax == X86_SYNTAX_IMM ? BUSTER_TIER0_SHAPE_CLEAR : 0;
        shape |= syntax == X86_SYNTAX_RM_REG ? BUSTER_TIER0_SHAPE_TWICE : 0;
        tier0_choice_shapes[form] = (uint8_t)shape;
    }
    return valid;
}


// The per-entry columns, from the scratch arena.
static bool tier0_push_entries(Tier0Entries* entries, Arena* scratch, uint32_t count)
{
    const uint64_t padded = (uint64_t)count + 64;
    // The fourteen columns in one push, each from a cache line: nine of bytes, the templates' 16 bits, three of 32 bits
    // and the words.
    const uint64_t bytes = tier0_column_bytes(padded);
    const uint64_t halves = tier0_column_bytes(2 * padded);
    const uint64_t dwords = tier0_column_bytes(4 * padded);
    const uint64_t qwords = tier0_column_bytes(8 * padded);
    uint8_t* base = arena_push(scratch, 9 * bytes + halves + 3 * dwords + qwords, 64);
    uint64_t offset = 0;
    entries->key_kinds = tier0_column(base, &offset, bytes);
    entries->key_classes = tier0_column(base, &offset, bytes);
    entries->variants = tier0_column(base, &offset, bytes);
    entries->absorbed = tier0_column(base, &offset, bytes);
    entries->integer_effects = tier0_column(base, &offset, bytes);
    entries->floating_effects = tier0_column(base, &offset, bytes);
    entries->depths = tier0_column(base, &offset, bytes);
    entries->floating_depths = tier0_column(base, &offset, bytes);
    entries->accesses = tier0_column(base, &offset, bytes);
    entries->templates = tier0_column(base, &offset, halves);
    entries->lengths = tier0_column(base, &offset, dwords);
    entries->positions = tier0_column(base, &offset, dwords);
    entries->deferred_entries = tier0_column(base, &offset, dwords);
    entries->words = tier0_column(base, &offset, qwords);
    entries->deferred_count = 0;
    entries->deferred_references = 0;
    entries->deep = 0;
    entries->deep_depths = 0;
    entries->deep_floating_depths = 0;
    entries->mask_depths = 0;
    entries->mask_top = 0;
    entries->snapshot_words = 0;
    entries->snapshot_depths = 0;
    entries->snapshot = false;
    entries->labels = 0;
    entries->x87_sources = 0;
    entries->direct = 0;
    entries->call_slots = 0;
    return entries->words != 0 && entries->key_kinds != 0 && entries->key_classes != 0 && entries->variants != 0 && entries->absorbed != 0 && entries->integer_effects != 0 &&
           entries->floating_effects != 0 && entries->depths != 0 && entries->floating_depths != 0 && entries->templates != 0 && entries->lengths != 0 &&
           entries->positions != 0 && entries->deferred_entries != 0 && entries->accesses != 0;
}

static uint32_t tier0_select_vector(const Tier0Function* function, Tier0Entries* entries, Tier0Frame* frame, Tier0Error* error);
static Tier0Counts tier0_measure_vector(const Tier0Function* function, Tier0Entries* entries, const Tier0Home* homes, uint32_t prologue, bool memory);
static bool tier0_call_memo_function(const Tier0Function* function, const Tier0Entries* entries, const Tier0Frame* frame);
static void tier0_emit_vector(const Tier0Function* function, const Tier0Entries* entries, const Tier0Frame* frame, const Tier0Home* homes, const uint32_t* references,
                              Tier0Code* code, Tier0Choices* choices);

// Each request's chosen form applied to its record (x86_choice_instruction's, with the fixup flag kept): its record
// from its shape (one byte) rather than its description, on the record's two 8-byte halves (the immediate and the
// displacement; the operands, the form, vvvv and the decorations) rather than its fields, without a branch: the form
// with the fixup flag kept, the operands cleared or the destination taken twice, and the immediate's field (and a
// 64-bit immediate's high half in the displacement); a request whose form is X86_FORM_NONE keeps its record.
static void tier0_apply_choices_vector(X86Instruction* records, const Tier0Choices* choices)
{
    _Static_assert(offsetof(X86Instruction, displacement) == 4 && offsetof(X86Instruction, reg) == 8 && offsetof(X86Instruction, form) == 12,
                   "a record's halves: immediate and displacement; reg, rm, index, mode, form, vvvv and decorations");
    const uint32_t* indices = choices->records;
    const uint16_t* forms = choices->forms;
    const int64_t* values = choices->values;
    const uint32_t count = choices->count;
    uint8_t* bytes_of = (uint8_t*)records;
    for (uint32_t q = 0; q < count; q += 1)
    {
        uint8_t* record = bytes_of + (uint64_t)indices[q] * sizeof(X86Instruction);
        uint64_t low = 0;
        uint64_t high = 0;
        memcpy(&low, record, sizeof(low));
        memcpy(&high, record + 8, sizeof(high));
        const uint32_t form = forms[q];
        const uint32_t shape = tier0_choice_shapes[form];
        const uint64_t value = (uint64_t)values[q];
        const uint32_t bytes = shape & BUSTER_TIER0_SHAPE_BYTES;
        const bool clear = (shape & BUSTER_TIER0_SHAPE_CLEAR) != 0;
        const bool twice = (shape & BUSTER_TIER0_SHAPE_TWICE) != 0;
        const uint32_t shift = (bytes >= 4 ? 32 : 64 - 8 * bytes) & 63;
        // #892: the selects read as ?: but clang emitted branches for them; masks keep the row branch-free.
        const uint64_t has_bytes = -(uint64_t)(bytes != 0);
        const uint64_t immediate = (uint32_t)((int64_t)(value << shift) >> shift) & has_bytes;
        const uint64_t displacement = (value >> 32 & -(uint64_t)(bytes == 8)) | (low >> 32 & -(uint64_t)(bytes != 8) & -(uint64_t)!clear);
        const uint64_t operands = high & 0xffffffffull;
        const uint64_t swapped = (operands & ~0xffull) | (operands >> 8 & 0xff);
        const uint64_t chosen_operands = (operands ^ ((operands ^ swapped) & -(uint64_t)twice)) & -(uint64_t)!clear;
        const uint64_t chosen_form = form | (high >> 32 & BUSTER_X86_FORM_FIXUP);
        const uint64_t chosen_low = immediate | displacement << 32;
        const uint64_t chosen_high = chosen_operands | chosen_form << 32 | (high & 0xffff000000000000ull);
        const uint64_t apply = -(uint64_t)(form != X86_FORM_NONE);
        low = (low & ~apply) | (chosen_low & apply);
        high = (high & ~apply) | (chosen_high & apply);
        memcpy(record, &low, sizeof(low));
        memcpy(record + 8, &high, sizeof(high));
    }
}

// The segment overrides (#1447) of a function that has them (Tier0Function.segments), one per entry (`segments`: 0, or
// BUSTER_TYPED_SEGMENT_FS, _GS or _SS on a LOAD, STORE, SET, ATOMIC_RMW or ATOMIC_CAS), on its records once the forms are
// chosen: each memory operand of a marked entry's records (from its first to the next one's, Tier0Entries.positions)
// takes the override, but the frame's own (based on rsp, the frame's base or the incoming arguments' base), RIP-relative
// ones and lea's. A marked access's address is in a register: LOAD's, STORE's and SET's templates take it from their
// depths ([R1], [R2 + R1 * 2^s], [R1 + K]), never from a home or a constant, and their deferred and deep forms (the
// memory classes', vectors' and masks') read and write their values through the frame's slots, which the frame's
// registers base; ATOMIC_RMW's xchg or lock xadd takes it from its depth, and ATOMIC_CAS's lock cmpxchg from a register
// its local's home is read into. A shared scalar pass, which the vector path runs too: such a function is rare, and only
// its marked entries' records are read. False where a record's form has no form with SS's override (x86_form_has_segment:
// APX's EVEX forms, which Tier 0 doesn't select), whose record keeps none.
static bool tier0_apply_segments(X86Instruction* records, const uint32_t* positions, uint32_t count, const uint8_t* segments, const Tier0Frame* frame)
{
    bool valid = true;
    for (uint32_t i = 0; i < count; i += 1)
    {
        const uint32_t segment = segments[i] & 3u;
        for (uint32_t r = segment != 0 ? positions[i] : positions[i + 1]; r < positions[i + 1]; r += 1)
        {
            X86Instruction* record = records + r;
            const uint32_t form = record->form & BUSTER_X86_FORM_NUMBER;
            const uint8_t mode = record->mode;
            const bool memory = (mode & BUSTER_X86_MODE_MEMORY) != 0 && (mode & BUSTER_X86_MODE_RIP) == 0;
            const bool slot = (mode & BUSTER_X86_MODE_BASE) != 0 &&
                              (record->rm == X86_REGISTER_RSP || record->rm == frame->base || record->rm == frame->incoming_base);
            const bool address = form == X86_FORM_LEA_R64_M || form == X86_FORM_LEA_R32_M || form == X86_FORM_LEA_R16_M;
            if (memory && !slot && !address && form < X86_FORM_COUNT)
            {
                const bool has = x86_form_has_segment(form, segment);
                valid = valid && has;
                record->form = has ? (uint16_t)(record->form + segment * X86_FORM_COUNT) : record->form;
            }
        }
    }
    return valid;
}

// The code's asm label columns (#1839, Tier0Code.asm_label_records and asm_label_names): `count` labels, the bodies'
// in order, each record UINT32_MAX until its body's call record is written (a label whose body isn't emitted stays one,
// which the emission refuses), and each name its body's. Out of line and cold: few functions have them.
static __attribute__((noinline, cold)) bool tier0_push_asm_labels(const Tier0Function* function, uint32_t count, Arena* output, Tier0Code* code)
{
    uint32_t* records = BUSTER_ARENA_PUSH_ARRAY(output, uint32_t, count);
    uint32_t* names = BUSTER_ARENA_PUSH_ARRAY(output, uint32_t, count);
    const bool room = records != 0 && names != 0;
    uint32_t at = 0;
    for (uint32_t b = 0; room && b < function->asm_body_count; b += 1)
    {
        for (uint32_t k = 0; k < function->asm_bodies[b].label_count; k += 1)
        {
            records[at] = UINT32_MAX;
            names[at] = function->asm_bodies[b].label_names[k];
            at += 1;
        }
    }
    code->asm_label_records = room ? records : 0;
    code->asm_label_names = room ? names : 0;
    code->asm_label_count = room ? count : 0;
    return room;
}

// What follows the front once the fusion and the depths are in the entries' columns: selection, the references' count,
// the homes and the frame, measuring and positions (measuring sums them), the output, emission and the immediates'
// choice (x86_choose_forms). Whether asm goto body call entry i (Tier0AsmBody.exits, #2351) may branch straight to its
// labels: nothing runs after its row (no value under its arguments on any stack, none of them a deep entry's), and the
// statement's dispatch follows it as the lowering writes it, none of its entries a label.
static bool tier0_asm_dispatch(const Tier0Function* function, const Tier0Entries* entries, uint32_t i, const Tier0AsmBody* body)
{
    const uint32_t call = (uint32_t)function->values[i];
    const uint32_t first = function->call_first[call];
    uint32_t integer = 0;
    uint32_t floating = 0;
    for (uint32_t a = 0; a < function->call_argument_counts[call]; a += 1)
    {
        const bool is_floating = tier0_class_floating(function->argument_classes[first + a]);
        integer += is_floating ? 0 : 1;
        floating += is_floating ? 1 : 0;
    }
    const uint32_t labels = body->goto_labels;
    const uint64_t last = (uint64_t)i + 1 + 4 * (uint64_t)labels;
    bool valid = function->classes[i] == BUSTER_TYPED_CLASS_I32 && entries->depths[i] == integer && entries->floating_depths[i] == floating &&
                 (entries->mask_depths == 0 || entries->mask_depths[i] == 0) && (entries->deep == 0 || entries->deep[i] == 0) && last < function->count &&
                 function->kinds[i + 1] == BUSTER_TYPED_SET_LOCAL && function->classes[i + 1] == BUSTER_TYPED_CLASS_I32;
    const uint64_t temporary = valid ? function->values[i + 1] : 0;
    for (uint32_t l = 0; valid && l < labels; l += 1)
    {
        const uint32_t e = i + 2 + 4 * l;
        valid = function->kinds[e] == BUSTER_TYPED_LOCAL && function->values[e] == temporary && function->kinds[e + 1] == BUSTER_TYPED_CONST &&
                function->values[e + 1] == (uint64_t)l + 1 && function->kinds[e + 2] == BUSTER_TYPED_EQ && function->kinds[e + 3] == BUSTER_TYPED_BRANCH_TRUE &&
                function->values[e + 3] <= function->count;
        for (uint32_t k = 0; valid && k < 4; k += 1)
        {
            valid = function->classes[e + k] == BUSTER_TYPED_CLASS_I32;
        }
    }
    for (uint32_t e = i + 1; valid && e <= last; e += 1)
    {
        valid = !tier0_label(entries->labels, e);
    }
    return valid;
}

// The asm goto bodies that branch straight to their labels (#2351, Tier0AsmBody.exits): each such call row marked in
// Tier0Entries.direct, and its dispatch absorbed, so that it writes no record on either path. Out of line and cold: few
// functions have them.
static __attribute__((noinline, cold)) Tier0Error tier0_asm_direct(const Tier0Function* function, Tier0Entries* entries, Arena* scratch)
{
    Tier0Error error = TIER0_OK;
    for (uint32_t i = 0; error == TIER0_OK && i < function->count; i += 1)
    {
        const bool row = function->kinds[i] == BUSTER_TYPED_CALL && entries->absorbed[i] == 0 && function->values[i] < function->call_count;
        const Tier0AsmBody* body = row ? tier0_call_body(function, (uint32_t)function->values[i]) : 0;
        if (body != NULL && body->result_registers != 0)
        {
            const uint32_t last = tier0_asm_result_group(function, i, body);
            error = last != UINT32_MAX ? TIER0_OK : TIER0_ERROR_INVALID;
            for (uint32_t e = i + 1; error == TIER0_OK && e <= last; e += 1)
            {
                if (entries->labels != NULL && tier0_label(entries->labels, e))
                {
                    error = TIER0_ERROR_INVALID;
                }
                else
                {
                    entries->absorbed[e] = 1;
                    entries->templates[e] = BUSTER_TIER0_ENTRY_ABSORBED;
                    entries->words[e] = BUSTER_TIER0_WORD_ABSORBED | BUSTER_TIER0_WORD_NO_HOLES;
                }
            }
        }
        else if (body != 0 && body->exits != 0 && entries->labels != 0 && tier0_asm_dispatch(function, entries, i, body))
        {
            const uint64_t words = (uint64_t)function->count / 64 + 1;
            if (entries->direct == 0)
            {
                entries->direct = BUSTER_ARENA_PUSH_ARRAY(scratch, uint64_t, words);
                error = entries->direct != 0 ? TIER0_OK : TIER0_ERROR_MEMORY;
                if (error == TIER0_OK)
                {
                    memset(entries->direct, 0, words * sizeof(uint64_t));
                }
            }
            if (error == TIER0_OK)
            {
                entries->direct[i >> 6] |= 1ull << (i & 63);
                const uint32_t last = i + 1 + 4 * body->goto_labels;
                for (uint32_t e = i + 1; e <= last; e += 1)
                {
                    entries->absorbed[e] = 1;
                    entries->templates[e] = BUSTER_TIER0_ENTRY_ABSORBED;
                    entries->words[e] = BUSTER_TIER0_WORD_ABSORBED | BUSTER_TIER0_WORD_NO_HOLES;
                }
            }
        }
    }
    return error;
}

// The references of the direct asm goto bodies' absorbed dispatches (tier0_asm_direct) taken from their exits'
// temporaries, each the SET_LOCAL's and a LOCAL per label: one no other entry reads then takes no home, nor a
// callee-saved register's save.
static __attribute__((noinline, cold)) void tier0_direct_references(const Tier0Function* function, const Tier0Entries* entries, uint32_t* references)
{
    for (uint32_t i = 0; i < function->count; i += 1)
    {
        if (tier0_direct(entries, i))
        {
            const Tier0AsmBody* body = tier0_call_body(function, (uint32_t)function->values[i]);
            const uint64_t temporary = function->values[i + 1];
            const uint32_t taken = 1 + body->goto_labels;
            references[temporary] -= references[temporary] >= taken ? taken : references[temporary];
        }
    }
}

// The private memory-class slot named by an undecorated x87 transfer, or NONE. These slots have no address in the
// typed stream: user objects, outgoing arguments and conversion scratch storage are outside this exact range.
static uint32_t tier0_x87_transfer_slot(const X86Instruction* record, const Tier0Frame* frame)
{
    const int64_t displacement = (int64_t)record->displacement - ((int64_t)frame->memory_area + frame->bias);
    const uint32_t depths = frame->memory_depths > BUSTER_TIER0_INTEGER_DEPTHS ? frame->memory_depths : BUSTER_TIER0_INTEGER_DEPTHS;
    const bool slot = record->mode == BUSTER_X86_MEMORY_BASE && record->rm == frame->base && displacement >= 0 &&
                      displacement < (int64_t)depths * BUSTER_TIER0_MEMORY_SLOT_BYTES &&
                      (displacement & (BUSTER_TIER0_MEMORY_SLOT_BYTES - 1)) == 0;
    return slot ? (uint32_t)(displacement / BUSTER_TIER0_MEMORY_SLOT_BYTES) : BUSTER_X87_TRANSFER_NONE;
}

// A typed value's private spill generation, identified by its FSTP record, is eligible only after its last typed
// consumer proves that exactly one FLD read it. DUP and kept stores therefore retain homes when another use follows.
// Labels, calls, control flow and unrecognized memory classes discard the unfinished lifetimes. Deep functions keep
// their established emission: their byte depths name a moving window rather than a physical memory-class slot.
//
static __attribute__((noinline)) void tier0_x87_transfers(const Tier0Function* function, const Tier0Entries* entries, const Tier0Frame* frame, Tier0Code* code, const uint8_t* accesses, Arena* scratch)
{
    const uint64_t mark = scratch->length;
    const uint32_t count = code->count;
    const uint32_t entry_count = function->count;
    const uint32_t depths = frame->memory_depths > BUSTER_TIER0_INTEGER_DEPTHS ? frame->memory_depths : BUSTER_TIER0_INTEGER_DEPTHS;
    X86Instruction* const records = code->records;
    const uint32_t* const positions = entries->positions;
    // Tokens and slots share the all-ones sentinel. Annotations and the count+1 boundaries start clear.
    const uint64_t words = (uint64_t)count + depths;
    uint32_t* tokens = arena_push(scratch, words * sizeof(*tokens) + (uint64_t)count * 2 + 1, _Alignof(uint32_t));
    if (tokens != NULL)
    {
        uint32_t* const slots = tokens + count;
        uint8_t* const annotations = (uint8_t*)(tokens + words);
        uint8_t* const boundaries = annotations + count;
        bool has_store = false;
        memset(tokens, 0xff, words * sizeof(*tokens));
        // The upper bits of a store annotation count reloads, saturating at two. Its low bits are
        // the published store/reload tags, so no separate per-record use column is needed.
        enum { read_once = 4, read_twice = 8 };
        memset(annotations, 0, (uint64_t)count * 2 + 1);
        boundaries[0] = BUSTER_X87_TRANSFER_BOUNDARY | BUSTER_X87_TRANSFER_CUT;
        boundaries[count] = BUSTER_X87_TRANSFER_BOUNDARY | BUSTER_X87_TRANSFER_CUT;
        for (uint32_t i = 0; i < entry_count; i += 1)
        {
            const uint32_t first = positions[i];
            const uint32_t end = positions[i + 1];
            const uint32_t kind = entries->key_kinds[i];
            const uint32_t class = entries->key_classes[i];
            const uint32_t depth = entries->depths[i];
            const bool label = entries->labels != 0 && tier0_label(entries->labels, i);
            const bool cut = kind == BUSTER_TYPED_CALL || kind >= BUSTER_TYPED_BRANCH_FALSE || class >= BUSTER_TYPED_CLASS_I128 || (accesses != NULL && accesses[i] != 0);
            boundaries[first] |= BUSTER_X87_TRANSFER_BOUNDARY | (label || cut ? BUSTER_X87_TRANSFER_CUT : 0);
            boundaries[end] |= BUSTER_X87_TRANSFER_BOUNDARY | (cut ? BUSTER_X87_TRANSFER_CUT : 0);
            if (label || cut)
            {
                memset(slots, 0xff, (uint64_t)depths * sizeof(uint32_t));
            }
            const bool from_x87 = kind == BUSTER_TYPED_CONVERT && entries->variants[i] == BUSTER_TYPED_CLASS_F80;
            const bool x87 = class == BUSTER_TYPED_CLASS_F80 || from_x87;
            if (!cut && x87 && entries->absorbed[i] == 0)
            {
                const bool binary = (kind >= BUSTER_TYPED_ADD && kind <= BUSTER_TYPED_DIV) || (kind >= BUSTER_TYPED_EQ && kind <= BUSTER_TYPED_GE);
                const bool unary = kind == BUSTER_TYPED_NEG || kind == BUSTER_TYPED_STORE || kind == BUSTER_TYPED_SET || kind == BUSTER_TYPED_SET_LOCAL ||
                                   kind == BUSTER_TYPED_DISCARD || (from_x87 && class != BUSTER_TYPED_CLASS_F80);
                const uint32_t consumed = binary ? 2 : unary ? 1 : 0;
                uint32_t previous[2] = { BUSTER_X87_TRANSFER_NONE, BUSTER_X87_TRANSFER_NONE };
                for (uint32_t k = 0; k < consumed; k += 1)
                {
                    previous[k] = depth > k && depth - 1 - k < depths ? slots[depth - 1 - k] : BUSTER_X87_TRANSFER_NONE;
                }
                if (kind == BUSTER_TYPED_CONST && depth < depths)
                {
                    slots[depth] = BUSTER_X87_TRANSFER_NONE;
                }
                for (uint32_t r = first; r < end; r += 1)
                {
                    const uint32_t form = records[r].form;
                    const uint32_t slot = form == X86_FORM_FLD_M80 || form == X86_FORM_FSTP_M80 ? tier0_x87_transfer_slot(&records[r], frame) : BUSTER_X87_TRANSFER_NONE;
                    if (slot != BUSTER_X87_TRANSFER_NONE && form == X86_FORM_FLD_M80)
                    {
                        const uint32_t token = slots[slot];
                        if (token != BUSTER_X87_TRANSFER_NONE)
                        {
                            tokens[r] = token;
                            annotations[r] = BUSTER_X87_TRANSFER_RELOAD;
                            annotations[token] += (annotations[token] & read_twice) == 0 ? read_once : 0;
                        }
                    }
                    else if (slot != BUSTER_X87_TRANSFER_NONE)
                    {
                        tokens[r] = r;
                        slots[slot] = r;
                    }
                }
                for (uint32_t k = 0; k < consumed; k += 1)
                {
                    const uint32_t token = previous[k];
                    if (token != BUSTER_X87_TRANSFER_NONE)
                    {
                        const uint8_t reads = annotations[token] & (read_once | read_twice);
                        const bool single = reads == read_once;
                        annotations[token] = reads | (single ? BUSTER_X87_TRANSFER_STORE : 0);
                        has_store |= single;
                        const uint32_t slot = depth - 1 - k;
                        slots[slot] = slots[slot] == token ? BUSTER_X87_TRANSFER_NONE : slots[slot];
                    }
                }
            }
        }
        if (has_store)
        {
            (void)x87_transfer_records(records, count, tokens, annotations, boundaries);
        }
    }
    arena_pop_to(scratch, mark);
}

// Follow a constant through straight-line leaves to the instruction that consumes its stack slot.
// Kept locals, DUP, control edges and deep stack windows require the original ten bytes in a home.
static uint32_t tier0_x87_literal_consumer(const Tier0Function* function, const Tier0Entries* entries, uint32_t definition, uint32_t* operand)
{
    const uint32_t count = function->count;
    const uint32_t slot = entries->depths[definition];
    uint32_t consumer = definition;
    for (uint32_t i = definition + 1; entries->deep == NULL && i < count && i - definition <= BUSTER_X87_TRANSFER_RECORDS; i += 1)
    {
        if (entries->labels == NULL || tier0_label(entries->labels, i) || entries->absorbed[i] != 0)
        {
            break;
        }
        const uint32_t kind = entries->key_kinds[i];
        const uint32_t class = entries->key_classes[i];
        const uint32_t depth = entries->depths[i];
        const bool binary = (kind >= BUSTER_TYPED_ADD && kind <= BUSTER_TYPED_DIV) || (kind >= BUSTER_TYPED_EQ && kind <= BUSTER_TYPED_GE);
        const bool unary = kind == BUSTER_TYPED_NEG || kind == BUSTER_TYPED_STORE || kind == BUSTER_TYPED_SET || kind == BUSTER_TYPED_SET_LOCAL;
        const bool converts = kind == BUSTER_TYPED_CONVERT && entries->variants[i] == BUSTER_TYPED_CLASS_F80 && class != BUSTER_TYPED_CLASS_F80;
        const uint32_t consumed = class == BUSTER_TYPED_CLASS_F80 && binary ? 2 : (class == BUSTER_TYPED_CLASS_F80 && unary) || converts ? 1 : 0;
        if (depth > slot && depth - slot <= consumed)
        {
            *operand = depth - 1 - slot;
            consumer = i;
            break;
        }
        // A literal leaf's only return enters the epilogue by fallthrough. Other returns share slot zero.
        if (definition == 0 && count == 2 && kind == BUSTER_TYPED_RETURN && class == BUSTER_TYPED_CLASS_F80)
        {
            consumer = count;
            break;
        }
        const bool leaf = kind >= BUSTER_TYPED_CONST && kind <= BUSTER_TYPED_GLOBAL_ADDRESS;
        if (!leaf && !(kind == BUSTER_TYPED_LOAD && depth > slot + 1))
        {
            break;
        }
    }
    return consumer;
}

// List F80 constant entries by mask. Each contributes at most one literal and one reference.
// The unit pool interns the final bytes across all bodies. A use spanning an unproven lifetime
// gets a nonwaiting 16-byte copy at its definition, including the zeroed private-slot padding.
static bool tier0_x87_literals(const Tier0Function* function, Tier0Entries* entries, Tier0Code* code, Arena* scratch, Arena* output)
{
    const uint32_t count = function->count;
    const uint32_t blocks = (count + 63) / 64;
    uint64_t* masks = BUSTER_ARENA_PUSH_ARRAY(scratch, uint64_t, blocks);
    uint32_t constants = 0;
    for (uint32_t b = 0; masks != NULL && b < blocks; b += 1)
    {
        const uint32_t first = b * 64;
        const uint32_t left = count - first;
        const __mmask64 lanes = left >= 64 ? UINT64_MAX : (UINT64_C(1) << left) - 1;
        const __m512i kinds = _mm512_maskz_loadu_epi8(lanes, function->kinds + first);
        const __m512i classes = _mm512_maskz_loadu_epi8(lanes, function->classes + first);
        masks[b] = _mm512_cmpeq_epi8_mask(kinds, _mm512_set1_epi8(BUSTER_TYPED_CONST)) & _mm512_cmpeq_epi8_mask(classes, _mm512_set1_epi8(BUSTER_TYPED_CLASS_F80));
        constants += (uint32_t)__builtin_popcountll(masks[b]);
    }
    bool valid = masks != NULL;
    if (valid && constants != 0)
    {
        entries->x87_sources = arena_push(scratch, ((uint64_t)count + 1) * sizeof(*entries->x87_sources), _Alignof(Tier0X87Source));
        code->literals = BUSTER_ARENA_PUSH_ARRAY(output, EmittedLiteral, constants);
        valid = entries->x87_sources != NULL && code->literals != NULL;
        if (valid)
        {
            memset(entries->x87_sources, 0, ((uint64_t)count + 1) * sizeof(*entries->x87_sources));
            for (uint32_t b = 0; b < blocks; b += 1)
            {
                for (uint64_t mask = masks[b]; mask != 0; mask &= mask - 1)
                {
                    const uint32_t i = 64 * b + (uint32_t)__builtin_ctzll(mask);
                    const uint64_t* words = function->x87_constants + 2 * function->values[i];
                    uint32_t operand = 0;
                    const uint32_t use = tier0_x87_literal_consumer(function, entries, i, &operand);
                    uint64_t bits = words[0];
                    const uint16_t form = use == i ? X86_FORM_MOVUPS_X_XM : x87_literal_bits(words[0], (uint16_t)words[1], &bits);
                    uint32_t target = 0;
                    if (form != X86_FORM_FLDZ && form != X86_FORM_FLD1)
                    {
                        target = BUSTER_EMITTED_LITERAL + code->literal_count;
                        code->literals[code->literal_count++] = (EmittedLiteral){
                            .words = { bits, use == i || form == X86_FORM_FLD_M80 ? (uint16_t)words[1] : 0 },
                            .width = 16,
                        };
                    }
                    entries->x87_sources[use][operand] = (Tier0X87Source){ .target = target, .form = form };
                }
            }
        }
    }
    return valid;
}

// A function's compile in progress: what its passes hand one another, from its entries' columns to its code (#2874). A
// pass takes a job and leaves it for the next: selection (tier0_job_select), the homes and the frame (tier0_job_homes),
// measuring and the output's room (tier0_job_measure), emission (tier0_job_emit), then the immediates' forms and what
// the code keeps (tier0_job_finish). A pass does nothing for a job whose `error` an earlier one set. Each pass runs over
// every job of a batch before the next pass (tier0_run_jobs), so that a pass's code and tables serve one function after
// another.
typedef struct Tier0Job Tier0Job;
struct Tier0Job
{
    const Tier0Function* function;
    // The function's segment overrides (tier0_apply_segments; 0 without them).
    const uint8_t* segments;
    Tier0Entries entries;
    Tier0Frame frame;
    // The locals' homes and references' counts, from the scratch arena.
    Tier0Home* homes;
    uint32_t* references;
    Tier0Choices choices;
    Tier0Code code;
    Tier0Error error;
    // The output arena's length when the job began, which a compile of one function pops it to on an error.
    uint64_t output_length;
    // Its place among the functions of the batch it came with (tier0_compile_batch).
    uint32_t index;
};

// A job for `function`, before its first pass.
static void tier0_job_begin(Tier0Job* job, const Tier0Function* function, const uint8_t* segments, const Arena* output)
{
    job->function = function;
    job->segments = segments;
    job->homes = 0;
    job->references = 0;
    memset(&job->choices, 0, sizeof(job->choices));
    memset(&job->code, 0, sizeof(job->code));
    job->error = TIER0_OK;
    job->output_length = output->length;
    job->index = 0;
}

// Selection, from the entries' columns: the frame's alignment, each entry's template or its deferral, the depths reached
// and what the body touches (tier0_select_vector), the deep entries where the depths run out
// (tier0_select_deep), and the frame's kinds of slots.
static inline __attribute__((always_inline)) void tier0_job_select(Tier0Job* job, Arena* scratch)
{
    const Tier0Function* function = job->function;
    Tier0Entries* entries = &job->entries;
    Tier0Frame* frame = &job->frame;
    Tier0Code* code = &job->code;
    if (job->error == TIER0_OK)
    {
        memset(frame, 0, sizeof(*frame));
        // Stack-clash protection's probes (#177): the prologue's and ALLOCA's.
        frame->probe = function->probe_stack;
        // The stack protector's guard (#3558).
        frame->guard = function->stack_protector == BUSTER_TIER0_GUARD_ON;
        Tier0Error error = tier0_frame_input_valid(function) ? TIER0_OK : TIER0_ERROR_UNSUPPORTED;
        // The frame's alignment past 16 bytes, if it needs one, which the integer depths the selections leave depend on.
        frame->alignment_log2 = error == TIER0_OK ? (uint8_t)tier0_frame_alignment_vector(function) : 0;
        const uint32_t unsupported = error == TIER0_OK ? tier0_select_vector(function, entries, frame, &error) : function->count;
        if (error == TIER0_ERROR_DEPTH && unsupported == function->count)
        {
            error = tier0_select_deep(function, entries, frame, scratch, &code->deep);
        }
        if (error == TIER0_OK && unsupported == function->count && function->asm_body_count != 0)
        {
            error = tier0_asm_direct(function, entries, scratch);
        }
        // The memory classes' slots, a function with their values' (whose long double result, if one, leaves st0 from slot 0),
        // and the vectors'.
        frame->memory = tier0_memory_function(function);
        frame->memory_slots = function->x87 || function->int128;
        frame->vectors = function->vectors && tier0_vector_slots_vector(function);
        frame->x87_result = function->x87 && tier0_x87_returns(function);
        // The masks' slots: one per depth the mask stack reaches, and at least one per register, which a deep row's
        // borrowing saves (tier0_emit_operation).
        frame->masks = function->masks;
        frame->mask_slots = function->masks ? (entries->mask_top > BUSTER_TIER0_MASK_DEPTHS ? entries->mask_top : BUSTER_TIER0_MASK_DEPTHS) : 0;
        if (unsupported != function->count)
        {
            error = TIER0_ERROR_UNSUPPORTED;
            code->node = unsupported;
        }
        job->error = error;
    }
}

// The homes and the frame, after selection: the locals' references counted, each local's home (tier0_assign_homes), the
// frame's layout (tier0_layout_frame), and what measuring takes of the frame for the tail calls and a setjmp's snapshots.
static inline __attribute__((always_inline)) void tier0_job_homes(Tier0Job* job, Arena* scratch)
{
    const Tier0Function* function = job->function;
    Tier0Entries* entries = &job->entries;
    Tier0Frame* frame = &job->frame;
    if (job->error == TIER0_OK)
    {
        const uint32_t locals = function->local_count;
        // The homes and the references' counts in one push (tier0_column).
        const uint64_t home_bytes = tier0_column_bytes(((uint64_t)locals + 1) * sizeof(Tier0Home));
        const uint64_t count_bytes = tier0_column_bytes(((uint64_t)locals + 1) * sizeof(uint32_t));
        uint8_t* local_columns = arena_push(scratch, home_bytes + count_bytes, 64);
        uint64_t local_offset = 0;
        Tier0Home* homes = tier0_column(local_columns, &local_offset, home_bytes);
        uint32_t* references = tier0_column(local_columns, &local_offset, count_bytes);
        uint32_t order[2 * BUSTER_TIER0_HOME_CANDIDATES];
        Tier0Error error = homes == 0 || references == 0 ? TIER0_ERROR_MEMORY : TIER0_OK;
        if (error == TIER0_OK)
        {
            tier0_count_references_vector(function, references);
            if (function->swift_error_parameter != 0)
            {
                references[function->swift_error_parameter - 1] += 1;
            }
            if (entries->direct != 0)
            {
                tier0_direct_references(function, entries, references);
            }
            frame->object_parameters = tier0_object_parameters(function);
            tier0_assign_homes(function, frame, homes, references, order);
            error = tier0_layout_frame(function, frame, homes, references) ? TIER0_OK : TIER0_ERROR_UNSUPPORTED;
            entries->tail_finish = error == TIER0_OK && function->call_tails != 0 ? tier0_count_tail_finish(function, frame, homes, false) : 0;
            entries->eh_finish = error == TIER0_OK && function->call_tails != 0 && frame->eh_return ? tier0_count_tail_finish(function, frame, homes, true) : 0;
            entries->tail_guard = error == TIER0_OK && frame->guard ? 1 : 0;
            entries->snapshot_words = error == TIER0_OK && frame->snapshot_depths != 0 ? frame->snapshot_masks / (8 * frame->snapshot_depths) : 0;
            entries->snapshot_depths = error == TIER0_OK ? frame->snapshot_depths : 0;
            entries->snapshot = error == TIER0_OK && frame->snapshot_bytes != 0;
        }
        job->homes = homes;
        job->references = references;
        job->error = error;
    }
}

// Measuring, after the homes: every entry's records counted and placed (tier0_measure_vector), the
// prologue's and the epilogue's, then the room for the choice requests (from the scratch arena) and for the code's
// columns (from `output`).
static inline __attribute__((always_inline)) void tier0_job_measure(Tier0Job* job, Arena* scratch, Arena* output)
{
    const Tier0Function* function = job->function;
    Tier0Entries* entries = &job->entries;
    Tier0Frame* frame = &job->frame;
    Tier0Code* code = &job->code;
    Tier0Choices* choices = &job->choices;
    const Tier0Home* homes = job->homes;
    const uint32_t* references = job->references;
    if (job->error == TIER0_OK && function->pool_x87_constants && function->x87_constant_count != 0 && !tier0_x87_literals(function, entries, code, scratch, output))
    {
        job->error = TIER0_ERROR_MEMORY;
    }
    if (job->error == TIER0_OK)
    {
        Tier0Error error = TIER0_OK;
        entries->ocl_frame_pointer = function->call_avx512_ocl != 0 && frame->pointer;
        // The calls' entries in the thread's table (tier0_call_memo_find), where the function's calls can take it.
        entries->call_slots = tier0_call_memo_function(function, entries, frame) ? BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, (uint64_t)function->count + 64) : 0;
        Tier0Counts counts = tier0_measure_vector(function, entries, homes, tier0_count_prologue(function, frame, homes, references), frame->memory);
        counts.references += code->literal_count;
        const uint32_t epilogue = tier0_count_epilogue(function, frame);
        // The prologue's branches: a probe's loop's (#177); and the epilogue's guard check's branch and reference (#3558).
        counts.branches += tier0_prologue_branches(frame) + (frame->guard ? 1 : 0);
        counts.references += frame->guard ? 1 : 0;
        // The requests' columns, with room for the last compressed store of 8, and the deferred entries' references,
        // before emission merges them with the templates' (#2874), in one push (tier0_column).
        const uint64_t requests = (uint64_t)counts.choices + 8;
        const uint64_t request_dwords = tier0_column_bytes(4 * requests);
        const uint64_t request_halves = tier0_column_bytes(2 * requests);
        const uint64_t request_qwords = tier0_column_bytes(8 * requests);
        const uint64_t side_bytes = tier0_column_bytes(((uint64_t)counts.references + 1) * sizeof(LinkReference));
        uint8_t* request_columns = arena_push(scratch, request_dwords + 3 * request_halves + request_qwords + side_bytes, 64);
        uint64_t request_offset = 0;
        choices->records = tier0_column(request_columns, &request_offset, request_dwords);
        choices->rows = tier0_column(request_columns, &request_offset, request_halves);
        choices->values = tier0_column(request_columns, &request_offset, request_qwords);
        choices->contexts = tier0_column(request_columns, &request_offset, request_halves);
        choices->forms = tier0_column(request_columns, &request_offset, request_halves);
        entries->deferred_references = tier0_column(request_columns, &request_offset, side_bytes);
        const bool room = request_columns != 0;
        if (!room || !tier0_push_output(code, output, entries->record_count + epilogue, counts, function->entry_records ? entries->positions : 0,
                                        function->count))
        {
            error = TIER0_ERROR_MEMORY;
        }
        if (error == TIER0_OK && counts.ocl_cfa_count != 0)
        {
            code->ocl_cfa_register = tier0_ocl_cfa_register(function);
            code->ocl_cfa_boundaries = BUSTER_ARENA_PUSH_ARRAY(output, uint32_t, counts.ocl_cfa_count);
            error = code->ocl_cfa_boundaries != 0 ? TIER0_OK : TIER0_ERROR_MEMORY;
        }
        // The asm bodies' labels (#1839): their names now, their records as the bodies' call records are written.
        uint32_t asm_labels = 0;
        for (uint32_t b = 0; error == TIER0_OK && b < function->asm_body_count; b += 1)
        {
            asm_labels += function->asm_bodies[b].label_count;
        }
        if (error == TIER0_OK && asm_labels != 0)
        {
            error = tier0_push_asm_labels(function, asm_labels, output, code) ? error : TIER0_ERROR_MEMORY;
        }
        job->error = error;
    }
}

// Emission, into the room measuring made: the prologue, every entry's records at its place, the epilogue, and the
// immediates' choice requests (tier0_emit_vector).
static inline __attribute__((always_inline)) void tier0_job_emit(Tier0Job* job)
{
    if (job->error == TIER0_OK)
    {
        tier0_emit_vector(job->function, &job->entries, &job->frame, job->homes, job->references, &job->code, &job->choices);
    }
}

// What ends a function's code, after emission: the immediates' forms chosen and applied (x86_choose_forms), its segment
// overrides, the x87 transfers, the locals' homes when the producer asks for the entries' records, and the frame the
// prologue made, for the unwind tables.
static inline __attribute__((always_inline)) void tier0_job_finish(Tier0Job* job, Arena* scratch, Arena* output)
{
    const Tier0Function* function = job->function;
    Tier0Entries* entries = &job->entries;
    const Tier0Frame* frame = &job->frame;
    Tier0Code* code = &job->code;
    Tier0Choices* choices = &job->choices;
    if (job->error == TIER0_OK)
    {
        Tier0Error error = function->choice_requests && !tier0_copy_choices(code, output, choices) ? TIER0_ERROR_MEMORY : TIER0_OK;
        x86_choose_forms(choices->rows, choices->values, choices->contexts, choices->count, choices->forms);
        tier0_apply_choices_vector(code->records, choices);
        if (__builtin_expect(job->segments != 0, 0))
        {
            error = !tier0_apply_segments(code->records, entries->positions, function->count, job->segments, frame) && error == TIER0_OK ? TIER0_ERROR_UNSUPPORTED : error;
        }
        if (error == TIER0_OK && function->x87 && entries->deep == 0)
        {
            tier0_x87_transfers(function, entries, frame, code, job->segments, scratch);
        }
        if (function->entry_records)
        {
            const uint32_t locals = function->local_count;
            Tier0Home* kept = BUSTER_ARENA_PUSH_ARRAY(output, Tier0Home, (uint64_t)locals + 1);
            if (kept != NULL)
            {
                memcpy(kept, job->homes, (uint64_t)locals * sizeof(Tier0Home));
                code->local_homes = kept;
                code->local_count = locals;
            }
            else
            {
                error = TIER0_ERROR_MEMORY;
            }
        }
        code->frame_saved = frame->saved;
        code->frame_size = frame->size;
        code->frame_pointer = frame->pointer;
        code->frame_swift_async = frame->swift_async;
        code->frame_alignment_log2 = frame->alignment_log2;
        code->frame_base = frame->based;
        code->frame_probe = frame->probe;
        code->frame_moves = frame->moves;
        code->frame_eh_return = frame->eh_return;
        code->return_pop_slots = function->result.callee_pop_slots;
        code->swift_error_return = function->swift_error_parameter != 0;
        code->frame_preserved = frame->preserved;
        code->frame_preserve_vectors = frame->preserve_bytes != 0 ? tier0_preserved_vectors(function) : 0;
        code->frame_preserve_vector_bytes = frame->preserve_bytes != 0 ? function->preserve_vector_bytes : 0;
        code->frame_preserve_mask_bytes = frame->preserve_bytes != 0 ? function->preserve_mask_bytes : 0;
        code->frame_interrupt = frame->interrupt;
        job->error = error;
    }
}

// Each label's first record (Tier0Code.label_records), from the positions, after the job's other passes.
static Tier0Error tier0_label_records(const Tier0Function* function, const Tier0Entries* entries, Arena* output, Tier0Code* code)
{
    Tier0Error error = TIER0_OK;
    if (function->label_count != 0)
    {
        code->label_records = BUSTER_ARENA_PUSH_ARRAY(output, uint32_t, function->label_count);
        error = code->label_records != 0 ? TIER0_OK : TIER0_ERROR_MEMORY;
        for (uint32_t k = 0; error == TIER0_OK && k < function->label_count; k += 1)
        {
            code->label_records[k] = entries->positions[function->label_entries[k]];
        }
        code->label_count = error == TIER0_OK ? function->label_count : 0;
    }
    return error;
}

// Each tail call's jump (Tier0Code.tail_records), its entry's last record, from the positions, after
// the job's other passes: a pass over the kinds for a function with tail calls alone.
static Tier0Error tier0_tail_records(const Tier0Function* function, const Tier0Entries* entries, Arena* output, Tier0Code* code)
{
    Tier0Error error = TIER0_OK;
    if (function->call_tails != 0)
    {
        uint32_t count = 0;
        for (uint32_t i = 0; i < function->count; i += 1)
        {
            count += function->kinds[i] == BUSTER_TYPED_TAIL_CALL ? 1 : 0;
        }
        code->tail_records = count != 0 ? BUSTER_ARENA_PUSH_ARRAY(output, uint32_t, count) : 0;
        error = count == 0 || code->tail_records != 0 ? TIER0_OK : TIER0_ERROR_MEMORY;
        uint32_t k = 0;
        for (uint32_t i = 0; error == TIER0_OK && i < function->count; i += 1)
        {
            if (function->kinds[i] == BUSTER_TYPED_TAIL_CALL)
            {
                code->tail_records[k] = entries->positions[i + 1] - 1;
                k += 1;
            }
        }
        code->tail_count = error == TIER0_OK ? count : 0;
    }
    return error;
}

// Ends a compilation: on an error, what was pushed to `output` is popped and only the error and its entry are kept.
static Tier0Code tier0_conclude(Tier0Code code, Tier0Error error, Arena* output, uint64_t output_length)
{
    if (error != TIER0_OK)
    {
        arena_pop_to(output, output_length);
        const uint32_t node = code.node;
        memset(&code, 0, sizeof(code));
        code.node = node;
    }
    code.error = error;
    return code;
}

// How many of the sorted `points` (`count` of them) are below `x`: a binary search.
static uint32_t tier0_points_below(const uint32_t* points, uint32_t count, uint32_t x)
{
    uint32_t low = 0;
    uint32_t high = count;
    while (low < high)
    {
        const uint32_t middle = low + (high - low) / 2;
        low = points[middle] < x ? middle + 1 : low;
        high = points[middle] < x ? high : middle;
    }
    return low;
}

// A record index past the endbr64s inserted before `points` (tier0_mark_branches): a record's own index (its record moves
// past every endbr64 inserted before it, `own`), or a place where something starts (a branch's target, a label's or an
// entry's first record, `own` false), which stays on an endbr64 inserted there for a label, `leading`'s bit, and moves past
// one inserted there for a call before it.
static uint32_t tier0_points_shift(const uint32_t* points, const uint8_t* leading, uint32_t count, uint32_t x, bool own)
{
    const uint32_t below = tier0_points_below(points, count, x);
    const bool at = below < count && points[below] == x;
    return x + below + (at && (own || leading[below] == 0) ? 1 : 0);
}

// Indirect branch tracking's marks (#3570, Tier0Function.branch_tracking), out of line and cold: a function without it
// never reaches them. Each table jump (table_jumps), its entry's JMP_RM64 through a register, becomes notrack jmp; then an
// endbr64 is inserted at each label whose address the code takes (its first record, Tier0Code.label_records) and right after
// each direct call of a function that returns twice (a CALL fixup's record whose target is one of twice_symbols), one
// where both fall at a place, as LLVM's X86IndirectBranchTracking places them. Every index into the records moves with
// them (tier0_points_shift): the branches' and their targets, the references', the entries', the labels', the asm
// bodies' labels and the tail calls'. The prologue, which no label or call precedes, stays the code's first records,
// and the epilogue its last, as the unwind tables read them. A new records column from `output`, with the vector
// expansion's room past it as tier0_push_output gives it.
static __attribute__((noinline, cold)) Tier0Error tier0_mark_branches(const Tier0Function* function, const Tier0Entries* entries, Arena* output, Tier0Code* code)
{
    Tier0Error error = TIER0_OK;
    for (uint32_t t = 0; t < function->table_count; t += 1)
    {
        const uint32_t entry = function->table_jumps[t];
        for (uint32_t r = entries->positions[entry]; r < entries->positions[entry + 1] && r < code->count; r += 1)
        {
            X86Instruction* record = &code->records[r];
            const bool jump = record->form == X86_FORM_JMP_RM64 && record->mode == BUSTER_X86_REGISTER_DIRECT;
            record->form = jump ? (uint16_t)X86_FORM_NOTRACK_JMP_R64 : record->form;
        }
    }
    // The places: the taken labels' (leading, the label's own), then the returns' of calls that return twice.
    uint32_t count = 0;
    for (uint32_t k = 0; k < code->label_count; k += 1)
    {
        const bool taken = function->label_tables == 0 || function->label_tables[k] == 0;
        count += taken && code->label_records[k] < code->count ? 1 : 0;
    }
    for (uint32_t i = 0; function->twice_symbol_count != 0 && i < code->reference_count; i += 1)
    {
        count += code->references[i].kind == BUSTER_LINK_FIXUP_CALL ? 1 : 0;
    }
    uint64_t* keys = count != 0 ? BUSTER_ARENA_PUSH_ARRAY(output, uint64_t, count) : 0;
    error = count == 0 || keys != 0 ? TIER0_OK : TIER0_ERROR_MEMORY;
    uint32_t found = 0;
    for (uint32_t k = 0; keys != 0 && k < code->label_count; k += 1)
    {
        const bool taken = function->label_tables == 0 || function->label_tables[k] == 0;
        if (taken && code->label_records[k] < code->count)
        {
            keys[found++] = (uint64_t)code->label_records[k] << 1 | 1;
        }
    }
    for (uint32_t i = 0; keys != 0 && function->twice_symbol_count != 0 && i < code->reference_count; i += 1)
    {
        const LinkReference* reference = &code->references[i];
        bool twice = false;
        for (uint32_t k = 0; reference->kind == BUSTER_LINK_FIXUP_CALL && k < function->twice_symbol_count; k += 1)
        {
            twice |= function->twice_symbols[k] == reference->target;
        }
        const bool call = twice && reference->instruction < code->count && (code->records[reference->instruction].form & BUSTER_X86_FORM_NUMBER) == X86_FORM_CALL_REL32;
        if (call)
        {
            keys[found++] = (uint64_t)(reference->instruction + 1) << 1;
        }
    }
    // Sorted by place (insertion: they are few), one a place, leading where a label's is there.
    for (uint32_t i = 1; i < found; i += 1)
    {
        const uint64_t key = keys[i];
        uint32_t j = i;
        while (j > 0 && keys[j - 1] > key)
        {
            keys[j] = keys[j - 1];
            j -= 1;
        }
        keys[j] = key;
    }
    uint32_t* points = found != 0 ? BUSTER_ARENA_PUSH_ARRAY(output, uint32_t, found) : 0;
    uint8_t* leading = found != 0 ? BUSTER_ARENA_PUSH_ARRAY(output, uint8_t, found) : 0;
    error = error == TIER0_OK && (found == 0 || (points != 0 && leading != 0)) ? TIER0_OK : TIER0_ERROR_MEMORY;
    uint32_t marks = 0;
    for (uint32_t i = 0; error == TIER0_OK && i < found; i += 1)
    {
        const uint32_t place = (uint32_t)(keys[i] >> 1);
        const bool fresh = marks == 0 || points[marks - 1] != place;
        marks -= fresh ? 0 : 1;
        leading[marks] = (uint8_t)((fresh ? 0 : leading[marks]) | (keys[i] & 1));
        points[marks] = place;
        marks += 1;
    }
    const uint64_t total = (uint64_t)code->count + marks;
    X86Instruction* records = marks != 0 && error == TIER0_OK && total <= UINT32_MAX - BUSTER_TIER0_TEMPLATE_RECORDS ?
                                  BUSTER_ARENA_PUSH_ARRAY(output, X86Instruction, total + BUSTER_TIER0_TEMPLATE_RECORDS) : 0;
    error = marks == 0 || records != 0 ? error : TIER0_ERROR_MEMORY;
    if (marks != 0 && records != 0)
    {
        memset(records + total, 0, BUSTER_TIER0_TEMPLATE_RECORDS * sizeof(X86Instruction));
        uint32_t from = 0;
        uint32_t to = 0;
        for (uint32_t m = 0; m < marks; m += 1)
        {
            memcpy(records + to, code->records + from, (uint64_t)(points[m] - from) * sizeof(X86Instruction));
            to += points[m] - from;
            from = points[m];
            records[to++] = tier0_instruction(X86_FORM_ENDBR64, 0, 0, 0, 0, 0);
        }
        memcpy(records + to, code->records + from, (uint64_t)(code->count - from) * sizeof(X86Instruction));
        for (uint32_t i = 0; i < code->branch_count; i += 1)
        {
            code->branches[i] = tier0_points_shift(points, leading, marks, code->branches[i], true);
            code->targets[i] = tier0_points_shift(points, leading, marks, code->targets[i], false);
        }
        for (uint32_t i = 0; i < code->reference_count; i += 1)
        {
            code->references[i].instruction = tier0_points_shift(points, leading, marks, code->references[i].instruction, true);
        }
        for (uint32_t e = 0; code->entry_records != 0 && e <= code->entry_count; e += 1)
        {
            code->entry_records[e] = tier0_points_shift(points, leading, marks, code->entry_records[e], false);
        }
        for (uint32_t k = 0; k < code->label_count; k += 1)
        {
            const uint32_t record = code->label_records[k];
            code->label_records[k] = record <= code->count ? tier0_points_shift(points, leading, marks, record, false) : record;
        }
        for (uint32_t k = 0; k < code->asm_label_count; k += 1)
        {
            const uint32_t record = code->asm_label_records[k];
            code->asm_label_records[k] = record <= code->count ? tier0_points_shift(points, leading, marks, record, false) : record;
        }
        for (uint32_t k = 0; k < code->tail_count; k += 1)
        {
            code->tail_records[k] = tier0_points_shift(points, leading, marks, code->tail_records[k], true);
        }
        for (uint32_t k = 0; k < code->ocl_cfa_count; k += 1)
        {
            code->ocl_cfa_boundaries[k] = tier0_points_shift(points, leading, marks, code->ocl_cfa_boundaries[k], false);
        }
        code->records = records;
        code->count = (uint32_t)total;
    }
    return error;
}

// The last of a job's passes: the labels' records and the tail calls' (tier0_label_records, tier0_tail_records), from
// the positions measuring gave, then indirect branch tracking's marks where the function asks for them
// (tier0_mark_branches, #3570).
static void tier0_job_records(Tier0Job* job, Arena* output)
{
    job->error = job->error == TIER0_OK ? tier0_label_records(job->function, &job->entries, output, &job->code) : job->error;
    job->error = job->error == TIER0_OK ? tier0_tail_records(job->function, &job->entries, output, &job->code) : job->error;
    const bool tracking = __builtin_expect(job->function->branch_tracking, 0);
    job->error = job->error == TIER0_OK && tracking ? tier0_mark_branches(job->function, &job->entries, output, &job->code) : job->error;
}

// ---------------------------------------------------------------------------------------------------------------------
// The vector path

// The vector fusion's tables, built from the slots once (tier0_build_vector_tables), so that the fusion follows the
// slots: a kind's shape (first operand, last operand, push: BUSTER_TIER0_STACK_* in bits 0-1, 2 and 3-4) and flags, a
// class's stack, width and kind, and the properties of a (kind, key class): which fused variants exist. The properties
// are a byte table indexed by (row << 4 | class), where a kind's row groups the kinds with the same properties over the
// classes (at most 16 rows, so that the table is 256 bytes, two vpermi2b and a blend), and a CONVERT's (to << 4 | from)
// table says which conversions take a home.
#define BUSTER_TIER0_PROPERTY_CONST 0x01
#define BUSTER_TIER0_PROPERTY_HOME 0x02
#define BUSTER_TIER0_PROPERTY_HOME_CONST 0x04
#define BUSTER_TIER0_PROPERTY_RMW_CONST 0x08
#define BUSTER_TIER0_PROPERTY_RMW_HOME 0x10
#define BUSTER_TIER0_PROPERTY_BRANCH 0x20
#define BUSTER_TIER0_PROPERTY_ADDRESS 0x40
#define BUSTER_TIER0_PROPERTY_ADDRESS_CONST 0x80
// Kind flags.
#define BUSTER_TIER0_KIND_COMPARE 0x01
#define BUSTER_TIER0_KIND_BRANCH 0x02
#define BUSTER_TIER0_KIND_SHIFT 0x04
#define BUSTER_TIER0_KIND_EXEMPT 0x08
#define BUSTER_TIER0_KIND_HOME_CONST 0x10
#define BUSTER_TIER0_KIND_RMW 0x20
#define BUSTER_TIER0_KIND_CONTROL 0x40
#define BUSTER_TIER0_ROWS 16

static BUSTER_BAKED_UNIT uint8_t tier0_vector_shapes[BUSTER_TYPED_KIND_LIMIT] __attribute__((aligned(64)));
static BUSTER_BAKED_UNIT uint8_t tier0_vector_kind_flags[BUSTER_TYPED_KIND_LIMIT] __attribute__((aligned(64)));
static BUSTER_BAKED_UNIT uint8_t tier0_vector_rows[BUSTER_TYPED_KIND_LIMIT] __attribute__((aligned(64)));
static BUSTER_BAKED_UNIT uint8_t tier0_vector_stacks[BUSTER_TYPED_KIND_LIMIT] __attribute__((aligned(64)));
static BUSTER_BAKED_UNIT uint8_t tier0_vector_wide[BUSTER_TYPED_KIND_LIMIT] __attribute__((aligned(64)));
static BUSTER_BAKED_UNIT uint8_t tier0_vector_integer[BUSTER_TYPED_KIND_LIMIT] __attribute__((aligned(64)));
static BUSTER_BAKED_UNIT uint8_t tier0_vector_properties[BUSTER_TIER0_ROWS * BUSTER_TYPED_CLASS_LIMIT] __attribute__((aligned(64)));
static BUSTER_BAKED_UNIT uint8_t tier0_vector_convert_home[BUSTER_TYPED_CLASS_LIMIT * BUSTER_TYPED_CLASS_LIMIT] __attribute__((aligned(64)));
// Per access, the kind each kind is keyed by for a symbol of that access (tier0_kind_by_access), for vpermb.
static BUSTER_BAKED_UNIT uint8_t tier0_vector_accesses[BUSTER_TIER0_ACCESSES][BUSTER_TYPED_KIND_LIMIT] __attribute__((aligned(64)));

// A (kind, class)'s properties, from its slots.
static uint8_t tier0_properties_of(uint32_t kind, uint32_t class)
{
    uint8_t properties = 0;
    properties |= tier0_slot(kind, class, BUSTER_TIER0_VARIANT_CONST) != BUSTER_TIER0_SLOT_UNSUPPORTED ? BUSTER_TIER0_PROPERTY_CONST : 0;
    properties |= tier0_slot(kind, class, BUSTER_TIER0_VARIANT_HOME) != BUSTER_TIER0_SLOT_UNSUPPORTED ? BUSTER_TIER0_PROPERTY_HOME : 0;
    properties |= tier0_slot(kind, class, BUSTER_TIER0_VARIANT_HOME_CONST) != BUSTER_TIER0_SLOT_UNSUPPORTED ? BUSTER_TIER0_PROPERTY_HOME_CONST : 0;
    properties |= tier0_slot(kind, class, BUSTER_TIER0_VARIANT_RMW_CONST) != BUSTER_TIER0_SLOT_UNSUPPORTED ? BUSTER_TIER0_PROPERTY_RMW_CONST : 0;
    properties |= tier0_slot(kind, class, BUSTER_TIER0_VARIANT_RMW_HOME) != BUSTER_TIER0_SLOT_UNSUPPORTED ? BUSTER_TIER0_PROPERTY_RMW_HOME : 0;
    // A compare's branches: right before the branch, every operand variant of both; and behind its tests, the flags of
    // every operand variant and both jumps.
    bool branch = kind >= BUSTER_TYPED_EQ && kind <= BUSTER_TYPED_GE && tier0_slot(kind, class, BUSTER_TIER0_VARIANT_JUMP_FALSE) != BUSTER_TIER0_SLOT_UNSUPPORTED &&
                  tier0_slot(kind, class, BUSTER_TIER0_VARIANT_JUMP_TRUE) != BUSTER_TIER0_SLOT_UNSUPPORTED;
    for (uint32_t v = 0; v <= BUSTER_TIER0_VARIANT_HOME_HOME; v += 1)
    {
        branch &= tier0_slot(kind, class, BUSTER_TIER0_VARIANT_BRANCH_FALSE + v) != BUSTER_TIER0_SLOT_UNSUPPORTED;
        branch &= tier0_slot(kind, class, BUSTER_TIER0_VARIANT_BRANCH_TRUE + v) != BUSTER_TIER0_SLOT_UNSUPPORTED;
        branch &= tier0_slot(kind, class, BUSTER_TIER0_VARIANT_FLAGS + v) != BUSTER_TIER0_SLOT_UNSUPPORTED;
    }
    properties |= branch ? BUSTER_TIER0_PROPERTY_BRANCH : 0;
    bool address = kind == BUSTER_TYPED_LOAD || kind == BUSTER_TYPED_SET;
    bool address_const = kind == BUSTER_TYPED_SET;
    for (uint32_t s = 0; s < 4; s += 1)
    {
        if (kind == BUSTER_TYPED_LOAD)
        {
            address &= tier0_slot(kind, class, BUSTER_TIER0_VARIANT_INDEX(s)) != BUSTER_TIER0_SLOT_UNSUPPORTED;
        }
        else
        {
            address &= tier0_slot(kind, class, BUSTER_TIER0_VARIANT_INDEX_HOME(s)) != BUSTER_TIER0_SLOT_UNSUPPORTED;
            address_const &= tier0_slot(kind, class, BUSTER_TIER0_VARIANT_INDEX_CONST(s)) != BUSTER_TIER0_SLOT_UNSUPPORTED;
        }
    }
    address &= tier0_slot(kind, class, kind == BUSTER_TYPED_LOAD ? BUSTER_TIER0_VARIANT_OFFSET : BUSTER_TIER0_VARIANT_OFFSET_HOME) != BUSTER_TIER0_SLOT_UNSUPPORTED;
    properties |= address ? BUSTER_TIER0_PROPERTY_ADDRESS : 0;
    properties |= address_const ? BUSTER_TIER0_PROPERTY_ADDRESS_CONST : 0;
    return properties;
}

// Builds the vector tables. Returns false if the kinds need more than BUSTER_TIER0_ROWS rows of properties, or a
// property the vector path reads as all-or-none is some (a table the slots would disagree with).
static bool tier0_build_vector_tables(void)
{
    bool valid = true;
    uint8_t rows[BUSTER_TIER0_ROWS][BUSTER_TYPED_CLASS_LIMIT];
    uint32_t row_count = 1;
    memset(rows, 0, sizeof(rows));
    for (uint32_t kind = 0; kind < BUSTER_TYPED_KIND_LIMIT; kind += 1)
    {
        const Tier0Shape shape = tier0_shapes[kind];
        tier0_vector_shapes[kind] = (uint8_t)(shape.first | (shape.last == BUSTER_TIER0_STACK_OPERAND ? 4 : 0) | shape.push << 3);
        uint8_t flags = 0;
        flags |= kind >= BUSTER_TYPED_EQ && kind <= BUSTER_TYPED_GE ? BUSTER_TIER0_KIND_COMPARE : 0;
        flags |= kind == BUSTER_TYPED_BRANCH_FALSE || kind == BUSTER_TYPED_BRANCH_TRUE ? BUSTER_TIER0_KIND_BRANCH : 0;
        flags |= kind == BUSTER_TYPED_SHL || kind == BUSTER_TYPED_SHR ? BUSTER_TIER0_KIND_SHIFT : 0;
        flags |= kind == BUSTER_TYPED_DISCARD || kind == BUSTER_TYPED_STORE_LOCAL || kind == BUSTER_TYPED_STORE_GLOBAL ? BUSTER_TIER0_KIND_EXEMPT : 0;
        flags |= kind == BUSTER_TYPED_MUL || (kind >= BUSTER_TYPED_EQ && kind <= BUSTER_TYPED_GE) ? BUSTER_TIER0_KIND_HOME_CONST : 0;
        flags |= kind == BUSTER_TYPED_ADD || kind == BUSTER_TYPED_SUB || (kind >= BUSTER_TYPED_AND && kind <= BUSTER_TYPED_SHR) ? BUSTER_TIER0_KIND_RMW : 0;
        flags |= kind >= BUSTER_TYPED_BRANCH_FALSE && kind <= BUSTER_TYPED_JUMP_VALUE ? BUSTER_TIER0_KIND_CONTROL : 0;
        tier0_vector_kind_flags[kind] = flags;
        for (uint32_t access = 0; access < BUSTER_TIER0_ACCESSES; access += 1)
        {
            tier0_vector_accesses[access][kind] = (uint8_t)tier0_kind_by_access(kind, access);
        }
        uint8_t row[BUSTER_TYPED_CLASS_LIMIT];
        for (uint32_t class = 0; class < BUSTER_TYPED_CLASS_LIMIT; class += 1)
        {
            row[class] = kind < BUSTER_TIER0_KINDS && kind != BUSTER_TYPED_CONVERT ? tier0_properties_of(kind, class) : 0;
            // A compare takes two locals exactly where it takes a local and a constant: the vector path reads one bit.
            // And its branches' templates are all there or none is, right before the branch and behind its tests: one
            // bit again, where the slot it takes is asked for.
            if ((flags & BUSTER_TIER0_KIND_COMPARE) != 0)
            {
                const bool home_home = tier0_slot(kind, class, BUSTER_TIER0_VARIANT_HOME_HOME) != BUSTER_TIER0_SLOT_UNSUPPORTED;
                valid &= home_home == ((row[class] & BUSTER_TIER0_PROPERTY_HOME_CONST) != 0);
                bool some = tier0_slot(kind, class, BUSTER_TIER0_VARIANT_JUMP_FALSE) != BUSTER_TIER0_SLOT_UNSUPPORTED ||
                            tier0_slot(kind, class, BUSTER_TIER0_VARIANT_JUMP_TRUE) != BUSTER_TIER0_SLOT_UNSUPPORTED;
                for (uint32_t v = 0; v <= BUSTER_TIER0_VARIANT_HOME_HOME; v += 1)
                {
                    some |= tier0_slot(kind, class, BUSTER_TIER0_VARIANT_BRANCH_FALSE + v) != BUSTER_TIER0_SLOT_UNSUPPORTED;
                    some |= tier0_slot(kind, class, BUSTER_TIER0_VARIANT_BRANCH_TRUE + v) != BUSTER_TIER0_SLOT_UNSUPPORTED;
                    some |= tier0_slot(kind, class, BUSTER_TIER0_VARIANT_FLAGS + v) != BUSTER_TIER0_SLOT_UNSUPPORTED;
                }
                valid &= some == ((row[class] & BUSTER_TIER0_PROPERTY_BRANCH) != 0);
            }
        }
        uint32_t found = row_count;
        for (uint32_t r = 0; r < row_count && found == row_count; r += 1)
        {
            found = memcmp(rows[r], row, sizeof(row)) == 0 ? r : found;
        }
        if (found == row_count)
        {
            valid &= row_count < BUSTER_TIER0_ROWS;
            if (row_count < BUSTER_TIER0_ROWS)
            {
                memcpy(rows[row_count], row, sizeof(row));
                row_count += 1;
            }
        }
        tier0_vector_rows[kind] = (uint8_t)(found < BUSTER_TIER0_ROWS ? found : 0);
    }
    for (uint32_t r = 0; r < BUSTER_TIER0_ROWS; r += 1)
    {
        memcpy(tier0_vector_properties + r * BUSTER_TYPED_CLASS_LIMIT, rows[r], BUSTER_TYPED_CLASS_LIMIT);
    }
    for (uint32_t class = 0; class < BUSTER_TYPED_KIND_LIMIT; class += 1)
    {
        const uint32_t c = class & (BUSTER_TYPED_CLASS_LIMIT - 1);
        tier0_vector_stacks[class] = (uint8_t)(c < BUSTER_TYPED_CLASSES ? tier0_stack(c) : 0);
        tier0_vector_wide[class] = c < BUSTER_TYPED_CLASSES && tier0_class_bytes(c) == 8 ? 0xff : 0;
        tier0_vector_integer[class] = c < BUSTER_TYPED_CLASSES && tier0_class_integer(c) ? 0xff : 0;
    }
    for (uint32_t to = 0; to < BUSTER_TYPED_CLASS_LIMIT; to += 1)
    {
        for (uint32_t from = 0; from < BUSTER_TYPED_CLASS_LIMIT; from += 1)
        {
            // Memory classes, vectors and masks never absorb a home; their unused slots include the native unsigned
            // float variants. Their actual conversions keep their plain, deferred entries.
            const bool home = to < BUSTER_TYPED_CLASSES && from <= BUSTER_TYPED_CLASS_F64 &&
                              tier0_slot(BUSTER_TYPED_CONVERT, to, from | BUSTER_TIER0_VARIANT_CONVERT_HOME) != BUSTER_TIER0_SLOT_UNSUPPORTED;
            tier0_vector_convert_home[to << 4 | from] = home ? BUSTER_TIER0_PROPERTY_HOME : 0;
        }
    }
    return valid;
}

// A 256-byte table's lookup per byte: two vpermi2b and a blend by the index's top bit.
static __m512i tier0_lookup256(const uint8_t* table, __m512i index)
{
    const __m512i low = _mm512_permutex2var_epi8(_mm512_load_si512(table), index, _mm512_load_si512(table + 64));
    const __m512i high = _mm512_permutex2var_epi8(_mm512_load_si512(table + 128), index, _mm512_load_si512(table + 192));
    return _mm512_mask_blend_epi8(_mm512_movepi8_mask(index), low, high);
}

// The bits of a 64-bit-per-block bitset for the 64 entries from `first` shifted back by `back` entries (bit j is entry
// first + j - back's), across the block before.
static uint64_t tier0_bits_back(const uint64_t* bits, uint32_t block, uint32_t back)
{
    const uint64_t current = bits[block];
    const uint64_t previous = block != 0 ? bits[block - 1] : 0;
    return back == 0 ? current : current << back | previous >> (64 - back);
}

// A block's mask of its own entries shifted back by `back` (bit j is entry first + j - back's), the block before's
// mask filling its first bits.
static uint64_t tier0_mask_back(uint64_t current, uint64_t previous, uint32_t back)
{
    return current << back | previous >> (64 - back);
}

// And forward by `ahead` (bit j is entry first + j + ahead's), across the block after (`blocks` of them).
static uint64_t tier0_bits_ahead(const uint64_t* bits, uint32_t block, uint32_t blocks, uint32_t ahead)
{
    const uint64_t current = bits[block];
    const uint64_t next = block + 1 < blocks ? bits[block + 1] : 0;
    return ahead == 0 ? current : current >> ahead | next << (64 - ahead);
}

// The vector fusion's bitsets and columns: P0's predicates of each entry's value (as an immediate of 32 bits, a count up
// to 255, zero, a size below 2^31, the product with the entry before's fitting 32 bits, the value of three entries back),
// P1's leaf fusions per consumer and P2's compound ones.
typedef struct Tier0Bits Tier0Bits;
struct Tier0Bits
{
    uint64_t* fits;
    uint64_t* count;
    uint64_t* zero;
    uint64_t* size;
    uint64_t* product;
    uint64_t* same;
    uint64_t* sib;
    uint64_t* sequential;
    uint8_t* sib_log2;
    uint64_t* labels;
    // A consumer takes the leaf before it; takes a local and a constant (HOME_CONST); takes a pointer addition, a
    // compare or a test before it; takes a pointer addition two back; takes the entry three back (x = x op v's x, and
    // the first of the two tests behind a branch).
    uint64_t* leaf;
    uint64_t* home_const;
    uint64_t* one;
    uint64_t* two;
    uint64_t* rmw;
    uint32_t blocks;
};

// P0: each entry's value predicates, 8 entries at a time (a byte of each bitset), and its SIB scale's log2.
static inline __attribute__((always_inline)) void tier0_vector_values(const Tier0Function* function, Tier0Bits* bits)
{
    const uint32_t count = function->count;
    const __m512i int32_max = _mm512_set1_epi64(INT32_MAX);
    for (uint32_t first = 0; first < count; first += 8)
    {
        const __mmask8 lanes = (__mmask8)tier0_lanes((int64_t)first, count);
        const __mmask8 lanes_1 = (__mmask8)(tier0_lanes((int64_t)first - 1, count));
        const __mmask8 lanes_3 = (__mmask8)(tier0_lanes((int64_t)first - 3, count));
        const __m512i value = _mm512_maskz_loadu_epi64(lanes, function->values + first);
        const __m512i previous = _mm512_maskz_loadu_epi64(lanes_1, (const void*)((uintptr_t)(function->values + first) - 8));
        const __m512i back3 = _mm512_maskz_loadu_epi64(lanes_3, (const void*)((uintptr_t)(function->values + first) - 24));
        const __m512i narrowed = _mm512_cvtepi32_epi64(_mm512_cvtepi64_epi32(value));
        const __m512i product = _mm512_mullo_epi64(previous, value);
        const __m512i narrowed_product = _mm512_cvtepi32_epi64(_mm512_cvtepi64_epi32(product));
        const __m512i previous_narrowed = _mm512_cvtepi32_epi64(_mm512_cvtepi64_epi32(previous));
        const uint32_t byte = first / 8;
        ((uint8_t*)bits->fits)[byte] = (uint8_t)_mm512_mask_cmpeq_epi64_mask(lanes, value, narrowed);
        ((uint8_t*)bits->count)[byte] = (uint8_t)_mm512_mask_cmple_epu64_mask(lanes, value, _mm512_set1_epi64(255));
        ((uint8_t*)bits->zero)[byte] = (uint8_t)_mm512_mask_testn_epi64_mask(lanes, value, value);
        ((uint8_t*)bits->size)[byte] = (uint8_t)_mm512_mask_cmple_epu64_mask(lanes, value, int32_max);
        ((uint8_t*)bits->product)[byte] =
            (uint8_t)(_mm512_mask_cmpeq_epi64_mask(lanes, product, narrowed_product) & _mm512_cmpeq_epi64_mask(previous, previous_narrowed));
        ((uint8_t*)bits->same)[byte] = (uint8_t)_mm512_mask_cmpeq_epi64_mask(lanes & lanes_3, back3, value);
        ((uint8_t*)bits->sequential)[byte] =
            (uint8_t)_mm512_mask_cmpeq_epi64_mask(lanes, value, _mm512_set1_epi64(BUSTER_TYPED_ACCESS_ATOMIC | BUSTER_TYPED_FENCE_SEQ_CST));
        // A SIB scale: one bit set, at most 8; its log2 is 63 less its leading zeros.
        const __mmask8 one_bit = _mm512_cmpeq_epi64_mask(_mm512_popcnt_epi64(value), _mm512_set1_epi64(1));
        const __mmask8 small = _mm512_cmple_epu64_mask(value, _mm512_set1_epi64(8));
        ((uint8_t*)bits->sib)[byte] = (uint8_t)(lanes & one_bit & small);
        const __m512i log2 = _mm512_sub_epi64(_mm512_set1_epi64(63), _mm512_lzcnt_epi64(value));
        _mm_storel_epi64((__m128i*)(bits->sib_log2 + first), _mm512_cvtepi64_epi8(_mm512_maskz_mov_epi64(one_bit & small, log2)));
    }
}

// The labels, a bit per entry: the control entries' targets (found 64 at a time and listed in `listed`, room for the
// entries and 16 more, then set one at a time: they are few), and the labels JUMP_INDIRECT may go to.
static inline __attribute__((always_inline)) void tier0_vector_labels(const Tier0Function* function, uint32_t* listed, uint64_t* labels)
{
    const uint32_t count = function->count;
    const __m512i lane_numbers = _mm512_set_epi32(15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0);
    // The control entries of each 64 listed (the list has room for 16 past its last entry: each compressed store writes
    // 16), then their targets' bits set an entry at a time in a loop of their own (#2874): inside the blocks' loop, a
    // loop over a block's control lanes mispredicted at its end.
    uint32_t control_count = 0;
    for (uint32_t first = 0; first < count; first += 64)
    {
        const __m512i kinds = tier0_bytes_at(function->kinds, first, count);
        const __m512i flags = tier0_lookup(tier0_vector_kind_flags, kinds);
        const uint64_t control = _mm512_test_epi8_mask(flags, _mm512_set1_epi8(BUSTER_TIER0_KIND_CONTROL)) & tier0_lanes(first, count);
        for (uint32_t group = 0; group < 4; group += 1)
        {
            const __mmask16 these = (__mmask16)(control >> (16 * group));
            _mm512_storeu_si512(listed + control_count, _mm512_maskz_compress_epi32(these, _mm512_add_epi32(_mm512_set1_epi32((int32_t)(first + 16 * group)), lane_numbers)));
            control_count += (uint32_t)__builtin_popcount(these);
        }
    }
    for (uint32_t k = 0; k < control_count; k += 1)
    {
        const uint64_t target = function->values[listed[k]];
        labels[target >> 6] |= 1ull << (target & 63);
    }
    tier0_label_entries(function, labels);
}

// The fixed byte vectors of a variant code.
static __m512i tier0_variant(uint32_t variant)
{
    return _mm512_set1_epi8((char)variant);
}

// The global entries' accesses (Tier0Entries.accesses), each from its symbol's in the symbols' column: the global kinds'
// lanes of each 64 entries by compares, listed (in Tier0Entries.deferred_entries, which selection lists its own entries
// in later), then read an entry at a time in a loop of their own (#2874): inside fusion's blocks, a loop over a block's
// global lanes mispredicted at its end.
static void tier0_vector_global_accesses(const Tier0Function* function, Tier0Entries* entries)
{
    const uint32_t count = function->count;
    const __m512i two = _mm512_set1_epi8(2);
    const __m512i lane_numbers = _mm512_set_epi32(15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0);
    uint32_t* listed = entries->deferred_entries;
    uint32_t global_count = 0;
    for (uint32_t first = 0; first < count; first += 64)
    {
        const __mmask64 lanes = tier0_lanes(first, count);
        const __m512i kinds = tier0_bytes_at(function->kinds, first, count);
        const uint64_t global = lanes & (_mm512_cmplt_epu8_mask(_mm512_sub_epi8(kinds, _mm512_set1_epi8(BUSTER_TYPED_GLOBAL)), two) |
                                         _mm512_cmplt_epu8_mask(_mm512_sub_epi8(kinds, _mm512_set1_epi8(BUSTER_TYPED_STORE_GLOBAL)), two));
        // The list has room for 16 past its last entry: each compressed store writes 16.
        for (uint32_t group = 0; group < 4; group += 1)
        {
            const __mmask16 these = (__mmask16)(global >> (16 * group));
            _mm512_storeu_si512(listed + global_count, _mm512_maskz_compress_epi32(these, _mm512_add_epi32(_mm512_set1_epi32((int32_t)(first + 16 * group)), lane_numbers)));
            global_count += (uint32_t)__builtin_popcount(these);
        }
    }
    for (uint32_t k = 0; k < global_count; k += 1)
    {
        const uint32_t i = listed[k];
        const uint64_t symbol = function->values[i];
        entries->accesses[i] = (uint8_t)(symbol < function->symbol_count ? function->symbol_access[symbol] & (BUSTER_TIER0_ACCESSES - 1) : BUSTER_TIER0_ACCESS_DIRECT);
    }
}

// tier0_access_kind for the 64 entries from `first`, whose kinds are `kinds`: the global kinds' lanes by compares, their
// accesses from the column (tier0_vector_global_accesses), then each access's lanes keyed by a vpermb of its table.
static __m512i tier0_vector_access_kinds(const Tier0Entries* entries, __m512i kinds, uint32_t first, __mmask64 lanes)
{
    const __m512i two = _mm512_set1_epi8(2);
    const uint64_t global = lanes & (_mm512_cmplt_epu8_mask(_mm512_sub_epi8(kinds, _mm512_set1_epi8(BUSTER_TYPED_GLOBAL)), two) |
                                     _mm512_cmplt_epu8_mask(_mm512_sub_epi8(kinds, _mm512_set1_epi8(BUSTER_TYPED_STORE_GLOBAL)), two));
    const __m512i access = _mm512_maskz_loadu_epi8(global, entries->accesses + first);
    __m512i keys = kinds;
    for (uint32_t kind = BUSTER_TIER0_ACCESS_GOT; kind < BUSTER_TIER0_ACCESSES; kind += 1)
    {
        const uint64_t these = _mm512_mask_cmpeq_epi8_mask(global, access, _mm512_set1_epi8((char)kind));
        keys = _mm512_mask_permutexvar_epi8(keys, these, kinds, _mm512_load_si512(tier0_vector_accesses[kind]));
    }
    return keys;
}

// P1 and P2: each consumer's fusions and key, and every entry's raw effects, 64 entries at a time. P2 runs only in a
// function with one of the kinds its fusions end at (LOAD, SET, the branches and SET_LOCAL): without them it changes
// nothing. Returns whether any entry is absorbed (a leaf, HOME_CONST or compound fusion), without which P3 has nothing to
// fold (tier0_vector_depths).
static inline __attribute__((always_inline)) bool tier0_vector_fuse(const Tier0Function* function, Tier0Bits* bits, Tier0Entries* entries)
{
    const uint32_t count = function->count;
    const __m512i one = _mm512_set1_epi8(1);
    const uint64_t compound_kinds = 1ull << BUSTER_TYPED_LOAD | 1ull << BUSTER_TYPED_SET | 1ull << BUSTER_TYPED_BRANCH_TRUE | 1ull << BUSTER_TYPED_BRANCH_FALSE |
                                    1ull << BUSTER_TYPED_SET_LOCAL;
    _Static_assert(BUSTER_TYPED_KIND_LIMIT == 64, "a kind is a bit of a quadword");
    uint64_t compound = 0;
    uint64_t absorbing = 0;
    __m512i previous_kinds = _mm512_setzero_si512();
    __m512i previous_classes = _mm512_setzero_si512();
    __m512i previous_kinds_2 = _mm512_setzero_si512();
    if (function->symbol_access != 0)
    {
        tier0_vector_global_accesses(function, entries);
    }
    // P1: raw effects, leaf fusions, the entries' own variants and keys.
    for (uint32_t block = 0; block < bits->blocks; block += 1)
    {
        const uint32_t first = block * 64;
        const __mmask64 lanes = tier0_lanes(first, count);
        const __m512i kinds = tier0_bytes_at(function->kinds, first, count);
        const __m512i classes = tier0_bytes_at(function->classes, first, count);
        const __m512i kinds_1 = tier0_shift_back(kinds, previous_kinds, 1);
        const __m512i classes_1 = tier0_shift_back(classes, previous_classes, 1);
        const __m512i kinds_2 = tier0_shift_back(kinds, previous_kinds, 2);
        (void)previous_kinds_2;
        const __m512i shape = tier0_lookup(tier0_vector_shapes, kinds);
        const __m512i flags = tier0_lookup(tier0_vector_kind_flags, kinds);
        const __m512i stack = tier0_lookup(tier0_vector_stacks, classes);
        const __m512i stack_1 = tier0_lookup(tier0_vector_stacks, classes_1);
        // The shape's codes.
        const __m512i first_code = _mm512_and_si512(shape, _mm512_set1_epi8(3));
        const __mmask64 has_last = _mm512_test_epi8_mask(shape, _mm512_set1_epi8(4)) &
                                   ~(_mm512_cmpeq_epi8_mask(kinds, _mm512_set1_epi8(BUSTER_TYPED_RETURN)) & _mm512_testn_epi8_mask(classes, classes));
        const __m512i push_code = _mm512_and_si512(_mm512_srli_epi16(shape, 3), _mm512_set1_epi8(3));
        // Raw effects per stack: pushes less pops.
        __m512i integer = _mm512_setzero_si512();
        __m512i floating = _mm512_setzero_si512();
        const __mmask64 push_class = _mm512_cmpeq_epi8_mask(push_code, _mm512_set1_epi8(BUSTER_TIER0_STACK_CLASS));
        const __mmask64 push_integer = _mm512_cmpeq_epi8_mask(push_code, _mm512_set1_epi8(BUSTER_TIER0_STACK_INTEGER)) |
                                       (push_class & _mm512_cmpeq_epi8_mask(stack, one));
        const __mmask64 push_floating = push_class & _mm512_cmpeq_epi8_mask(stack, _mm512_set1_epi8(2));
        const __mmask64 first_class = _mm512_cmpeq_epi8_mask(first_code, _mm512_set1_epi8(BUSTER_TIER0_STACK_CLASS));
        const __mmask64 first_operand = _mm512_cmpeq_epi8_mask(first_code, _mm512_set1_epi8(BUSTER_TIER0_STACK_OPERAND));
        const __mmask64 first_integer = _mm512_cmpeq_epi8_mask(first_code, _mm512_set1_epi8(BUSTER_TIER0_STACK_INTEGER)) |
                                        (first_class & _mm512_cmpeq_epi8_mask(stack, one)) | (first_operand & _mm512_cmpeq_epi8_mask(stack_1, one));
        const __mmask64 first_floating = (first_class & _mm512_cmpeq_epi8_mask(stack, _mm512_set1_epi8(2))) |
                                         (first_operand & _mm512_cmpeq_epi8_mask(stack_1, _mm512_set1_epi8(2)));
        const __mmask64 last_integer = has_last & _mm512_cmpeq_epi8_mask(stack_1, one);
        const __mmask64 last_floating = has_last & _mm512_cmpeq_epi8_mask(stack_1, _mm512_set1_epi8(2));
        integer = _mm512_mask_add_epi8(integer, push_integer, integer, one);
        integer = _mm512_mask_sub_epi8(integer, first_integer, integer, one);
        integer = _mm512_mask_sub_epi8(integer, last_integer, integer, one);
        floating = _mm512_mask_add_epi8(floating, push_floating, floating, one);
        floating = _mm512_mask_sub_epi8(floating, first_floating, floating, one);
        floating = _mm512_mask_sub_epi8(floating, last_floating, floating, one);
        _mm512_mask_storeu_epi8(entries->integer_effects + first, lanes, integer);
        _mm512_mask_storeu_epi8(entries->floating_effects + first, lanes, floating);
        // The key class: a compare's operands'. The key kind: a global kind's for its symbol's access.
        const __mmask64 compare = _mm512_test_epi8_mask(flags, _mm512_set1_epi8(BUSTER_TIER0_KIND_COMPARE));
        const __m512i key_class = _mm512_mask_blend_epi8(compare, classes, classes_1);
        const __m512i key_kind = function->symbol_access != 0 ? tier0_vector_access_kinds(entries, kinds, first, lanes) : kinds;
        const __m512i row = tier0_lookup(tier0_vector_rows, key_kind);
        __m512i properties = tier0_lookup256(tier0_vector_properties, _mm512_or_si512(_mm512_slli_epi16(row, 4), key_class));
        const __mmask64 convert = _mm512_cmpeq_epi8_mask(kinds, _mm512_set1_epi8(BUSTER_TYPED_CONVERT));
        const __m512i convert_home = tier0_lookup256(tier0_vector_convert_home, _mm512_or_si512(_mm512_slli_epi16(classes, 4), classes_1));
        properties = _mm512_mask_blend_epi8(convert, properties, convert_home);
        const __mmask64 unsigned_float = function->avx512f ? convert &
            (_mm512_cmpeq_epi8_mask(classes, _mm512_set1_epi8(BUSTER_TYPED_CLASS_U32)) | _mm512_cmpeq_epi8_mask(classes, _mm512_set1_epi8(BUSTER_TYPED_CLASS_U64))) &
            _mm512_cmplt_epu8_mask(_mm512_sub_epi8(classes_1, _mm512_set1_epi8(BUSTER_TYPED_CLASS_F32)), _mm512_set1_epi8(2)) : 0;
        properties = _mm512_mask_mov_epi8(properties, unsigned_float, _mm512_set1_epi8(BUSTER_TIER0_PROPERTY_HOME));
        // The value predicates for this block, and one back and two back.
        const uint64_t labels = bits->labels[block];
        const uint64_t labels_1 = tier0_bits_back(bits->labels, block, 1);
        const uint64_t fits_1 = tier0_bits_back(bits->fits, block, 1);
        const uint64_t count_1 = tier0_bits_back(bits->count, block, 1);
        const uint64_t size = bits->size[block];
        const uint64_t product = bits->product[block];
        const uint64_t wide = _mm512_movepi8_mask(tier0_lookup(tier0_vector_wide, key_class));
        const uint64_t shift = _mm512_test_epi8_mask(flags, _mm512_set1_epi8(BUSTER_TIER0_KIND_SHIFT));
        const uint64_t exempt = _mm512_test_epi8_mask(flags, _mm512_set1_epi8(BUSTER_TIER0_KIND_EXEMPT));
        const uint64_t pointer_add = _mm512_cmpeq_epi8_mask(kinds, _mm512_set1_epi8(BUSTER_TYPED_PTR_ADD));
        const uint64_t discard = _mm512_cmpeq_epi8_mask(kinds, _mm512_set1_epi8(BUSTER_TYPED_DISCARD));
        const uint64_t sequential = bits->sequential[block] & _mm512_movepi8_mask(tier0_lookup(tier0_vector_integer, classes)) &
                                    (_mm512_cmpeq_epi8_mask(kinds, _mm512_set1_epi8(BUSTER_TYPED_STORE)) |
                                     _mm512_cmpeq_epi8_mask(kinds, _mm512_set1_epi8(BUSTER_TYPED_SET)));
        // Whether the constant before fits the consumer's immediate.
        const uint64_t general_fits = exempt | ~wide | fits_1;
        const uint64_t fits = (shift & count_1) | (pointer_add & fits_1 & size & product) | (~shift & ~pointer_add & general_fits);
        const uint64_t constant_1 = _mm512_cmpeq_epi8_mask(kinds_1, _mm512_set1_epi8(BUSTER_TYPED_CONST));
        const uint64_t integer_1 = _mm512_movepi8_mask(tier0_lookup(tier0_vector_integer, classes_1));
        const uint64_t local_1 = _mm512_cmpeq_epi8_mask(kinds_1, _mm512_set1_epi8(BUSTER_TYPED_LOCAL));
        const uint64_t local_2 = _mm512_cmpeq_epi8_mask(kinds_2, _mm512_set1_epi8(BUSTER_TYPED_LOCAL));
        const uint64_t property_const = _mm512_test_epi8_mask(properties, _mm512_set1_epi8(BUSTER_TIER0_PROPERTY_CONST));
        const uint64_t property_home = _mm512_test_epi8_mask(properties, _mm512_set1_epi8(BUSTER_TIER0_PROPERTY_HOME));
        const uint64_t property_home_const = _mm512_test_epi8_mask(properties, _mm512_set1_epi8(BUSTER_TIER0_PROPERTY_HOME_CONST));
        const uint64_t home_const_kind = _mm512_test_epi8_mask(flags, _mm512_set1_epi8(BUSTER_TIER0_KIND_HOME_CONST));
        const uint64_t home_const = lanes & home_const_kind & ~labels & ~labels_1 & constant_1 & local_2 & integer_1 & (~wide | fits_1) & property_home_const &
                                    (block != 0 ? ~0ull : ~3ull);
        const uint64_t home_home = lanes & compare & ~labels & ~labels_1 & local_1 & local_2 & property_home_const & (block != 0 ? ~0ull : ~3ull);
        const uint64_t leaf_constant = constant_1 & (integer_1 | discard) & fits & property_const;
        const uint64_t leaf_home = local_1 & property_home;
        const uint64_t leaf = lanes & has_last & ~labels & (leaf_constant | leaf_home) & ~home_const & ~home_home & ~sequential & (block != 0 ? ~0ull : ~1ull);
        bits->leaf[block] = leaf;
        bits->home_const[block] = home_const | home_home;
        absorbing |= leaf | home_const | home_home;
        compound |= _mm512_mask_bitshuffle_epi64_mask(lanes, _mm512_set1_epi64((int64_t)compound_kinds), kinds);
        // The variants: the entry's own, then the leaf fusion's.
        __m512i variant = _mm512_setzero_si512();
        const uint64_t floating_zero = _mm512_cmpeq_epi8_mask(kinds, _mm512_set1_epi8(BUSTER_TYPED_CONST)) & _mm512_cmpeq_epi8_mask(stack, _mm512_set1_epi8(2)) &
                                       bits->zero[block];
        variant = _mm512_mask_mov_epi8(variant, floating_zero, tier0_variant(BUSTER_TIER0_VARIANT_CONST));
        const __m512i sib_log2 = _mm512_maskz_loadu_epi8(lanes, bits->sib_log2 + first);
        variant = _mm512_mask_add_epi8(variant, pointer_add & bits->sib[block], sib_log2, tier0_variant(BUSTER_TIER0_VARIANT_INDEX(0)));
        variant = _mm512_mask_mov_epi8(variant, lanes & pointer_add & ~size, tier0_variant(BUSTER_TIER0_VARIANT_WIDE_SCALE));
        const uint64_t last_entry = count != 0 && count - 1 >= first && count - 1 < first + 64 ? 1ull << (count - 1 - first) : 0;
        variant = _mm512_mask_mov_epi8(variant, _mm512_cmpeq_epi8_mask(kinds, _mm512_set1_epi8(BUSTER_TYPED_RETURN)) & last_entry,
                                       tier0_variant(BUSTER_TIER0_VARIANT_LAST));
        variant = _mm512_mask_mov_epi8(variant, convert, classes_1);
        variant = _mm512_mask_mov_epi8(variant, leaf & leaf_constant, tier0_variant(BUSTER_TIER0_VARIANT_CONST));
        variant = _mm512_mask_mov_epi8(variant, leaf & leaf_home & ~convert, tier0_variant(BUSTER_TIER0_VARIANT_HOME));
        variant = _mm512_mask_mov_epi8(variant, leaf & leaf_home & convert, _mm512_or_si512(classes_1, tier0_variant(BUSTER_TIER0_VARIANT_CONVERT_HOME)));
        const __m512i unsigned_variant = _mm512_add_epi8(classes_1, _mm512_set1_epi8(BUSTER_TIER0_VARIANT_UNSIGNED_FLOAT - BUSTER_TYPED_CLASS_F32));
        const __m512i unsigned_home = _mm512_mask_add_epi8(unsigned_variant, leaf & leaf_home, unsigned_variant,
                                                         _mm512_set1_epi8(BUSTER_TIER0_VARIANT_UNSIGNED_FLOAT_HOME - BUSTER_TIER0_VARIANT_UNSIGNED_FLOAT));
        variant = _mm512_mask_mov_epi8(variant, unsigned_float, unsigned_home);
        variant = _mm512_mask_mov_epi8(variant, home_const, tier0_variant(BUSTER_TIER0_VARIANT_HOME_CONST));
        variant = _mm512_mask_mov_epi8(variant, home_home, tier0_variant(BUSTER_TIER0_VARIANT_HOME_HOME));
        variant = _mm512_mask_mov_epi8(variant, sequential, tier0_variant(BUSTER_TIER0_VARIANT_ATOMIC));
        _mm512_mask_storeu_epi8(entries->variants + first, lanes, variant);
        _mm512_mask_storeu_epi8(entries->key_kinds + first, lanes, key_kind);
        _mm512_mask_storeu_epi8(entries->key_classes + first, lanes, key_class);
        previous_kinds_2 = previous_kinds;
        previous_kinds = kinds;
        previous_classes = classes;
    }
    // The calls' effects, from the calls table (they are few), and the tail calls' in a function with them: the calls of
    // each 64 listed (Tier0Entries.deferred_entries, which selection lists its own entries in later; room for 16 past
    // the last), then their effects a call at a time in a loop of their own (#2874): inside the blocks' loop, a loop over
    // a block's calls mispredicted at its end.
    const __m512i tail_kind = _mm512_set1_epi8(function->call_tails != 0 ? BUSTER_TYPED_TAIL_CALL : BUSTER_TYPED_CALL);
    const __m512i lane_numbers = _mm512_set_epi32(15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0);
    uint32_t* listed = entries->deferred_entries;
    uint32_t call_count = 0;
    for (uint32_t first = 0; first < count; first += 64)
    {
        const __m512i block_kinds = tier0_bytes_at(function->kinds, first, count);
        const uint64_t calls = (_mm512_cmpeq_epi8_mask(block_kinds, _mm512_set1_epi8(BUSTER_TYPED_CALL)) | _mm512_cmpeq_epi8_mask(block_kinds, tail_kind)) &
                               tier0_lanes(first, count);
        for (uint32_t group = 0; group < 4; group += 1)
        {
            const __mmask16 these = (__mmask16)(calls >> (16 * group));
            _mm512_storeu_si512(listed + call_count, _mm512_maskz_compress_epi32(these, _mm512_add_epi32(_mm512_set1_epi32((int32_t)(first + 16 * group)), lane_numbers)));
            call_count += (uint32_t)__builtin_popcount(these);
        }
    }
    for (uint32_t k = 0; k < call_count; k += 1)
    {
        const uint32_t entry = listed[k];
        int32_t integer = 0;
        int32_t floating = 0;
        tier0_raw_effects(function, entry, &integer, &floating);
        entries->integer_effects[entry] = (int8_t)integer;
        entries->floating_effects[entry] = (int8_t)floating;
    }
    // P2: the compound fusions, from P1's variants of the entries before. A branch's rules read three masks of the
    // entries behind it, each block's kept for the next: the tests against zero, those of them that are EQ, and the
    // compares a branch can take. A compare that leaves its flags to a branch behind its tests takes the flags'
    // variant from the branch's lane, three or five on: in the block before for a block's first branches, whose
    // variants are kept for that.
    __m512i previous_variants = _mm512_setzero_si512();
    __m512i previous_key_classes = _mm512_setzero_si512();
    __m512i previous_fused = _mm512_setzero_si512();
    previous_kinds = _mm512_setzero_si512();
    previous_classes = _mm512_setzero_si512();
    uint64_t previous_tests = 0;
    uint64_t previous_equals = 0;
    uint64_t previous_takable = 0;
    for (uint32_t block = 0; compound != 0 && block < bits->blocks; block += 1)
    {
        const uint32_t first = block * 64;
        const __mmask64 lanes = tier0_lanes(first, count);
        const __m512i kinds = tier0_bytes_at(function->kinds, first, count);
        const __m512i classes = tier0_bytes_at(function->classes, first, count);
        const __m512i variants = _mm512_maskz_loadu_epi8(lanes, entries->variants + first);
        const __m512i key_classes = _mm512_maskz_loadu_epi8(lanes, entries->key_classes + first);
        const __m512i kinds_1 = tier0_shift_back(kinds, previous_kinds, 1);
        const __m512i kinds_2 = tier0_shift_back(kinds, previous_kinds, 2);
        const __m512i kinds_3 = tier0_shift_back(kinds, previous_kinds, 3);
        const __m512i kinds_5 = tier0_shift_back(kinds, previous_kinds, 5);
        const __m512i classes_1 = tier0_shift_back(classes, previous_classes, 1);
        const __m512i classes_3 = tier0_shift_back(classes, previous_classes, 3);
        const __m512i variants_1 = tier0_shift_back(variants, previous_variants, 1);
        const __m512i variants_2 = tier0_shift_back(variants, previous_variants, 2);
        const __m512i key_classes_1 = tier0_shift_back(key_classes, previous_key_classes, 1);
        const __m512i key_classes_3 = tier0_shift_back(key_classes, previous_key_classes, 3);
        const __m512i key_classes_5 = tier0_shift_back(key_classes, previous_key_classes, 5);
        const uint64_t labels = bits->labels[block];
        const uint64_t labels_1 = tier0_bits_back(bits->labels, block, 1);
        const uint64_t labels_2 = tier0_bits_back(bits->labels, block, 2);
        const uint64_t leaf = bits->leaf[block];
        const uint64_t leaf_2 = tier0_bits_back(bits->leaf, block, 2);
        const uint64_t home_const_2 = tier0_bits_back(bits->home_const, block, 2);
        const uint64_t valid_1 = block != 0 ? ~0ull : ~1ull;
        const uint64_t valid_2 = block != 0 ? ~0ull : ~3ull;
        const uint64_t valid_3 = block != 0 ? ~0ull : ~7ull;
        const __m512i row = tier0_lookup(tier0_vector_rows, kinds);
        const __m512i properties = tier0_lookup256(tier0_vector_properties, _mm512_or_si512(_mm512_slli_epi16(row, 4), classes));
        const __m512i flags_1 = tier0_lookup(tier0_vector_kind_flags, kinds_1);
        const uint64_t index_1 = _mm512_cmpge_epu8_mask(variants_1, tier0_variant(BUSTER_TIER0_VARIANT_INDEX(0))) &
                                 _mm512_cmple_epu8_mask(variants_1, tier0_variant(BUSTER_TIER0_VARIANT_INDEX(3)));
        const uint64_t constant_variant_1 = _mm512_cmpeq_epi8_mask(variants_1, tier0_variant(BUSTER_TIER0_VARIANT_CONST));
        const uint64_t pointer_add_1 = _mm512_cmpeq_epi8_mask(kinds_1, _mm512_set1_epi8(BUSTER_TYPED_PTR_ADD));
        const uint64_t pointer_add_2 = _mm512_cmpeq_epi8_mask(kinds_2, _mm512_set1_epi8(BUSTER_TYPED_PTR_ADD));
        const uint64_t index_2 = _mm512_cmpge_epu8_mask(variants_2, tier0_variant(BUSTER_TIER0_VARIANT_INDEX(0))) &
                                 _mm512_cmple_epu8_mask(variants_2, tier0_variant(BUSTER_TIER0_VARIANT_INDEX(3)));
        const uint64_t constant_variant_2 = _mm512_cmpeq_epi8_mask(variants_2, tier0_variant(BUSTER_TIER0_VARIANT_CONST));
        const uint64_t property_address = _mm512_test_epi8_mask(properties, _mm512_set1_epi8(BUSTER_TIER0_PROPERTY_ADDRESS));
        const uint64_t property_address_const = _mm512_test_epi8_mask(properties, _mm512_set1_epi8(BUSTER_TIER0_PROPERTY_ADDRESS_CONST));
        // A load's address.
        const uint64_t load = lanes & valid_1 & _mm512_cmpeq_epi8_mask(kinds, _mm512_set1_epi8(BUSTER_TYPED_LOAD)) & ~labels & pointer_add_1 &
                              (index_1 | constant_variant_1) & property_address;
        // A store's address, before its fused value.
        const uint64_t set = _mm512_cmpeq_epi8_mask(kinds, _mm512_set1_epi8(BUSTER_TYPED_SET));
        const uint64_t value_constant = _mm512_cmpeq_epi8_mask(variants, tier0_variant(BUSTER_TIER0_VARIANT_CONST));
        const uint64_t value_home = _mm512_cmpeq_epi8_mask(variants, tier0_variant(BUSTER_TIER0_VARIANT_HOME));
        const uint64_t store = lanes & valid_2 & set & leaf & ~labels & ~labels_1 & pointer_add_2 &
                               ((index_2 & value_constant & property_address_const) | (index_2 & value_home & property_address) |
                                (constant_variant_2 & value_home & property_address));
        // A branch's compare. First this block's own entries: the tests against zero (NE or EQ that fused its constant,
        // a zero no jump arrives at) and the compares a branch can take (their operands a leaf fusion's, with the
        // branches' templates).
        const uint64_t branch_true = _mm512_cmpeq_epi8_mask(kinds, _mm512_set1_epi8(BUSTER_TYPED_BRANCH_TRUE));
        const uint64_t branch = _mm512_cmpeq_epi8_mask(kinds, _mm512_set1_epi8(BUSTER_TYPED_BRANCH_FALSE)) | branch_true;
        const __m512i own_flags = tier0_lookup(tier0_vector_kind_flags, kinds);
        const __m512i own_properties = tier0_lookup256(tier0_vector_properties, _mm512_or_si512(_mm512_slli_epi16(row, 4), key_classes));
        const uint64_t equals = lanes & _mm512_cmpeq_epi8_mask(kinds, _mm512_set1_epi8(BUSTER_TYPED_EQ));
        const uint64_t tests = (equals | (lanes & _mm512_cmpeq_epi8_mask(kinds, _mm512_set1_epi8(BUSTER_TYPED_NE)))) & value_constant &
                               tier0_bits_back(bits->zero, block, 1) & ~labels_1;
        const uint64_t takable = lanes & _mm512_test_epi8_mask(own_flags, _mm512_set1_epi8(BUSTER_TIER0_KIND_COMPARE)) &
                                 _mm512_test_epi8_mask(own_properties, _mm512_set1_epi8(BUSTER_TIER0_PROPERTY_BRANCH)) &
                                 _mm512_cmple_epu8_mask(variants, tier0_variant(BUSTER_TIER0_VARIANT_HOME_HOME));
        // Then the branch: the compare behind two tests, five back; or behind one, three back (#2877: a compare's value
        // is 0 or 1, so a test of it is the compare, or with EQ its opposite); or right before it.
        const uint64_t test_1 = tier0_mask_back(tests, previous_tests, 1);
        const uint64_t twice = lanes & branch & ~labels & test_1 & tier0_mask_back(tests, previous_tests, 3) & tier0_mask_back(takable, previous_takable, 5);
        const uint64_t once = lanes & branch & ~labels & test_1 & ~twice & tier0_mask_back(takable, previous_takable, 3);
        const uint64_t tested = once | twice;
        const uint64_t fused_branch = lanes & branch & ~labels & tier0_mask_back(takable, previous_takable, 1) & ~tested;
        // Where the branch is taken: where the compare holds for BRANCH_TRUE, turned by each EQ among the tests.
        const uint64_t holds = branch_true ^ tier0_mask_back(equals, previous_equals, 1) ^ (twice & tier0_mask_back(equals, previous_equals, 3));
        // x = x op v.
        const uint64_t set_local = _mm512_cmpeq_epi8_mask(kinds, _mm512_set1_epi8(BUSTER_TYPED_SET_LOCAL));
        const uint64_t rmw_kind_1 = _mm512_test_epi8_mask(flags_1, _mm512_set1_epi8(BUSTER_TIER0_KIND_RMW));
        const uint64_t inner_home_1 = _mm512_cmpeq_epi8_mask(variants_1, tier0_variant(BUSTER_TIER0_VARIANT_HOME));
        const __m512i op_row = tier0_lookup(tier0_vector_rows, kinds_1);
        const __m512i op_properties = tier0_lookup256(tier0_vector_properties, _mm512_or_si512(_mm512_slli_epi16(op_row, 4), classes));
        const uint64_t rmw_property = (constant_variant_1 & _mm512_test_epi8_mask(op_properties, _mm512_set1_epi8(BUSTER_TIER0_PROPERTY_RMW_CONST))) |
                                      (inner_home_1 & _mm512_test_epi8_mask(op_properties, _mm512_set1_epi8(BUSTER_TIER0_PROPERTY_RMW_HOME)));
        const uint64_t x_local = _mm512_cmpeq_epi8_mask(kinds_3, _mm512_set1_epi8(BUSTER_TYPED_LOCAL));
        // x is never absorbed already: the entry after it is a leaf, which absorbs nothing, and the op two after it
        // isn't a kind that takes a local and a constant.
        (void)home_const_2;
        (void)leaf_2;
        const uint64_t rmw = lanes & valid_3 & set_local & ~labels & ~labels_1 & ~labels_2 & rmw_kind_1 & rmw_property & x_local &
                             bits->same[block] & _mm512_cmpeq_epi8_mask(classes_3, classes) & _mm512_cmpeq_epi8_mask(classes_1, classes);
        // A branch behind its tests takes the test before it; behind two, the first one too, three back, as x = x op v's
        // SET_LOCAL takes the op and x.
        bits->one[block] = load | fused_branch | tested | rmw;
        bits->two[block] = store;
        bits->rmw[block] = rmw | twice;
        absorbing |= load | fused_branch | tested | rmw | store | twice;
        // The keys and variants of the compound fusions.
        __m512i variant = variants;
        variant = _mm512_mask_mov_epi8(variant, load & constant_variant_1, tier0_variant(BUSTER_TIER0_VARIANT_OFFSET));
        variant = _mm512_mask_mov_epi8(variant, load & index_1, variants_1);
        const __m512i store_index = _mm512_sub_epi8(variants_2, tier0_variant(BUSTER_TIER0_VARIANT_INDEX(0)));
        variant = _mm512_mask_add_epi8(variant, store & index_2 & value_constant, store_index, tier0_variant(BUSTER_TIER0_VARIANT_INDEX_CONST(0)));
        variant = _mm512_mask_add_epi8(variant, store & index_2 & value_home, store_index, tier0_variant(BUSTER_TIER0_VARIANT_INDEX_HOME(0)));
        variant = _mm512_mask_mov_epi8(variant, store & constant_variant_2, tier0_variant(BUSTER_TIER0_VARIANT_OFFSET_HOME));
        const __m512i branch_base = _mm512_mask_blend_epi8(_mm512_cmpeq_epi8_mask(kinds, _mm512_set1_epi8(BUSTER_TYPED_BRANCH_TRUE)),
                                                           tier0_variant(BUSTER_TIER0_VARIANT_BRANCH_FALSE), tier0_variant(BUSTER_TIER0_VARIANT_BRANCH_TRUE));
        variant = _mm512_mask_add_epi8(variant, fused_branch, branch_base, variants_1);
        // A branch behind its tests is the jump on its compare's flags, keyed by the compare's kind and class; and the
        // compare, three or five lanes before, takes the flags' variant: in this block, or in the one before, whose
        // variants are stored again in those lanes.
        const __m512i taken_kinds = _mm512_mask_blend_epi8(twice, kinds_3, kinds_5);
        const __m512i taken_classes = _mm512_mask_blend_epi8(twice, key_classes_3, key_classes_5);
        variant = _mm512_mask_blend_epi8(tested & holds, variant, tier0_variant(BUSTER_TIER0_VARIANT_JUMP_TRUE));
        variant = _mm512_mask_blend_epi8(tested & ~holds, variant, tier0_variant(BUSTER_TIER0_VARIANT_JUMP_FALSE));
        variant = _mm512_mask_add_epi8(variant, once >> 3 | twice >> 5, variant, tier0_variant(BUSTER_TIER0_VARIANT_FLAGS));
        const uint64_t flags_before = once << 61 | twice << 59;
        _mm512_mask_storeu_epi8(entries->variants + (block != 0 ? first - 64 : 0), block != 0 ? flags_before : 0,
                                _mm512_add_epi8(previous_fused, tier0_variant(BUSTER_TIER0_VARIANT_FLAGS)));
        variant = _mm512_mask_mov_epi8(variant, rmw & constant_variant_1, tier0_variant(BUSTER_TIER0_VARIANT_RMW_CONST));
        variant = _mm512_mask_mov_epi8(variant, rmw & inner_home_1, tier0_variant(BUSTER_TIER0_VARIANT_RMW_HOME));
        _mm512_mask_storeu_epi8(entries->variants + first, lanes, variant);
        _mm512_mask_storeu_epi8(entries->key_kinds + first, lanes & (fused_branch | rmw), kinds_1);
        _mm512_mask_storeu_epi8(entries->key_kinds + first, lanes & tested, taken_kinds);
        _mm512_mask_storeu_epi8(entries->key_classes + first, lanes & fused_branch, key_classes_1);
        _mm512_mask_storeu_epi8(entries->key_classes + first, lanes & tested, taken_classes);
        previous_variants = variants;
        previous_key_classes = key_classes;
        previous_fused = variant;
        previous_kinds = kinds;
        previous_classes = classes;
        previous_tests = tests;
        previous_equals = equals;
        previous_takable = takable;
    }
    return absorbing != 0;
}

// P3a: the direct absorbers' distances of a block's entries (0 for none; 0 past the entries), in a register. P3b takes
// each block's and the next one's from here: stored to the `absorbed` column and loaded back, the load waited on the
// masked store before it (#2874: 85 cycles a function of a block or two on the 9700X).
static inline __attribute__((always_inline)) __m512i tier0_direct_distances(const Tier0Bits* bits, uint32_t block, uint32_t blocks, uint32_t count)
{
    const __mmask64 lanes = tier0_lanes((int64_t)block * 64, count);
    const uint64_t by_one = tier0_bits_ahead(bits->leaf, block, blocks, 1) | tier0_bits_ahead(bits->home_const, block, blocks, 1) |
                            tier0_bits_ahead(bits->one, block, blocks, 1);
    const uint64_t by_two = tier0_bits_ahead(bits->home_const, block, blocks, 2) | tier0_bits_ahead(bits->two, block, blocks, 2);
    const uint64_t by_three = tier0_bits_ahead(bits->rmw, block, blocks, 3);
    __m512i distance = _mm512_setzero_si512();
    distance = _mm512_mask_mov_epi8(distance, by_three, _mm512_set1_epi8(3));
    distance = _mm512_mask_mov_epi8(distance, by_two, _mm512_set1_epi8(2));
    distance = _mm512_mask_mov_epi8(distance, by_one, _mm512_set1_epi8(1));
    return _mm512_maskz_mov_epi8(lanes, distance);
}

// P3 and P4: each entry's absorber (the consumer that takes it, 1 to 3 entries on, and up to BUSTER_TIER0_ABSORB_REACH
// after one pointer-jump step for an absorber that is absorbed itself: the constant of the first of two tests behind a
// branch is one before its test and four before the branch), the effects folded into the absorbers, and the depths,
// their prefix sums. In a function where fusion absorbed no entry (`absorbing` false, tier0_vector_fuse), every distance
// is 0 and every entry's effects its own: P4 alone, on the raw effects.
static inline __attribute__((always_inline)) void tier0_vector_depths(const Tier0Function* function, Tier0Bits* bits, Tier0Entries* entries, bool absorbing)
{
    const uint32_t count = function->count;
    const uint32_t blocks = bits->blocks;
    // P3b: the ultimate absorber's distance (the direct one's plus its own), then the folded effects: an absorbed
    // entry's effects count at its ultimate absorber. Both read the distances around the block: this block's and the
    // next one's (tier0_direct_distances), the next one's made a block ahead and carried.
    int32_t integer_depth = 0;
    int32_t floating_depth = 0;
    __m512i previous_ultimate = _mm512_setzero_si512();
    __m512i previous_integer = _mm512_setzero_si512();
    __m512i previous_floating = _mm512_setzero_si512();
    const __m512i lane_index = _mm512_set_epi8(63, 62, 61, 60, 59, 58, 57, 56, 55, 54, 53, 52, 51, 50, 49, 48, 47, 46, 45, 44, 43, 42, 41, 40, 39, 38, 37, 36,
                                               35, 34, 33, 32, 31, 30, 29, 28, 27, 26, 25, 24, 23, 22, 21, 20, 19, 18, 17, 16, 15, 14, 13, 12, 11, 10, 9, 8, 7,
                                               6, 5, 4, 3, 2, 1, 0);
    __m512i next_direct = absorbing && blocks > 0 ? tier0_direct_distances(bits, 0, blocks, count) : _mm512_setzero_si512();
    for (uint32_t block = 0; block < blocks; block += 1)
    {
        const uint32_t first = block * 64;
        const __mmask64 lanes = tier0_lanes(first, count);
        const __m512i direct = next_direct;
        next_direct = absorbing && block + 1 < blocks ? tier0_direct_distances(bits, block + 1, blocks, count) : _mm512_setzero_si512();
        // The absorber's own distance: lane j + direct[j], across into the next block.
        const __m512i at = _mm512_add_epi8(lane_index, direct);
        const __m512i absorber_direct = _mm512_permutex2var_epi8(direct, at, next_direct);
        const __mmask64 absorbed = _mm512_test_epi8_mask(direct, direct);
        const __m512i ultimate = _mm512_maskz_add_epi8(absorbed, direct, absorber_direct);
        const __m512i integer_raw = _mm512_maskz_loadu_epi8(lanes, entries->integer_effects + first);
        const __m512i floating_raw = _mm512_maskz_loadu_epi8(lanes, entries->floating_effects + first);
        // An entry's folded effects: its own unless absorbed, plus each entry 1 to BUSTER_TIER0_ABSORB_REACH back whose
        // ultimate absorber it is.
        __m512i integer = _mm512_maskz_mov_epi8(~absorbed, integer_raw);
        __m512i floating = _mm512_maskz_mov_epi8(~absorbed, floating_raw);
        for (uint32_t back = 1; absorbing && back <= BUSTER_TIER0_ABSORB_REACH; back += 1)
        {
            const __m512i ultimate_back = tier0_shift_back(ultimate, previous_ultimate, back);
            const __mmask64 mine = _mm512_cmpeq_epi8_mask(ultimate_back, _mm512_set1_epi8((char)back));
            integer = _mm512_mask_add_epi8(integer, mine, integer, tier0_shift_back(integer_raw, previous_integer, back));
            floating = _mm512_mask_add_epi8(floating, mine, floating, tier0_shift_back(floating_raw, previous_floating, back));
        }
        _mm512_mask_storeu_epi8(entries->absorbed + first, lanes, _mm512_maskz_mov_epi8(absorbed, _mm512_set1_epi8(1)));
        _mm512_mask_storeu_epi8(entries->integer_effects + first, lanes, integer);
        _mm512_mask_storeu_epi8(entries->floating_effects + first, lanes, floating);
        // P4: the depths, the exclusive prefix sums of the folded effects: in-register scans of bytes (log steps), plus
        // the depth the block starts at.
        __m512i integer_sum = _mm512_maskz_mov_epi8(lanes, integer);
        __m512i floating_sum = _mm512_maskz_mov_epi8(lanes, floating);
        const uint32_t span = count - first < 64 ? count - first : 64;
        for (uint32_t step = 1; step < span; step *= 2)
        {
            const __m512i zero = _mm512_setzero_si512();
            integer_sum = _mm512_add_epi8(integer_sum, tier0_shift_back(integer_sum, zero, step));
            floating_sum = _mm512_add_epi8(floating_sum, tier0_shift_back(floating_sum, zero, step));
        }
        const __m512i zero = _mm512_setzero_si512();
        const __m512i integer_depths = _mm512_add_epi8(tier0_shift_back(integer_sum, zero, 1), _mm512_set1_epi8((char)integer_depth));
        const __m512i floating_depths = _mm512_add_epi8(tier0_shift_back(floating_sum, zero, 1), _mm512_set1_epi8((char)floating_depth));
        _mm512_mask_storeu_epi8(entries->depths + first, lanes, integer_depths);
        _mm512_mask_storeu_epi8(entries->floating_depths + first, lanes, floating_depths);
        integer_depth += (int8_t)_mm_extract_epi8(_mm512_extracti32x4_epi32(integer_sum, 3), 15);
        floating_depth += (int8_t)_mm_extract_epi8(_mm512_extracti32x4_epi32(floating_sum, 3), 15);
        previous_ultimate = ultimate;
        previous_integer = integer_raw;
        previous_floating = floating_raw;
    }
}

// The mask stack's depths (Tier0Entries.mask_depths), 64 entries at a time: each entry's effect from its shape's codes
// (tier0_vector_shapes) and the classes, as P1 makes the other stacks' raw effects, an X86 entry's from its row (they
// are few, as calls are), and the depths their exclusive prefix sums, as P4 makes the others'. Its sums are bytes, the
// depths modulo 256 (a block's own sum among them, which rows of many masks take past an int8's range), exact while the
// depths stay below 256; and since an entry pushes one mask at most, the first entry that finds
// BUSTER_TIER0_MAX_MASK_DEPTH masks or more finds exactly that many, so that the highest of the bytes refuses what the
// twin refuses.
static Tier0Error tier0_vector_mask_depths(const Tier0Function* function, Tier0Entries* entries)
{
    const uint32_t count = function->count;
    const __m512i one = _mm512_set1_epi8(1);
    const __m512i zero = _mm512_setzero_si512();
    const __m512i masks = _mm512_set1_epi8(BUSTER_TYPED_CLASS_MASK);
    __m512i previous_classes = zero;
    __m512i highest = zero;
    int32_t depth = 0;
    for (uint32_t first = 0; first < count; first += 64)
    {
        const __mmask64 lanes = tier0_lanes(first, count);
        const __m512i kinds = tier0_bytes_at(function->kinds, first, count);
        const __m512i classes = tier0_bytes_at(function->classes, first, count);
        const __m512i classes_1 = tier0_shift_back(classes, previous_classes, 1);
        const __m512i shape = tier0_lookup(tier0_vector_shapes, kinds);
        const __m512i first_code = _mm512_and_si512(shape, _mm512_set1_epi8(3));
        const __m512i push_code = _mm512_and_si512(_mm512_srli_epi16(shape, 3), _mm512_set1_epi8(3));
        const __mmask64 mask = _mm512_cmpeq_epi8_mask(classes, masks);
        const __mmask64 mask_1 = _mm512_cmpeq_epi8_mask(classes_1, masks);
        const __mmask64 rows = _mm512_cmpeq_epi8_mask(kinds, _mm512_set1_epi8(BUSTER_TYPED_X86)) & lanes;
        const __mmask64 own = ~(_mm512_cmpeq_epi8_mask(kinds, _mm512_set1_epi8(BUSTER_TYPED_CALL)) |
                                _mm512_cmpeq_epi8_mask(kinds, _mm512_set1_epi8(BUSTER_TYPED_TAIL_CALL)) | rows) &
                              lanes;
        const __mmask64 returns_nothing = _mm512_cmpeq_epi8_mask(kinds, _mm512_set1_epi8(BUSTER_TYPED_RETURN)) & _mm512_testn_epi8_mask(classes, classes);
        const __mmask64 has_last = _mm512_test_epi8_mask(shape, _mm512_set1_epi8(4)) & ~returns_nothing;
        const __mmask64 pop_first = ((_mm512_cmpeq_epi8_mask(first_code, _mm512_set1_epi8(BUSTER_TIER0_STACK_CLASS)) & mask) |
                                     (_mm512_cmpeq_epi8_mask(first_code, _mm512_set1_epi8(BUSTER_TIER0_STACK_OPERAND)) & mask_1)) &
                                    own;
        const __mmask64 pop_last = has_last & mask_1 & own;
        const __mmask64 push = _mm512_cmpeq_epi8_mask(push_code, _mm512_set1_epi8(BUSTER_TIER0_STACK_CLASS)) & mask & own;
        __m512i effect = _mm512_maskz_mov_epi8(push, one);
        effect = _mm512_mask_sub_epi8(effect, pop_first, effect, one);
        effect = _mm512_mask_sub_epi8(effect, pop_last, effect, one);
        if (rows != 0)
        {
            int8_t effects[64];
            _mm512_storeu_si512(effects, effect);
            for (uint64_t left = rows; left != 0; left &= left - 1)
            {
                const uint32_t lane = (uint32_t)__builtin_ctzll(left);
                effects[lane] = (int8_t)tier0_mask_effect(function, first + lane);
            }
            effect = _mm512_loadu_si512(effects);
        }
        __m512i sum = effect;
        for (uint32_t step = 1; step < 64; step *= 2)
        {
            sum = _mm512_add_epi8(sum, tier0_shift_back(sum, zero, step));
        }
        const __m512i depths = _mm512_add_epi8(tier0_shift_back(sum, zero, 1), _mm512_set1_epi8((char)depth));
        _mm512_mask_storeu_epi8(entries->mask_depths + first, lanes, depths);
        highest = _mm512_max_epu8(highest, _mm512_maskz_mov_epi8(lanes, depths));
        depth += (int8_t)_mm_extract_epi8(_mm512_extracti32x4_epi32(sum, 3), 15);
        previous_classes = classes;
    }
    const uint32_t quarters[4] = {
        _mm512_reduce_max_epu32(_mm512_cvtepu8_epi32(_mm512_extracti32x4_epi32(highest, 0))),
        _mm512_reduce_max_epu32(_mm512_cvtepu8_epi32(_mm512_extracti32x4_epi32(highest, 1))),
        _mm512_reduce_max_epu32(_mm512_cvtepu8_epi32(_mm512_extracti32x4_epi32(highest, 2))),
        _mm512_reduce_max_epu32(_mm512_cvtepu8_epi32(_mm512_extracti32x4_epi32(highest, 3))),
    };
    uint32_t deepest = 0;
    for (uint32_t quarter = 0; quarter < 4; quarter += 1)
    {
        deepest = quarters[quarter] > deepest ? quarters[quarter] : deepest;
    }
    const uint32_t last = (uint8_t)depth;
    entries->mask_top = last > deepest ? last : deepest;
    return deepest >= BUSTER_TIER0_MAX_MASK_DEPTH ? TIER0_ERROR_DEPTH : TIER0_OK;
}

// A template's word (a slot's adds HOME_DEPENDENT and HOME_UNIFORM, in tier0_build_words).
static uint64_t tier0_template_word(uint32_t index)
{
    const Tier0TemplateInfo* info = &tier0_template_infos[index];
    const uint64_t depth = info->required_depth == BUSTER_TIER0_ANY_DEPTH ? BUSTER_TIER0_WORD_ANY_DEPTH : info->required_depth;
    const uint64_t k = info->k_offset == BUSTER_TIER0_NO_OFFSET ? BUSTER_TIER0_WORD_NO_OFFSET : info->k_offset;
    const uint64_t k_scale = info->k_scale == BUSTER_TIER0_NO_OFFSET ? BUSTER_TIER0_WORD_NO_OFFSET : info->k_scale;
    const uint64_t a = info->a_offset == BUSTER_TIER0_NO_OFFSET ? BUSTER_TIER0_WORD_NO_OFFSET : info->a_offset;
    const uint64_t b = info->b_offset != BUSTER_TIER0_NO_OFFSET ? info->b_offset : info->b_own != 0 ? 0 : BUSTER_TIER0_WORD_NO_OFFSET;
    uint64_t word = index;
    word |= depth << BUSTER_TIER0_WORD_DEPTH_SHIFT;
    word |= (uint64_t)info->integer_reach << BUSTER_TIER0_WORD_INTEGER_REACH_SHIFT;
    word |= (uint64_t)info->floating_reach << BUSTER_TIER0_WORD_FLOATING_REACH_SHIFT;
    word |= info->clobbers != 0 ? BUSTER_TIER0_WORD_CLOBBERS_RDX : 0;
    word |= (uint64_t)info->length << BUSTER_TIER0_WORD_LENGTH_SHIFT;
    word |= info->branch != 0xff ? BUSTER_TIER0_WORD_BRANCH | (uint64_t)info->branch << BUSTER_TIER0_WORD_BRANCH_SHIFT : 0;
    word |= info->fixup != 0xff ? BUSTER_TIER0_WORD_FIXUP | (uint64_t)info->fixup << BUSTER_TIER0_WORD_FIXUP_SHIFT : 0;
    word |= info->choice != 0xff
                ? BUSTER_TIER0_WORD_CHOICE | (uint64_t)info->choice << BUSTER_TIER0_WORD_CHOICE_SHIFT | (uint64_t)info->choice_row << BUSTER_TIER0_WORD_ROW_SHIFT
                : 0;
    word |= info->end != 0 ? BUSTER_TIER0_WORD_END : 0;
    word |= info->choice_static != 0 ? BUSTER_TIER0_WORD_CHOICE_STATIC : 0;
    word |= (uint64_t)info->choice_live << BUSTER_TIER0_WORD_LIVE_SHIFT;
    word |= k << BUSTER_TIER0_WORD_K_SHIFT | k_scale << BUSTER_TIER0_WORD_K_SCALE_SHIFT | a << BUSTER_TIER0_WORD_A_SHIFT | b << BUSTER_TIER0_WORD_B_SHIFT;
    return word;
}

// Every template's and slot's word, and the templates' masks. Returns false for a template the words can't hold: a fixed
// register besides rdx, a static choice immediate other than 0, a choice row past 63, or past 4,096 templates.
static bool tier0_build_words(void)
{
    bool valid = tier0_template_count <= BUSTER_TIER0_WORD_TEMPLATE + 1;
    for (uint32_t t = 0; t < tier0_template_count; t += 1)
    {
        const Tier0TemplateInfo* info = &tier0_template_infos[t];
        valid &= info->clobbers == 0 || info->clobbers == 1u << X86_REGISTER_RDX;
        valid &= info->choice_static == 0 || info->choice_immediate == 0;
        valid &= info->choice == 0xff || info->choice_row < 64;
        tier0_masks[t] = info->mask;
        tier0_template_words[t] = tier0_template_word(t);
    }
    for (uint32_t kind = 0; kind < BUSTER_TYPED_KIND_LIMIT; kind += 1)
    {
        for (uint32_t class = 0; class < BUSTER_TYPED_CLASS_LIMIT; class += 1)
        {
            for (uint32_t variant = 0; variant < BUSTER_TIER0_VARIANTS; variant += 1)
            {
                const uint16_t slot = tier0_slot(kind, class, variant);
                uint64_t word = BUSTER_TIER0_WORD_UNSUPPORTED;
                if (slot == BUSTER_TIER0_SLOT_DEFERRED)
                {
                    word = BUSTER_TIER0_WORD_DEFERRED | BUSTER_TIER0_WORD_NO_HOLES | BUSTER_TIER0_WORD_ANY_DEPTH << BUSTER_TIER0_WORD_DEPTH_SHIFT;
                }
                else if (slot != BUSTER_TIER0_SLOT_UNSUPPORTED)
                {
                    const uint32_t index = slot & BUSTER_TIER0_SLOT_TEMPLATE;
                    word = tier0_template_words[index];
                    if ((slot & BUSTER_TIER0_SLOT_HOME_DEPENDENT) != 0)
                    {
                        bool uniform = true;
                        for (uint32_t c = 1; c < 4; c += 1)
                        {
                            uniform &= ((tier0_template_words[index + c] ^ word) & BUSTER_TIER0_WORD_EMISSION) == 0;
                        }
                        word |= BUSTER_TIER0_WORD_HOME_DEPENDENT | (uniform ? BUSTER_TIER0_WORD_HOME_UNIFORM : 0);
                    }
                }
                tier0_slot_words[kind << 9 | class << 5 | variant] = word;
            }
        }
    }
    return valid;
}

// The homes of a function's locals for the vector passes: up to 32 in four registers, where a vpermt2q looks up 8 (two
// and a blend past 16), and gathered past 32.
typedef struct Tier0HomeTable Tier0HomeTable;
struct Tier0HomeTable
{
    __m512i homes[4];
    const Tier0Home* all;
    uint32_t count;
};

static Tier0HomeTable tier0_home_table(const Tier0Home* homes, uint32_t count)
{
    Tier0HomeTable table;
    for (uint32_t r = 0; r < 4; r += 1)
    {
        table.homes[r] = _mm512_maskz_loadu_epi64((__mmask8)tier0_lanes(8 * r, count), homes + 8 * r);
    }
    table.all = homes;
    table.count = count;
    return table;
}

// The homes of each lane's local, in the lanes of `valid` (0 in the others).
static __m512i tier0_home_lookup(const Tier0HomeTable* table, __m512i local, __mmask8 valid)
{
    __m512i home;
    if (table->count <= 16)
    {
        home = _mm512_maskz_permutex2var_epi64(valid, table->homes[0], local, table->homes[1]);
    }
    else if (table->count <= 32)
    {
        const __m512i low = _mm512_permutex2var_epi64(table->homes[0], local, table->homes[1]);
        const __m512i high = _mm512_permutex2var_epi64(table->homes[2], local, table->homes[3]);
        home = _mm512_maskz_mov_epi64(valid, _mm512_mask_blend_epi64(_mm512_test_epi64_mask(local, _mm512_set1_epi64(16)), low, high));
    }
    else
    {
        home = _mm512_mask_i64gather_epi64(_mm512_setzero_si512(), valid, local, table->all, 8);
    }
    return home;
}

// The value of the entry `offset` back (0 to 3) for each lane of a block, from the block's values and the block's before
// it: lane j reads lane 8 + j - offset of the pair (an offset of 7, none, reads a value no lane uses).
static __m512i tier0_value_back(__m512i previous, __m512i current, __m512i offset)
{
    return _mm512_permutex2var_epi64(previous, _mm512_sub_epi64(_mm512_set_epi64(15, 14, 13, 12, 11, 10, 9, 8), offset), current);
}

// The words of the eight entries from `first` (selection's): each one's slot's, gathered, or ABSORBED for an absorbed
// entry and for a lane past the entries (a block past them all loads and gathers nothing).
static inline __attribute__((always_inline)) __m512i tier0_select_words(const Tier0Entries* entries, uint64_t first, uint32_t count)
{
    const __mmask8 lanes = (__mmask8)tier0_lanes((int64_t)first, count);
    const __m256i kind = _mm256_and_si256(_mm256_cvtepu8_epi32(_mm_maskz_loadu_epi8(lanes, entries->key_kinds + first)), _mm256_set1_epi32(BUSTER_TYPED_KIND_LIMIT - 1));
    const __m256i class = _mm256_and_si256(_mm256_cvtepu8_epi32(_mm_maskz_loadu_epi8(lanes, entries->key_classes + first)), _mm256_set1_epi32(BUSTER_TYPED_CLASS_LIMIT - 1));
    const __m256i variant = _mm256_and_si256(_mm256_cvtepu8_epi32(_mm_maskz_loadu_epi8(lanes, entries->variants + first)), _mm256_set1_epi32(BUSTER_TIER0_VARIANTS - 1));
    const __m256i slot = _mm256_or_si256(_mm256_or_si256(_mm256_slli_epi32(kind, 9), _mm256_slli_epi32(class, 5)), variant);
    const __m128i taken = _mm_maskz_loadu_epi8(lanes, entries->absorbed + first);
    const __mmask8 own = lanes & (__mmask8)_mm_testn_epi8_mask(taken, taken);
    return _mm512_mask_i32gather_epi64(_mm512_set1_epi64((int64_t)(BUSTER_TIER0_WORD_ABSORBED | BUSTER_TIER0_WORD_NO_HOLES)), own, slot, tier0_slot_words, 8);
}

// Selection for the vector path, 8 entries at a time: each entry's word gathered from its slot's (an absorbed entry's
// ABSORBED), the depth checks (a template whose fixed registers need another depth is deferred), the depths each stack
// reaches and the fixed clobbers, as masks and lane maxima, and the deferred entries listed (Tier0Entries.
// deferred_entries); then the deferred entries' touches an entry at a time. `memory` and `realigned` are constants: the
// memory classes' values and a realigned frame, out of line (tier0_select_vector_memory).
static inline __attribute__((always_inline)) uint32_t tier0_select_vector_entries(const Tier0Function* function, Tier0Entries* entries, Tier0Frame* frame,
                                                                                  Tier0Error* error, bool memory, bool realigned)
{
    const uint32_t count = function->count;
    const uint8_t* depths = entries->depths;
    const uint8_t* floating_depths = entries->floating_depths;
    uint64_t* words = entries->words;
    uint32_t* listed = entries->deferred_entries;
    uint32_t deferred_count = 0;
    const __m256i lane_numbers = _mm256_set_epi32(7, 6, 5, 4, 3, 2, 1, 0);
    uint32_t unsupported = count;
    __m512i integer_top = _mm512_set1_epi64(-1);
    __m512i floating_top = _mm512_set1_epi64(-1);
    // The kept templates' words ORed together (for CLOBBERS_RDX), and the lanes with an unsupported entry in any block.
    __m512i kept_words = _mm512_setzero_si512();
    __mmask8 any_unsupported = 0;
    int32_t deferred_integer_top = -1;
    int32_t deferred_floating_top = -1;
    int32_t slot_top = -1;
    Tier0Tops convert_scratch[2] = { { -1, -1 }, { -1, -1 } };
    uint32_t clobbers = 0;
    uint32_t save_slots = 0;
    bool fixed = false;
    bool calls = false;
    bool moves = false;
    const __m512i three = _mm512_set1_epi64(3);
    const __m512i fifteen = _mm512_set1_epi64(15);
    const __m512i not_template = _mm512_set1_epi64((int64_t)(BUSTER_TIER0_WORD_ABSORBED | BUSTER_TIER0_WORD_DEFERRED | BUSTER_TIER0_WORD_UNSUPPORTED));
    // A block's words are gathered while the block before it is worked on (#2874): gathered in the block that reads
    // them, the block's work waited for the gather (on the 9700X, 0.7 cycles an entry of `sqlite3.c`).
    __m512i ahead = tier0_select_words(entries, 0, count);
    for (uint32_t first = 0; first < count; first += 8)
    {
        const __mmask8 lanes = (__mmask8)tier0_lanes(first, count);
        __m512i word = ahead;
        ahead = tier0_select_words(entries, (uint64_t)first + 8, count);
        const __m512i depth = _mm512_cvtepu8_epi64(_mm_maskz_loadu_epi8(lanes, depths + first));
        const __m512i floating = _mm512_cvtepu8_epi64(_mm_maskz_loadu_epi8(lanes, floating_depths + first));
        const __m512i required = _mm512_and_si512(_mm512_srli_epi64(word, BUSTER_TIER0_WORD_DEPTH_SHIFT), fifteen);
        const __mmask8 template = lanes & _mm512_testn_epi64_mask(word, not_template);
        const __mmask8 elsewhere = template & _mm512_cmpneq_epi64_mask(required, fifteen) & _mm512_cmpneq_epi64_mask(required, depth);
        word = _mm512_mask_or_epi64(word, elsewhere, word, _mm512_set1_epi64((int64_t)BUSTER_TIER0_WORD_DEFERRED));
        _mm512_mask_storeu_epi64(words + first, lanes, word);
        const __mmask8 kept = template & ~elsewhere;
        const __m512i integer_reach = _mm512_and_si512(_mm512_srli_epi64(word, BUSTER_TIER0_WORD_INTEGER_REACH_SHIFT), three);
        const __m512i floating_reach = _mm512_and_si512(_mm512_srli_epi64(word, BUSTER_TIER0_WORD_FLOATING_REACH_SHIFT), three);
        const __mmask8 reaches = kept & _mm512_test_epi64_mask(integer_reach, integer_reach);
        const __mmask8 floating_reaches = kept & _mm512_test_epi64_mask(floating_reach, floating_reach);
        integer_top = _mm512_mask_max_epi64(integer_top, reaches, integer_top, _mm512_sub_epi64(_mm512_add_epi64(depth, integer_reach), three));
        floating_top = _mm512_mask_max_epi64(floating_top, floating_reaches, floating_top, _mm512_sub_epi64(_mm512_add_epi64(floating, floating_reach), three));
        kept_words = _mm512_mask_or_epi64(kept_words, kept, kept_words, word);
        any_unsupported |= lanes & _mm512_test_epi64_mask(word, _mm512_set1_epi64((int64_t)BUSTER_TIER0_WORD_UNSUPPORTED));
        // The deferred entries, listed for their touches after the blocks (the list has room for 8 past its last entry).
        const __mmask8 deferred = lanes & _mm512_test_epi64_mask(word, _mm512_set1_epi64((int64_t)BUSTER_TIER0_WORD_DEFERRED));
        _mm256_storeu_si256((__m256i*)(listed + deferred_count), _mm256_maskz_compress_epi32(deferred, _mm256_add_epi32(_mm256_set1_epi32((int32_t)first), lane_numbers)));
        deferred_count += (uint32_t)__builtin_popcount(deferred);
    }
    // The deferred entries' touches, in order: a loop of their own, which the blocks'
    // loop doesn't wait on at a block's last deferred lane (#2874).
    for (uint32_t k = 0; k < deferred_count; k += 1)
    {
        const uint32_t i = listed[k];
        const int32_t entry_depth = depths[i];
        const int32_t entry_floating = floating_depths[i];
        if (function->kinds[i] == BUSTER_TYPED_CALL)
        {
            const uint32_t call = (uint32_t)function->values[i];
            const uint32_t call_first = function->call_first[call];
            const uint32_t argument_count = function->call_argument_counts[call];
            // Its floating arguments (tier0_class_floating's F32 and F64) counted 64 classes at a time, the first 64
            // whatever the call's number (#892): a class at a time, the loop's end was missed at a quarter of the calls on
            // the 9700X.
            uint32_t floating_arguments = 0;
            uint32_t a = 0;
            do
            {
                const uint32_t left = argument_count - a < 64 ? argument_count - a : 64;
                const __mmask64 live = (__mmask64)_bzhi_u64(~(uint64_t)0, left);
                const __m512i classes = _mm512_maskz_loadu_epi8(live, function->argument_classes + call_first + a);
                const uint64_t floating = _mm512_mask_cmpeq_epi8_mask(live, classes, _mm512_set1_epi8((char)BUSTER_TYPED_CLASS_F32)) |
                                          _mm512_mask_cmpeq_epi8_mask(live, classes, _mm512_set1_epi8((char)BUSTER_TYPED_CLASS_F64));
                floating_arguments += (uint32_t)__builtin_popcountll(floating);
                a += 64;
            } while (a < argument_count);
            const uint32_t integer_arguments = argument_count - floating_arguments;
            const int32_t below = entry_depth - (int32_t)integer_arguments - (function->call_targets[call] == 0 ? 1 : 0);
            const int32_t floating_below = entry_floating - (int32_t)floating_arguments;
            const uint32_t saved = tier0_call_saved(function, call, (uint32_t)below);
            const uint32_t slots = saved + (uint32_t)floating_below;
            save_slots = slots > save_slots ? slots : save_slots;
            const uint32_t result = tier0_stack(function->classes[i]);
            deferred_integer_top = result == 1 && below > deferred_integer_top ? below : deferred_integer_top;
            deferred_floating_top = result == 2 && floating_below > deferred_floating_top ? floating_below : deferred_floating_top;
            const Tier0AsmBody* body = tier0_call_body(function, call);
            clobbers |= BUSTER_TIER0_GENERAL_CALLER_SAVED | BUSTER_TIER0_XMM_ALL | (body != 0 ? body->touched : 0);
            calls = true;
        }
        else if (function->kinds[i] == BUSTER_TYPED_TAIL_CALL)
        {
            clobbers |= tier0_tail_clobbers(function, i);
        }
        else if (function->kinds[i] == BUSTER_TYPED_FENCE || function->kinds[i] == BUSTER_TYPED_ATOMIC_RMW)
        {
            // No register past its operands'.
        }
        else if (function->kinds[i] == BUSTER_TYPED_COPY)
        {
            const bool wide = function->values[i] > BUSTER_TIER0_COPY_NARROW_BYTES;
            const int32_t reach = (int32_t)entry_floating + (int32_t)tier0_copy_reach(function, i);
            deferred_integer_top = !wide && entry_depth > deferred_integer_top ? entry_depth : deferred_integer_top;
            deferred_floating_top = wide && reach > deferred_floating_top ? reach : deferred_floating_top;
        }
        else if (function->kinds[i] == BUSTER_TYPED_ATOMIC_CAS)
        {
            deferred_integer_top = entry_depth > deferred_integer_top ? entry_depth : deferred_integer_top;
        }
        else if (tier0_moves_stack(function->kinds[i]))
        {
            const bool leaf = function->kinds[i] == BUSTER_TYPED_STACK_SAVE || function->kinds[i] == BUSTER_TYPED_FRAME_ADDRESS;
            deferred_integer_top = leaf && entry_depth > deferred_integer_top ? entry_depth : deferred_integer_top;
            moves = true;
        }
        else if (memory && tier0_vector_entry(entries, i))
        {
            tier0_vector_tops(function, entries, i, &deferred_integer_top, &deferred_floating_top, &slot_top);
        }
        else if (memory && tier0_memory_entry(entries, i))
        {
            tier0_memory_tops(function, entries, i, &deferred_integer_top, &deferred_floating_top, &slot_top, &clobbers, &fixed);
        }
        else if (function->kinds[i] == BUSTER_TYPED_CONVERT)
        {
            Tier0Tops tops = { deferred_integer_top, deferred_floating_top };
            tier0_select_u64_convert(function->classes[i] == BUSTER_TYPED_CLASS_U64, entry_depth, entry_floating, realigned, &tops, convert_scratch);
            deferred_integer_top = tops.integer;
            deferred_floating_top = tops.floating;
        }
        else
        {
            clobbers |= 1u << X86_REGISTER_RAX | 1u << X86_REGISTER_RDX | 1u << X86_REGISTER_RCX;
            fixed = true;
        }
    }
    // The first unsupported entry, rare: a compile that fails.
    for (uint32_t i = 0; i < count && any_unsupported != 0 && unsupported == count; i += 1)
    {
        unsupported = (words[i] & BUSTER_TIER0_WORD_UNSUPPORTED) != 0 ? i : count;
    }
    // The frame pointer's depths.
    const bool kept = tier0_kept_pointer(function, calls);
    const bool pointer_depths = moves || (kept && !realigned);
    const Tier0Tops convert = convert_scratch[pointer_depths ? 1 : 0];
    deferred_integer_top = convert.integer > deferred_integer_top ? convert.integer : deferred_integer_top;
    deferred_floating_top = convert.floating > deferred_floating_top ? convert.floating : deferred_floating_top;
    if (function->argument_sizes != 0)
    {
        const Tier0Tops tops = tier0_select_scratch(function, entries, (Tier0Tops){ deferred_integer_top, deferred_floating_top });
        deferred_integer_top = tops.integer;
        deferred_floating_top = tops.floating;
    }
    const bool rdx = (_mm512_reduce_or_epi64(kept_words) & BUSTER_TIER0_WORD_CLOBBERS_RDX) != 0;
    const int64_t vector_integer_top = _mm512_reduce_max_epi64(integer_top);
    const int64_t vector_floating_top = _mm512_reduce_max_epi64(floating_top);
    const int32_t integer_reached = vector_integer_top > deferred_integer_top ? (int32_t)vector_integer_top : deferred_integer_top;
    const int32_t floating_reached = vector_floating_top > deferred_floating_top ? (int32_t)vector_floating_top : deferred_floating_top;
    clobbers |= rdx ? 1u << X86_REGISTER_RDX : 0;
    const int32_t depth_count = tier0_returns_twice_depths(function, tier0_integer_depth_count(realigned, pointer_depths));
    *error = integer_reached >= depth_count || floating_reached >= BUSTER_TIER0_FLOATING_DEPTHS || slot_top >= BUSTER_TIER0_INTEGER_DEPTHS ? TIER0_ERROR_DEPTH : TIER0_OK;
    frame->integer_top = integer_reached;
    frame->floating_top = floating_reached;
    frame->clobbers = clobbers | tier0_depth_registers(integer_reached, floating_reached) | function->context_call_registers;
    frame->save_slots = save_slots;
    frame->fixed_slots = fixed ? 2 : 0;
    frame->calls = calls;
    tier0_frame_registers(frame, moves, kept, depth_count);
    frame->swift_async = frame->pointer && function->swift_async_context;
    *error = *error == TIER0_OK && function->returns_twice && frame->based ? TIER0_ERROR_UNSUPPORTED : *error;
    // The list's count, which measuring takes as it is in a function without deep entries (#2874).
    entries->deferred_count = deferred_count;
    return unsupported;
}

// The vector selection of a function with values of the memory classes or a realigned frame, out of line.
static __attribute__((noinline)) uint32_t tier0_select_vector_memory(const Tier0Function* function, Tier0Entries* entries, Tier0Frame* frame, Tier0Error* error)
{
    return tier0_select_vector_entries(function, entries, frame, error, tier0_memory_function(function), frame->alignment_log2 != 0);
}

static uint32_t tier0_select_vector(const Tier0Function* function, Tier0Entries* entries, Tier0Frame* frame, Tier0Error* error)
{
    const bool rare = tier0_memory_function(function) || frame->alignment_log2 != 0;
    return rare ? tier0_select_vector_memory(function, entries, frame, error) : tier0_select_vector_entries(function, entries, frame, error, false, false);
}

// ---------------------------------------------------------------------------------------------------------------------
// The calls' memo (#2874's piece 3)
//
// A CALL entry's records (tier0_emit_call's) depend on its depths, its arguments' classes and locations, whether it is
// indirect or variadic (and al's count), whether a vzeroupper comes before it (tier0_call_zeroes_upper), its result's
// stack, and the save area: where the frame keeps the depths below its arguments across it. In a function without the memory classes' values, masks, aggregate arguments, deep entries or a
// setjmp's snapshots, and for a call to no asm body with no result object, nothing else: the save area's records are its
// first and its last ones (the saves, then the restores, a depth at a time), and the callee's symbol is its call record's
// reference. Such a call's records are kept, by those inputs as a key, in a table of the thread's; the first call with a
// key runs the emitter on a frame whose save area is at rsp + 0, and every call with it copies its records and puts the
// save area's base and displacements in them, and its callee in its reference. A table full, or a call of more arguments
// than the key holds, leaves the call to tier0_count_deferred and tier0_emit_deferred, which make the same records.
//
// The key is one 512-bit vector: quadword 0 the depths, the arguments' count, the flags (indirect, variadic, the result's
// stack, the vzeroupper) and al's count; quadwords 1 to 6 the arguments' locations as AbiLocation has them; the arguments' classes in
// quadword 7; zeros past them.
#define BUSTER_TIER0_CALL_MEMO_ARGUMENTS 6
// The table's slots (a power of two: an entry's index plus one in the low half, its key's hash's high half in the high
// half), its entries and its records. A key's records are at most BUSTER_TIER0_CALL_MEMO_RECORDS; the emitter stages at
// most BUSTER_TIER0_CALL_MEMO_STAGE, which a call of six arguments never reaches (25 saves and as many restores, 6
// extensions, 7 moves, al, the call and its result's move).
#define BUSTER_TIER0_CALL_MEMO_SLOTS 8192
#define BUSTER_TIER0_CALL_MEMO_ENTRIES 4096
#define BUSTER_TIER0_CALL_MEMO_POOL 65536
#define BUSTER_TIER0_CALL_MEMO_RECORDS 32
#define BUSTER_TIER0_CALL_MEMO_STAGE 96
// Tier0Entries.call_slots' value for a call the table doesn't give, and Tier0CallMemoEntry.call's for an indirect call.
#define BUSTER_TIER0_CALL_MEMO_NONE UINT32_MAX
#define BUSTER_TIER0_CALL_MEMO_INDIRECT 0xff

typedef struct Tier0CallMemoEntry Tier0CallMemoEntry;
struct Tier0CallMemoEntry
{
    __m512i key;
    // Its records in the pool, how many, how many of its first ones are saves (and as many of its last ones restores),
    // and its call record's index (BUSTER_TIER0_CALL_MEMO_INDIRECT for none).
    uint32_t first;
    uint8_t count;
    uint8_t saves;
    uint8_t call;
    uint8_t unused;
};

typedef struct Tier0CallMemo Tier0CallMemo;
struct Tier0CallMemo
{
    Arena arena;
    uint64_t* slots;
    Tier0CallMemoEntry* entries;
    X86Instruction* records;
    uint32_t entry_count;
    uint32_t record_count;
    // 0 before the thread's first use, 1 once its tables are reserved, 2 if they couldn't be (no call takes the table).
    uint8_t state;
};

// The thread's table, reserved at its first use and never given back: its keys are a call's inputs alone, so that it
// serves every function the thread compiles.
static _Thread_local Tier0CallMemo tier0_call_memo;

static bool tier0_call_memo_ready(Tier0CallMemo* memo)
{
    if (memo->state == 0)
    {
        // In base pages throughout: a thread touches the pages its calls' keys reach, not the tables whole.
        const uint64_t bytes = (uint64_t)BUSTER_TIER0_CALL_MEMO_SLOTS * sizeof(uint64_t) + (uint64_t)BUSTER_TIER0_CALL_MEMO_ENTRIES * sizeof(Tier0CallMemoEntry) +
                               ((uint64_t)BUSTER_TIER0_CALL_MEMO_POOL + 4) * sizeof(X86Instruction) + 256;
        const uint64_t pages = (bytes + BUSTER_ARENA_PAGE_BYTES - 1) & ~(BUSTER_ARENA_PAGE_BYTES - 1);
        memo->arena = arena_reserve_small(pages, pages);
        memo->entries = (Tier0CallMemoEntry*)arena_push(&memo->arena, (uint64_t)BUSTER_TIER0_CALL_MEMO_ENTRIES * sizeof(Tier0CallMemoEntry), 64);
        // The pool has room for a whole vector past its last record, which a copy's last load may read.
        memo->records = BUSTER_ARENA_PUSH_ARRAY(&memo->arena, X86Instruction, BUSTER_TIER0_CALL_MEMO_POOL + 4);
        memo->slots = BUSTER_ARENA_PUSH_ARRAY(&memo->arena, uint64_t, BUSTER_TIER0_CALL_MEMO_SLOTS);
        memo->entry_count = 0;
        memo->record_count = 0;
        memo->state = memo->entries != 0 && memo->records != 0 && memo->slots != 0 ? 1 : 2;
    }
    return memo->state == 1;
}

// The thread's table set aside and `memo` in its place (the one set aside returned): a test compiles a function with an
// empty table ((Tier0CallMemo){ 0 }, reserved at its first use) and puts the thread's back, so that the code a function
// gets doesn't depend on what the thread compiled before it (tier0_test_build). The caller releases a table it took
// back (its arena).
static __attribute__((unused)) Tier0CallMemo tier0_call_memo_swap(Tier0CallMemo memo)
{
    const Tier0CallMemo kept = tier0_call_memo;
    tier0_call_memo = memo;
    return kept;
}

// Whether a function's calls may take their records from the table: one without the memory classes' values, masks,
// aggregate arguments, deep entries or snapshots, once its frame is laid out.
static bool tier0_call_memo_function(const Tier0Function* function, const Tier0Entries* entries, const Tier0Frame* frame)
{
    return frame->calls && !frame->memory && !function->masks && function->argument_sizes == 0 && !function->returns_twice && frame->snapshot_bytes == 0 &&
           (function->context_call_registers & BUSTER_TIER0_SWIFT_ERROR_REGISTER) == 0 &&
           entries->deep == 0;
}

// How many of call row `call`'s arguments are floating values (tier0_emit_call's count).
static uint32_t tier0_call_floating_arguments(const Tier0Function* function, uint32_t call)
{
    const uint32_t first = function->call_first[call];
    const uint32_t count = function->call_argument_counts[call];
    uint32_t floating = 0;
    for (uint32_t a = 0; a < count; a += 1)
    {
        floating += tier0_class_floating(function->argument_classes[first + a]) ? 1 : 0;
    }
    return floating;
}

// Call entry i's entry in the thread's table, made by running the emitter where no call had its key yet:
// BUSTER_TIER0_CALL_MEMO_NONE where the call has no key (an asm body's, AVX-512 OpenCL, one with a result object or of more than
// BUSTER_TIER0_CALL_MEMO_ARGUMENTS arguments) or the table no room, and its records are then the emitter's. Its records'
// count goes to `records`, and its reference to `references`, as tier0_count_deferred's would.
static uint32_t tier0_call_memo_find(const Tier0Function* function, const Tier0Entries* entries, const Tier0Home* homes, uint32_t i, uint32_t* records,
                                     uint32_t* references)
{
    Tier0CallMemo* memo = &tier0_call_memo;
    const uint32_t call = (uint32_t)function->values[i];
    const uint32_t first = function->call_first[call];
    const uint32_t count = function->call_argument_counts[call];
    const bool indirect = function->call_targets[call] == 0;
    const bool variadic = function->call_variadic[call] != 0;
    const bool keyed = count <= BUSTER_TIER0_CALL_MEMO_ARGUMENTS && (function->call_asm == 0 || function->call_asm[call] == 0) &&
                       (function->call_result_objects == 0 || function->call_result_objects[call] == 0) && !tier0_call_avx512_ocl(function, call);
    uint32_t found = BUSTER_TIER0_CALL_MEMO_NONE;
    if (keyed && tier0_call_memo_ready(memo))
    {
        // The key: the header in quadword 0, the locations after it, the classes in quadword 7.
        const uint64_t header = (uint64_t)entries->depths[i] | (uint64_t)entries->floating_depths[i] << 8 | (uint64_t)count << 16 |
                                (uint64_t)((indirect ? 1u : 0u) | (variadic ? 2u : 0u) | tier0_stack(function->classes[i]) << 2 |
                                           (tier0_call_zeroes_upper(function, call) ? 16u : 0u)) << 24 |
                                (uint64_t)(variadic ? function->calls[call].vector_registers : 0) << 32 |
                                (uint64_t)(function->context_call_registers != 0) << 40 | (uint64_t)function->calls[call].result.callee_pop_slots << 48;
        const __mmask8 arguments = (__mmask8)_bzhi_u32(0xff, count);
        const __m512i locations = _mm512_maskz_loadu_epi64(arguments, function->argument_locations + first);
        const __m128i classes = _mm_maskz_loadu_epi8((__mmask16)arguments, function->argument_classes + first);
        __m512i key = _mm512_alignr_epi64(locations, _mm512_set1_epi64((int64_t)header), 7);
        key = _mm512_mask_broadcastq_epi64(key, 0x80, classes);
        // Its hash: each quadword times an odd constant of its own, folded together, then SplitMix64's finalizer.
        const __m512i odd = _mm512_set_epi64((int64_t)0x9E3779B97F4A7C15ull, (int64_t)0xbf58476d1ce4e5b9ull, (int64_t)0x94d049bb133111ebull,
                                             (int64_t)0xd6e8feb86659fd93ull, (int64_t)0xa0761d6478bd642full, (int64_t)0xe7037ed1a0b428dbull,
                                             (int64_t)0x8ebc6af09c88c6e3ull, (int64_t)0x589965cc75374cc3ull);
        const __m512i mixed = _mm512_mullo_epi64(_mm512_xor_si512(key, _mm512_srli_epi64(key, 29)), odd);
        uint64_t hash = (uint64_t)_mm512_reduce_add_epi64(mixed);
        hash = (hash ^ (hash >> 30)) * 0xbf58476d1ce4e5b9ull;
        hash = (hash ^ (hash >> 27)) * 0x94d049bb133111ebull;
        hash ^= hash >> 31;
        const uint64_t tag = hash & 0xffffffff00000000ull;
        uint32_t slot = (uint32_t)hash & (BUSTER_TIER0_CALL_MEMO_SLOTS - 1);
        bool probing = true;
        // Linear probing, which a slot left empty ends: the table never deletes, and its slots are at most half taken.
        while (probing)
        {
            const uint64_t taken = memo->slots[slot];
            const uint32_t index = (uint32_t)taken;
            const bool same = index != 0 && (taken & 0xffffffff00000000ull) == tag && _mm512_cmpneq_epi64_mask(memo->entries[index - 1].key, key) == 0;
            found = same ? index - 1 : found;
            probing = index != 0 && !same;
            slot = probing ? (slot + 1) & (BUSTER_TIER0_CALL_MEMO_SLOTS - 1) : slot;
        }
        if (found == BUSTER_TIER0_CALL_MEMO_NONE && memo->entry_count < BUSTER_TIER0_CALL_MEMO_ENTRIES && memo->entry_count < BUSTER_TIER0_CALL_MEMO_SLOTS / 2 &&
            memo->record_count + BUSTER_TIER0_CALL_MEMO_RECORDS <= BUSTER_TIER0_CALL_MEMO_POOL)
        {
            // The emitter's records on a frame whose save area is at rsp + 0: its saves' and restores' displacements are
            // then their offsets in the area, which a use adds the frame's to.
            Tier0Frame canonical;
            memset(&canonical, 0, sizeof(canonical));
            canonical.base = X86_REGISTER_RSP;
            X86Instruction staged[BUSTER_TIER0_CALL_MEMO_STAGE];
            LinkReference reference;
            memset(&reference, 0, sizeof(reference));
            Tier0Writer writer = { .records = staged, .references = &reference };
            tier0_emit_call(function, entries, &canonical, homes, i, false, false, false, &writer);
            const uint32_t floating_arguments = tier0_call_floating_arguments(function, call);
            const uint32_t below = entries->depths[i] - (count - floating_arguments) - (indirect ? 1u : 0u);
            const uint32_t floating_below = entries->floating_depths[i] - floating_arguments;
            const uint32_t saves = tier0_call_saved(function, call, below) + floating_below;
            if (writer.count <= BUSTER_TIER0_CALL_MEMO_RECORDS && 2 * saves <= writer.count && writer.reference_count == (indirect ? 0u : 1u))
            {
                Tier0CallMemoEntry* entry = &memo->entries[memo->entry_count];
                entry->key = key;
                entry->first = memo->record_count;
                entry->count = (uint8_t)writer.count;
                entry->saves = (uint8_t)saves;
                entry->call = indirect ? BUSTER_TIER0_CALL_MEMO_INDIRECT : (uint8_t)reference.instruction;
                entry->unused = 0;
                memcpy(memo->records + memo->record_count, staged, (uint64_t)writer.count * sizeof(X86Instruction));
                memo->record_count += writer.count;
                memo->entry_count += 1;
                memo->slots[slot] = tag | memo->entry_count;
                found = memo->entry_count - 1;
            }
        }
    }
    if (found != BUSTER_TIER0_CALL_MEMO_NONE)
    {
        const Tier0CallMemoEntry* entry = &memo->entries[found];
        *records = entry->count;
        *references += entry->call != BUSTER_TIER0_CALL_MEMO_INDIRECT ? 1 : 0;
    }
    return found;
}

// Call entry i's records from its entry in the thread's table, at writer's place, four records a vector: the save area's
// base and displacements put in its saves and restores (the first and the last `saves` records), and its callee in its
// call record's reference. Exactly its records are written: the entries after it have theirs in place already.
static void tier0_call_memo_write(const Tier0Function* function, const Tier0Frame* frame, uint32_t found, uint32_t i, Tier0Writer* writer)
{
    const Tier0CallMemo* memo = &tier0_call_memo;
    const Tier0CallMemoEntry* entry = &memo->entries[found];
    const X86Instruction* from = memo->records + entry->first;
    X86Instruction* out = writer->records + writer->count;
    const uint32_t count = entry->count;
    const uint32_t saves = entry->saves;
    // The saves' and restores' records as a bit each, then a displacement's dword and the rm byte of each, by its record's
    // bit: dword 1 and byte 9 of a record's 16 bytes. A displacement takes the area's offset in the frame and the bias
    // (tier0_spill's: their sum wraps as the displacement's 32 bits do), and rm the frame's base.
    const uint64_t spilled = _bzhi_u64(~0ull, saves) | (_bzhi_u64(~0ull, saves) << (count - saves));
    const __m512i addend = _mm512_set1_epi32((int32_t)(frame->save_area + (uint32_t)frame->bias));
    const __m512i base = _mm512_set1_epi8((char)frame->base);
    for (uint32_t r = 0; r < count; r += 4)
    {
        const uint32_t bits = (uint32_t)(spilled >> r) & 15;
        const __mmask8 lanes = (__mmask8)_bzhi_u32(0xff, 2 * (count - r));
        __m512i v = _mm512_maskz_loadu_epi64(lanes, from + r);
        v = _mm512_mask_add_epi32(v, (__mmask16)_pdep_u32(bits, 0x2222), v, addend);
        v = _mm512_mask_mov_epi8(v, _pdep_u64(bits, 0x0200020002000200ull), base);
        _mm512_mask_storeu_epi64(out + r, lanes, v);
    }
    if (entry->call != BUSTER_TIER0_CALL_MEMO_INDIRECT)
    {
        const uint32_t call = (uint32_t)function->values[i];
        writer->references[writer->reference_count] = (LinkReference){
            .instruction = writer->count + entry->call,
            .field = X86_FIXUP_DISPLACEMENT,
            .kind = BUSTER_LINK_FIXUP_CALL,
            .target = function->call_targets[call],
            .addend = 0,
        };
        writer->reference_count += 1;
    }
    writer->count += count;
}

// Measuring for the vector path, from the prologue's length on (#2874), in two loops for a function without deep
// entries:
// - the deferred entries selection listed (Tier0Entries.deferred_entries), in order: each one's length from the thread's
//   table of calls (tier0_call_memo_find) or from tier0_count_deferred (tier0_measure_listed);
// - 8 words at a time: a home-dependent entry's word is resolved to its homes' case (for a uniform slot, the case added
//   to the template; otherwise, the case's word gathered), a template's length is its word's and a deferred entry's the
//   first loop's, and the positions are the lengths' prefix sums in registers; the branch records', references' and
//   choice requests' counts come from popcounts.
// A deep entry is deferred after selection (tier0_select_deep), so a function with them lists its deferred entries in
// the words' loop again, then counts them, then sums the lengths in a third loop. The words' loop has no branch on its
// words and the list's none on the blocks, so that neither the gathers nor the calls' table lookups wait for each
// other's guards (a loop over the deferred lanes of each block mispredicted at its end). The last block's words and
// positions are stored whole, past the entries: emission expands every lane of a block, and a lane past the entries has
// template 0 and the end's position, which the epilogue overwrites. `memory` is Tier0Frame.memory and `deep` whether
// the function has deep entries (tier0_select_deep's): constants at each of tier0_measure_vector's four uses. The
// lengths of measuring's listed deferred entries (tier0_measure_vector_entries), in order: a call the thread's table
// gives (tier0_call_memo_find) its records' count, and its entry for emission; another its count's.
static inline __attribute__((always_inline)) void tier0_measure_listed(const Tier0Function* function, Tier0Entries* entries, const Tier0Home* homes,
                                                                       const uint32_t* listed, uint32_t deferred_count, bool memory, bool deep,
                                                                       Tier0Counts* counts)
{
    for (uint32_t k = 0; k < deferred_count; k += 1)
    {
        const uint32_t i = listed[k];
        uint32_t records = 0;
        const uint32_t found = entries->call_slots != 0 && entries->key_kinds[i] == BUSTER_TYPED_CALL ?
                                   tier0_call_memo_find(function, entries, homes, i, &records, &counts->references) :
                                   BUSTER_TIER0_CALL_MEMO_NONE;
        if (entries->call_slots != 0)
        {
            entries->call_slots[i] = found;
        }
        if (found == BUSTER_TIER0_CALL_MEMO_NONE)
        {
            records = deep && entries->deep[i] != 0 ? tier0_count_deep(function, entries, homes, i, counts)
                                                    : tier0_count_deferred(function, entries, i, memory, &counts->references, &counts->branches);
            if (__builtin_expect(entries->ocl_frame_pointer, 0) && function->kinds[i] == BUSTER_TYPED_CALL &&
                tier0_call_avx512_ocl(function, (uint32_t)function->values[i]))
            {
                counts->ocl_cfa_count += 2;
            }
        }
        entries->lengths[i] = records;
    }
}

static inline __attribute__((always_inline)) Tier0Counts tier0_measure_vector_entries(const Tier0Function* function, Tier0Entries* entries, const Tier0Home* homes,
                                                                                      uint32_t prologue, bool memory, bool deep)
{
    const uint32_t count = function->count;
    const uint64_t* values = function->values;
    uint64_t* words = entries->words;
    uint32_t* positions = entries->positions;
    uint32_t* lengths = entries->lengths;
    uint32_t* listed = entries->deferred_entries;
    const Tier0HomeTable table = tier0_home_table(homes, function->local_count);
    Tier0Counts counts = { 0 };
    const __m512i seven = _mm512_set1_epi64(7);
    const __m512i zero = _mm512_setzero_si512();
    const __m512i is_register = _mm512_set1_epi64((int64_t)(0xffull << (8 * offsetof(Tier0Home, is_register))));
    // Up to 64 locals, which of them are in registers as one mask: a lane's case is then a shift of it.
    const bool few = function->local_count <= 64;
    uint64_t registers = 0;
    for (uint32_t first = 0; first < function->local_count && few; first += 8)
    {
        const __m512i eight = _mm512_maskz_loadu_epi64((__mmask8)tier0_lanes(first, function->local_count), homes + first);
        registers |= (uint64_t)_mm512_test_epi64_mask(eight, is_register) << first;
    }
    const __m512i register_bits = _mm512_set1_epi64((int64_t)registers);
    const __m512i one = _mm512_set1_epi64(1);
    const __m256i lane_numbers = _mm256_set_epi32(7, 6, 5, 4, 3, 2, 1, 0);
    // Without deep entries, selection's list is the deferred entries': their lengths first.
    uint32_t deferred_count = deep ? 0 : entries->deferred_count;
    if (!deep)
    {
        tier0_measure_listed(function, entries, homes, listed, deferred_count, memory, deep, &counts);
    }
    __m512i carry = _mm512_set1_epi64(prologue);
    __m512i previous = zero;
    // The templates' counts, in registers of their own beside the listed entries' (`counts`, which tier0_measure_listed
    // stores a count at a time): added to those in place, two of the counts were loaded as one vector, which waited on
    // their two stores (#2874: 72 cycles a function on the 9700X).
    uint32_t branches = 0;
    uint32_t references = 0;
    uint32_t choices = 0;
    for (uint32_t first = 0; first < count; first += 8)
    {
        const __mmask8 lanes = (__mmask8)tier0_lanes(first, count);
        const __m512i current = _mm512_maskz_loadu_epi64(lanes, values + first);
        __m512i word = _mm512_maskz_loadu_epi64(lanes, words + first);
        const __mmask8 dependent = _mm512_test_epi64_mask(word, _mm512_set1_epi64((int64_t)BUSTER_TIER0_WORD_HOME_DEPENDENT)) &
                                   _mm512_testn_epi64_mask(word, _mm512_set1_epi64((int64_t)BUSTER_TIER0_WORD_DEFERRED));
        // #892: an empty `dependent` mask already makes every masked row below a no-op (its gather keeps its own guard),
        // so the block runs unconditionally rather than mispredicting the guard.
        const __m512i a_offset = _mm512_and_si512(_mm512_srli_epi64(word, BUSTER_TIER0_WORD_A_SHIFT), seven);
        const __m512i b_offset = _mm512_and_si512(_mm512_srli_epi64(word, BUSTER_TIER0_WORD_B_SHIFT), seven);
        const __mmask8 a_valid = dependent & _mm512_cmpneq_epi64_mask(a_offset, seven);
        const __mmask8 b_valid = dependent & _mm512_cmpneq_epi64_mask(b_offset, seven);
        const __m512i a_local = tier0_value_back(previous, current, a_offset);
        const __m512i b_local = tier0_value_back(previous, current, b_offset);
        __mmask8 a_register = 0;
        __mmask8 b_register = 0;
        if (few)
        {
            a_register = a_valid & _mm512_test_epi64_mask(_mm512_srlv_epi64(register_bits, a_local), one);
            b_register = b_valid & _mm512_test_epi64_mask(_mm512_srlv_epi64(register_bits, b_local), one);
        }
        else
        {
            a_register = _mm512_test_epi64_mask(tier0_home_lookup(&table, a_local, a_valid), is_register);
            b_register = _mm512_test_epi64_mask(tier0_home_lookup(&table, b_local, b_valid), is_register);
        }
        __m512i cases = _mm512_maskz_mov_epi64(a_register, one);
        cases = _mm512_mask_add_epi64(cases, b_register, cases, _mm512_set1_epi64(2));
        const __mmask8 uniform = dependent & _mm512_test_epi64_mask(word, _mm512_set1_epi64((int64_t)BUSTER_TIER0_WORD_HOME_UNIFORM));
        const __mmask8 gathered = dependent & ~uniform;
        word = _mm512_mask_add_epi64(word, uniform, word, cases);
        if (gathered != 0)
        {
            const __m512i index = _mm512_add_epi64(_mm512_and_si512(word, _mm512_set1_epi64((int64_t)BUSTER_TIER0_WORD_TEMPLATE)), cases);
            word = _mm512_mask_i64gather_epi64(word, gathered, index, tier0_template_words, 8);
        }
        word = _mm512_mask_andnot_epi64(word, dependent, _mm512_set1_epi64((int64_t)(BUSTER_TIER0_WORD_HOME_DEPENDENT | BUSTER_TIER0_WORD_HOME_UNIFORM)), word);
        _mm512_storeu_si512(words + first, word);
        const __mmask8 deferred = lanes & _mm512_test_epi64_mask(word, _mm512_set1_epi64((int64_t)BUSTER_TIER0_WORD_DEFERRED));
        const __mmask8 template = lanes & _mm512_testn_epi64_mask(word, _mm512_set1_epi64((int64_t)(BUSTER_TIER0_WORD_DEFERRED | BUSTER_TIER0_WORD_ABSORBED)));
        const __m512i length = _mm512_maskz_and_epi64(template, _mm512_srli_epi64(word, BUSTER_TIER0_WORD_LENGTH_SHIFT), seven);
        if (deep)
        {
            _mm256_storeu_si256((__m256i*)(lengths + first), _mm512_cvtepi64_epi32(length));
            // The list has room for 8 past its last entry: the compressed store writes 8.
            _mm256_storeu_si256((__m256i*)(listed + deferred_count), _mm256_maskz_compress_epi32(deferred, _mm256_add_epi32(_mm256_set1_epi32((int32_t)first), lane_numbers)));
            deferred_count += (uint32_t)__builtin_popcount(deferred);
        }
        else
        {
            // A deferred lane's length is the list's loop's; the block's positions its lengths' prefix sums from the carry.
            const __m512i all = _mm512_or_si512(length, _mm512_cvtepu32_epi64(_mm256_maskz_loadu_epi32(deferred, lengths + first)));
            __m512i sum = _mm512_add_epi64(all, _mm512_alignr_epi64(all, zero, 7));
            sum = _mm512_add_epi64(sum, _mm512_alignr_epi64(sum, zero, 6));
            sum = _mm512_add_epi64(sum, _mm512_alignr_epi64(sum, zero, 4));
            _mm256_storeu_si256((__m256i*)(positions + first), _mm512_cvtepi64_epi32(_mm512_add_epi64(carry, _mm512_sub_epi64(sum, all))));
            carry = _mm512_add_epi64(carry, _mm512_permutexvar_epi64(seven, sum));
        }
        branches += (uint32_t)__builtin_popcount(template & _mm512_test_epi64_mask(word, _mm512_set1_epi64((int64_t)BUSTER_TIER0_WORD_BRANCH)));
        references += (uint32_t)__builtin_popcount(template & _mm512_test_epi64_mask(word, _mm512_set1_epi64((int64_t)BUSTER_TIER0_WORD_FIXUP)));
        choices += (uint32_t)__builtin_popcount(template & _mm512_test_epi64_mask(word, _mm512_set1_epi64((int64_t)BUSTER_TIER0_WORD_CHOICE)));
        previous = current;
    }
    if (deep)
    {
        tier0_measure_listed(function, entries, homes, listed, deferred_count, memory, deep, &counts);
    }
    for (uint32_t first = 0; deep && first < count; first += 8)
    {
        const __mmask8 lanes = (__mmask8)tier0_lanes(first, count);
        const __m512i length = _mm512_cvtepu32_epi64(_mm256_maskz_loadu_epi32(lanes, lengths + first));
        __m512i sum = _mm512_add_epi64(length, _mm512_alignr_epi64(length, zero, 7));
        sum = _mm512_add_epi64(sum, _mm512_alignr_epi64(sum, zero, 6));
        sum = _mm512_add_epi64(sum, _mm512_alignr_epi64(sum, zero, 4));
        _mm256_storeu_si256((__m256i*)(positions + first), _mm512_cvtepi64_epi32(_mm512_add_epi64(carry, _mm512_sub_epi64(sum, length))));
        carry = _mm512_add_epi64(carry, _mm512_permutexvar_epi64(seven, sum));
    }
    entries->record_count = (uint64_t)_mm_cvtsi128_si64(_mm512_castsi512_si128(carry));
    positions[count] = (uint32_t)entries->record_count;
    entries->deferred_count = deferred_count;
    const Tier0Counts all = {
        counts.branches + branches,
        counts.references + references,
        counts.choices + choices,
        counts.ocl_cfa_count,
    };
    return all;
}

// The vector measuring of a function with values of the memory classes, out of line.
static __attribute__((noinline)) Tier0Counts tier0_measure_vector_memory(const Tier0Function* function, Tier0Entries* entries, const Tier0Home* homes, uint32_t prologue)
{
    return tier0_measure_vector_entries(function, entries, homes, prologue, true, false);
}

// And of a function with deep entries.
static __attribute__((noinline)) Tier0Counts tier0_measure_vector_deep(const Tier0Function* function, Tier0Entries* entries, const Tier0Home* homes, uint32_t prologue)
{
    return tier0_measure_vector_entries(function, entries, homes, prologue, false, true);
}

// And of a function with both.
static __attribute__((noinline)) Tier0Counts tier0_measure_vector_memory_deep(const Tier0Function* function, Tier0Entries* entries, const Tier0Home* homes,
                                                                              uint32_t prologue)
{
    return tier0_measure_vector_entries(function, entries, homes, prologue, true, true);
}

static Tier0Counts tier0_measure_vector(const Tier0Function* function, Tier0Entries* entries, const Tier0Home* homes, uint32_t prologue, bool memory)
{
    return memory && entries->deep != 0 ? tier0_measure_vector_memory_deep(function, entries, homes, prologue)
           : memory                     ? tier0_measure_vector_memory(function, entries, homes, prologue)
           : entries->deep != 0         ? tier0_measure_vector_deep(function, entries, homes, prologue)
                                        : tier0_measure_vector_entries(function, entries, homes, prologue, false, false);
}

// A template branch's target as emission's blocks write it (tier0_emit_vector_entries): its entry with this bit, which no
// record index has, until tier0_branch_targets puts the entry's position in its place.
#define BUSTER_TIER0_TARGET_ENTRY 0x80000000u

// The template branches' targets, entries (BUSTER_TIER0_TARGET_ENTRY) until every block is done, made their positions,
// 16 targets a gather; the others (the prologue's, a deferred entry's) are record indices already, and kept.
static void tier0_branch_targets(uint32_t* targets, uint32_t count, const uint32_t* positions)
{
    for (uint32_t first = 0; first < count; first += 16)
    {
        // (bzhi reads its index's low byte alone: a count of 256 or more left must not wrap.)
        const __mmask16 lanes = count - first >= 16 ? (__mmask16)0xffff : (__mmask16)_bzhi_u32(0xffff, count - first);
        const __m512i target = _mm512_maskz_loadu_epi32(lanes, targets + first);
        const __mmask16 entries = lanes & _mm512_test_epi32_mask(target, _mm512_set1_epi32((int32_t)BUSTER_TIER0_TARGET_ENTRY));
        const __m512i entry = _mm512_andnot_si512(_mm512_set1_epi32((int32_t)BUSTER_TIER0_TARGET_ENTRY), target);
        _mm512_mask_storeu_epi32(targets + first, lanes, _mm512_mask_i32gather_epi32(target, entries, entry, positions, 4));
    }
}

// One lane of emission: entry i's template expanded from `pair` (its hole block in the low 256 bits, or in the high ones
// for an odd lane, whose indices take 32 more), stored at its position, and its choice record's reg, rm, index and mode
// bytes put in dword `lane` of `fields`. A lane of an absorbed or deferred entry, or past the entries, expands its word's
// template too: the later lanes, the deferred entries and the epilogue write over whatever it stores.
static inline __attribute__((always_inline)) __m512i tier0_expand(const uint64_t* words, const uint32_t* positions, X86Instruction* records, uint32_t i, uint32_t lane,
                                                                 __m512i pair, __m512i choice_fields, __m512i fields)
{
    const uint32_t index = (uint32_t)(words[i] & BUSTER_TIER0_WORD_TEMPLATE);
    const __m512i compiled = _mm512_load_si512(tier0_compiled[index].bytes);
    const __m512i indices = (lane & 1) != 0 ? _mm512_or_si512(compiled, _mm512_set1_epi8(32)) : compiled;
    const __m512i record = _mm512_mask_blend_epi8(tier0_masks[index], compiled, _mm512_permutexvar_epi8(indices, pair));
    _mm512_storeu_si512(records + positions[i], record);
    return _mm512_mask_permutexvar_epi32(fields, (__mmask16)(1u << lane), choice_fields, record);
}

// Emission for the vector path, 8 entries at a time:
// - the hole blocks are computed in vectors (K from the values 0 to 3 entries back, A and B from the homes, the
//   registers from the depths' windows) and moved by vpermt2q into four registers of two blocks each;
// - every lane is expanded (tier0_expand), in order, so that each store writes over the ones before it that ran into its
//   records;
// - the choice requests are compressed into their columns, their contexts read from the expanded records;
// - the branches, then the references and the deferred entries, are written an entry at a time in order, the deferred
//   entries over what the lanes stored at their places.
// `deep` is whether the function has deep entries: then the branch and request counts go to their emitter in the writer
// and back, and since a block's deep entries' branches come after its templates', the branch columns are sorted last
// (tier0_sort_branches), as they are where an asm body has branches (a deferred entry's, #1839).
static inline __attribute__((always_inline)) void tier0_emit_vector_entries(const Tier0Function* function, const Tier0Entries* entries, const Tier0Frame* frame,
                                                                           const Tier0Home* homes, const uint32_t* references, Tier0Code* code, Tier0Choices* choices,
                                                                           bool deep)
{
    const uint32_t count = function->count;
    const uint64_t* values = function->values;
    const uint64_t* words = entries->words;
    const uint32_t* positions = entries->positions;
    const uint8_t* depths = entries->depths;
    const uint8_t* floating_depths = entries->floating_depths;
    X86Instruction* records = code->records;
    uint32_t* branch_records = code->branches;
    uint32_t* targets = code->targets;
    LinkReference* links = code->references;
    uint32_t* choice_records = choices->records;
    uint16_t* rows = choices->rows;
    int64_t* choice_values = choices->values;
    uint16_t* contexts = choices->contexts;
    const Tier0HomeTable table = tier0_home_table(homes, function->local_count);
    Tier0Writer writer = {
        .records = records,
        .references = links,
        .branches = branch_records,
        .targets = targets,
        .choices = choices,
        .frame_temporaries = frame->interrupt != 0,
        .temporaries = frame->temporaries,
        .asm_labels = code->asm_label_records,
        .ocl_frame = frame,
        .ocl_cfa_boundaries = code->ocl_cfa_boundaries,
    };
    tier0_emit_prologue(function, frame, homes, references, &writer);
    // The body's branches after the prologue's (a probe's loop's, #177).
    uint32_t branches = writer.branch_count;
    uint32_t requests = 0;
    uint32_t deferred_count = 0;
    const __m512i seven = _mm512_set1_epi64(7);
    const __m512i zero = _mm512_setzero_si512();
    const __m512i integer_low = _mm512_load_si512(tier0_integer_window);
    const __m512i integer_high = _mm512_load_si512(tier0_integer_window + 16);
    const __m512i floating_low = _mm512_load_si512(tier0_floating_window);
    const __m512i floating_high = _mm512_load_si512(tier0_floating_window + 16);
    const __m512i interleave_low = _mm512_set_epi64(11, 3, 10, 2, 9, 1, 8, 0);
    const __m512i interleave_high = _mm512_set_epi64(15, 7, 14, 6, 13, 5, 12, 4);
    const __m512i pair_low = _mm512_set_epi64(11, 10, 3, 2, 9, 8, 1, 0);
    const __m512i pair_high = _mm512_set_epi64(15, 14, 7, 6, 13, 12, 5, 4);
    __m512i previous = zero;
    for (uint32_t first = 0; first < count; first += 8)
    {
        const __mmask8 lanes = (__mmask8)tier0_lanes(first, count);
        const __m512i current = _mm512_maskz_loadu_epi64(lanes, values + first);
        const __m512i word = _mm512_loadu_si512(words + first);
        const __m512i k_offset = _mm512_and_si512(_mm512_srli_epi64(word, BUSTER_TIER0_WORD_K_SHIFT), seven);
        const __m512i k_scale = _mm512_and_si512(_mm512_srli_epi64(word, BUSTER_TIER0_WORD_K_SCALE_SHIFT), seven);
        const __m512i a_offset = _mm512_and_si512(_mm512_srli_epi64(word, BUSTER_TIER0_WORD_A_SHIFT), seven);
        const __m512i b_offset = _mm512_and_si512(_mm512_srli_epi64(word, BUSTER_TIER0_WORD_B_SHIFT), seven);
        const __m512i k_value = _mm512_maskz_mov_epi64(_mm512_cmpneq_epi64_mask(k_offset, seven), tier0_value_back(previous, current, k_offset));
        const __m512i scale = _mm512_mask_mov_epi64(_mm512_set1_epi64(1), _mm512_cmpneq_epi64_mask(k_scale, seven), tier0_value_back(previous, current, k_scale));
        const __m512i k = _mm512_mullo_epi64(k_value, scale);
        const __m512i a = tier0_home_lookup(&table, tier0_value_back(previous, current, a_offset), lanes & _mm512_cmpneq_epi64_mask(a_offset, seven));
        const __m512i b = tier0_home_lookup(&table, tier0_value_back(previous, current, b_offset), lanes & _mm512_cmpneq_epi64_mask(b_offset, seven));
        const __m512i depth = _mm512_cvtepu8_epi32(_mm_maskz_loadu_epi8(lanes, depths + first));
        const __m512i floating = _mm512_cvtepu8_epi32(_mm_maskz_loadu_epi8(lanes, floating_depths + first));
        const __m512i integer_window = _mm512_permutex2var_epi32(integer_low, depth, integer_high);
        const __m512i floating_window = _mm512_permutex2var_epi32(floating_low, floating, floating_high);
        const __m512i registers = _mm512_or_si512(_mm512_cvtepu32_epi64(_mm512_castsi512_si256(integer_window)),
                                                  _mm512_slli_epi64(_mm512_cvtepu32_epi64(_mm512_castsi512_si256(floating_window)), 24));
        // The blocks: K and A interleaved, B and the registers interleaved, then each pair of entries' quadwords.
        const __m512i ka_low = _mm512_permutex2var_epi64(k, interleave_low, a);
        const __m512i ka_high = _mm512_permutex2var_epi64(k, interleave_high, a);
        const __m512i br_low = _mm512_permutex2var_epi64(b, interleave_low, registers);
        const __m512i br_high = _mm512_permutex2var_epi64(b, interleave_high, registers);
        const __m512i pair0 = _mm512_permutex2var_epi64(ka_low, pair_low, br_low);
        const __m512i pair1 = _mm512_permutex2var_epi64(ka_low, pair_high, br_low);
        const __m512i pair2 = _mm512_permutex2var_epi64(ka_high, pair_low, br_high);
        const __m512i pair3 = _mm512_permutex2var_epi64(ka_high, pair_high, br_high);
        const __m512i at = _mm512_and_si512(_mm512_srli_epi64(word, BUSTER_TIER0_WORD_CHOICE_SHIFT), _mm512_set1_epi64(3));
        const __m512i choice_fields = _mm512_castsi256_si512(_mm512_cvtepi64_epi32(_mm512_add_epi64(_mm512_slli_epi64(at, 2), _mm512_set1_epi64(2))));
        __m512i fields = zero;
        fields = tier0_expand(words, positions, records, first + 0, 0, pair0, choice_fields, fields);
        fields = tier0_expand(words, positions, records, first + 1, 1, pair0, choice_fields, fields);
        fields = tier0_expand(words, positions, records, first + 2, 2, pair1, choice_fields, fields);
        fields = tier0_expand(words, positions, records, first + 3, 3, pair1, choice_fields, fields);
        fields = tier0_expand(words, positions, records, first + 4, 4, pair2, choice_fields, fields);
        fields = tier0_expand(words, positions, records, first + 5, 5, pair2, choice_fields, fields);
        fields = tier0_expand(words, positions, records, first + 6, 6, pair3, choice_fields, fields);
        fields = tier0_expand(words, positions, records, first + 7, 7, pair3, choice_fields, fields);
        const __mmask8 template = lanes & _mm512_testn_epi64_mask(word, _mm512_set1_epi64((int64_t)(BUSTER_TIER0_WORD_DEFERRED | BUSTER_TIER0_WORD_ABSORBED)));
        const __mmask8 choice = template & _mm512_test_epi64_mask(word, _mm512_set1_epi64((int64_t)BUSTER_TIER0_WORD_CHOICE));
        // #892: an empty `choice` mask already makes the compressed columns' stores dead (their 8-entry tail room takes
        // the lanes) and `requests` keeps its count, so the block runs unconditionally rather than mispredicting the guard.
        {
            // The context of each request (tier0_choice_context's) from its record's rm and mode, then the four columns
            // compressed, each stored whole (the columns have room for 8 past the last request).
            const __m512i position = _mm512_cvtepu32_epi64(_mm256_loadu_si256((const __m256i*)(positions + first)));
            const __m512i chosen = _mm512_cvtepu32_epi64(_mm512_castsi512_si256(fields));
            const __m512i rm = _mm512_and_si512(_mm512_srli_epi64(chosen, 8), _mm512_set1_epi64(0xff));
            const __m512i mode = _mm512_srli_epi64(chosen, 24);
            const __mmask8 direct = _mm512_cmpeq_epi64_mask(mode, _mm512_set1_epi64(BUSTER_X86_REGISTER_DIRECT));
            const __mmask8 accumulator = direct & _mm512_cmpeq_epi64_mask(rm, _mm512_set1_epi64(X86_REGISTER_RAX));
            __m512i context = _mm512_or_si512(_mm512_set1_epi64(tier0_inc_dec), _mm512_and_si512(_mm512_srli_epi64(word, BUSTER_TIER0_WORD_LIVE_SHIFT), _mm512_set1_epi64(0x3f)));
            context = _mm512_mask_or_epi64(context, direct, context, _mm512_set1_epi64(BUSTER_X86_CONTEXT_REGISTER));
            context = _mm512_mask_or_epi64(context, accumulator, context, _mm512_set1_epi64(BUSTER_X86_CONTEXT_ACCUMULATOR));
            const __mmask8 dynamic = choice & _mm512_testn_epi64_mask(word, _mm512_set1_epi64((int64_t)BUSTER_TIER0_WORD_CHOICE_STATIC));
            _mm256_storeu_si256((__m256i*)(choice_records + requests), _mm256_maskz_compress_epi32(choice, _mm512_cvtepi64_epi32(_mm512_add_epi64(position, at))));
            _mm_storeu_si128((__m128i*)(rows + requests), _mm_maskz_compress_epi16(choice, _mm512_cvtepi64_epi16(_mm512_srli_epi64(word, BUSTER_TIER0_WORD_ROW_SHIFT))));
            _mm512_storeu_si512(choice_values + requests, _mm512_maskz_compress_epi64(choice, _mm512_maskz_mov_epi64(dynamic, k)));
            _mm_storeu_si128((__m128i*)(contexts + requests), _mm_maskz_compress_epi16(choice, _mm512_cvtepi64_epi16(context)));
            requests += (uint32_t)__builtin_popcount(choice);
        }
        // #892: the branches' records and targets stored compressed, as the choices' columns are — each lane's
        // (position + branch field) and its target's entry, rather than a lane-at-a-time loop whose exit mispredicts.
        // Both columns have room for 8 past the last branch. A target entry carries BUSTER_TIER0_TARGET_ENTRY, and its
        // position takes its place once every block is done (tier0_branch_targets, #2874): one gather a block (#975's,
        // of the positions), with or without a branch in it, cost more than one a column of 16 targets.
        const __mmask8 branch = template & _mm512_test_epi64_mask(word, _mm512_set1_epi64((int64_t)BUSTER_TIER0_WORD_BRANCH));
        const __m512i branch_position = _mm512_cvtepu32_epi64(_mm256_loadu_si256((const __m256i*)(positions + first)));
        const __m512i branch_field = _mm512_and_si512(_mm512_srli_epi64(word, BUSTER_TIER0_WORD_BRANCH_SHIFT), _mm512_set1_epi64(3));
        _mm256_storeu_si256((__m256i*)(branch_records + branches),
                            _mm256_maskz_compress_epi32(branch, _mm512_cvtepi64_epi32(_mm512_add_epi64(branch_position, branch_field))));
        const __mmask8 branch_end = _mm512_test_epi64_mask(word, _mm512_set1_epi64((int64_t)BUSTER_TIER0_WORD_END));
        const __m512i branch_target = _mm512_mask_mov_epi64(_mm512_and_si512(current, _mm512_set1_epi64(0xffffffff)), branch_end, _mm512_set1_epi64(count));
        const __m512i target_entry = _mm512_or_si512(branch_target, _mm512_set1_epi64(BUSTER_TIER0_TARGET_ENTRY));
        _mm256_storeu_si256((__m256i*)(targets + branches), _mm256_maskz_compress_epi32(branch, _mm512_cvtepi64_epi32(target_entry)));
        branches += (uint32_t)__builtin_popcount(branch);
        // The references and, in a function with deep entries, the deferred entries, in entry order: a call's references
        // come where its records do. Another function's deferred entries are written after the blocks.
        const uint32_t deferred = deep ? lanes & _mm512_test_epi64_mask(word, _mm512_set1_epi64((int64_t)BUSTER_TIER0_WORD_DEFERRED)) : 0;
        uint32_t rest = deferred | (template & _mm512_test_epi64_mask(word, _mm512_set1_epi64((int64_t)BUSTER_TIER0_WORD_FIXUP)));
        while (rest != 0)
        {
            const uint32_t lane = (uint32_t)__builtin_ctz(rest);
            rest &= rest - 1;
            const uint32_t i = first + lane;
            if ((deferred >> lane & 1) != 0)
            {
                writer.count = positions[i];
                writer.branch_count = branches;
                choices->count = requests;
                tier0_emit_deferred_deep(function, entries, frame, homes, i, &writer);
                branches = writer.branch_count;
                requests = choices->count;
                deferred_count += 1;
            }
            else
            {
                const Tier0TemplateInfo* info = &tier0_template_infos[words[i] & BUSTER_TIER0_WORD_TEMPLATE];
                links[writer.reference_count] = (LinkReference){
                    .instruction = positions[i] + (uint32_t)(words[i] >> BUSTER_TIER0_WORD_FIXUP_SHIFT & 3),
                    .field = info->fixup_field,
                    .kind = info->fixup_kind,
                    .target = (SymbolId)values[i],
                    .addend = 0,
                };
                writer.reference_count += 1;
            }
        }
        previous = current;
    }
    // A function without deep entries: its deferred entries in order (selection's list, Tier0Entries.deferred_entries),
    // each over what the lanes stored at its place, in a loop of their own (#2874), as selection's and measuring's are.
    // Their references go to a column of their own, then into the templates' by instruction from the end: their records
    // are each an entry's, so that the order is the entries' as it was. A probed ALLOCA's loop's branches (#177) and an
    // asm body's (#1839) come after the templates', which the sort below puts in order, as a deep entry's.
    if (!deep)
    {
        // With no template's reference (most functions), they go in place, with nothing to merge.
        const uint32_t template_references = writer.reference_count;
        LinkReference* side = template_references != 0 ? entries->deferred_references : links;
        writer.references = side;
        writer.reference_count = 0;
        for (uint32_t k = 0; k < entries->deferred_count; k += 1)
        {
            const uint32_t i = entries->deferred_entries[k];
            writer.count = positions[i];
            if (entries->call_slots != 0 && entries->key_kinds[i] == BUSTER_TYPED_CALL && entries->call_slots[i] != BUSTER_TIER0_CALL_MEMO_NONE)
            {
                tier0_call_memo_write(function, frame, entries->call_slots[i], i, &writer);
            }
            else
            {
                writer.branch_count = branches;
                tier0_emit_deferred(function, entries, frame, homes, i, &writer);
                branches = writer.branch_count;
            }
        }
        deferred_count += entries->deferred_count;
        const uint32_t deferred_references = writer.reference_count;
        uint32_t from_templates = template_references;
        uint32_t from_side = deferred_references;
        for (uint32_t at = template_references + deferred_references; side != links && from_side > 0; at -= 1)
        {
            const bool template_last = from_templates > 0 && links[from_templates - 1].instruction > side[from_side - 1].instruction;
            links[at - 1] = template_last ? links[from_templates - 1] : side[from_side - 1];
            from_templates -= template_last ? 1 : 0;
            from_side -= template_last ? 0 : 1;
        }
        writer.references = links;
        writer.reference_count = template_references + deferred_references;
    }
    writer.count = positions[count];
    // The epilogue's branch (a guard check's, #3558), a record's target, after the body's.
    writer.branch_count = branches;
    tier0_emit_epilogue(function, entries, frame, homes, &writer);
    branches = writer.branch_count;
    tier0_branch_targets(targets, branches, positions);
    // An asm body's own branches (#1839) are a deferred entry's, written after the branches of the entries after it.
    bool body_branches = false;
    for (uint32_t b = 0; b < function->asm_body_count && function->asm_bodies != 0; b += 1)
    {
        body_branches |= function->asm_bodies[b].branch_count != 0;
    }
    // A guarded frame's musttail calls have branches of their own too (#3558), deferred entries' among the templates'.
    if (deep || frame->probe || body_branches || frame->guard)
    {
        tier0_sort_branches(branch_records, targets, branches);
    }
    code->branch_count = branches;
    code->reference_count = writer.reference_count;
    code->ocl_cfa_count = writer.ocl_cfa_count;
    code->deferred += deferred_count;
    choices->count = requests;
}

// The vector emission of a function with deep entries, out of line.
static __attribute__((noinline)) void tier0_emit_vector_deep(const Tier0Function* function, const Tier0Entries* entries, const Tier0Frame* frame, const Tier0Home* homes,
                                                             const uint32_t* references, Tier0Code* code, Tier0Choices* choices)
{
    tier0_emit_vector_entries(function, entries, frame, homes, references, code, choices, true);
}

static void tier0_emit_vector(const Tier0Function* function, const Tier0Entries* entries, const Tier0Frame* frame, const Tier0Home* homes, const uint32_t* references,
                              Tier0Code* code, Tier0Choices* choices)
{
    if (entries->deep != 0)
    {
        tier0_emit_vector_deep(function, entries, frame, homes, references, code, choices);
    }
    else
    {
        tier0_emit_vector_entries(function, entries, frame, homes, references, code, choices, false);
    }
}

// The front: the entries' columns and the passes' bitsets from `scratch`, then the labels, P0 to P4 and the masks'
// depths, which the selection and the passes after it read (Tier0Entries). Inlined into each caller
// (tier0_job_front; the tests and the entries' census, which read the columns), so that the compile's own passes
// keep one caller each.
static inline __attribute__((always_inline)) Tier0Error tier0_vector_front(const Tier0Function* function, Arena* scratch, Tier0Entries* entries)
{
    const uint32_t count = function->count;
    const uint32_t blocks = (count + 63) / 64;
    Tier0Bits bits;
    memset(&bits, 0, sizeof(bits));
    bits.blocks = blocks;
    uint64_t** columns[] = { &bits.fits, &bits.count, &bits.zero, &bits.size, &bits.product, &bits.same, &bits.sib, &bits.sequential, &bits.labels, &bits.leaf,
                             &bits.home_const, &bits.one, &bits.two, &bits.rmw };
    bool pushed = tier0_push_entries(entries, scratch, count);
    // A word past the blocks for the labels' target past the last entry (the function's end).
    const uint64_t words = (uint64_t)blocks + 2;
    uint64_t* column_words = BUSTER_ARENA_PUSH_ARRAY(scratch, uint64_t, words * BUSTER_ARRAY_LENGTH(columns));
    pushed = pushed && column_words != 0;
    if (column_words != 0)
    {
        tier0_clear(column_words, words * BUSTER_ARRAY_LENGTH(columns) * sizeof(uint64_t));
        for (uint32_t c = 0; c < BUSTER_ARRAY_LENGTH(columns); c += 1)
        {
            *columns[c] = column_words + words * c;
        }
    }
    bits.sib_log2 = BUSTER_ARENA_PUSH_ARRAY(scratch, uint8_t, (uint64_t)blocks * 64 + 64);
    Tier0Error error = pushed && bits.sib_log2 != 0 ? TIER0_OK : TIER0_ERROR_MEMORY;
    if (error == TIER0_OK)
    {
        tier0_vector_labels(function, entries->deferred_entries, bits.labels);
        entries->labels = bits.labels;
        tier0_vector_values(function, &bits);
        const bool absorbing = tier0_vector_fuse(function, &bits, entries);
        if (function->vectors)
        {
            tier0_operation_effects(function, entries);
        }
        tier0_vector_depths(function, &bits, entries, absorbing);
        if (function->masks)
        {
            entries->mask_depths = BUSTER_ARENA_PUSH_ARRAY(scratch, uint8_t, (uint64_t)count + 64);
            error = entries->mask_depths != 0 ? TIER0_OK : TIER0_ERROR_MEMORY;
        }
        if (error == TIER0_OK && function->masks)
        {
            error = tier0_vector_mask_depths(function, entries);
        }
    }
    return error;
}

// The first pass over a job: the front (tier0_vector_front), then selection (tier0_job_select).
static inline __attribute__((always_inline)) void tier0_job_front(Tier0Job* job, Arena* scratch)
{
    job->error = tier0_vector_front(job->function, scratch, &job->entries);
    tier0_job_select(job, scratch);
}

// The vector path's passes, each over every job of `jobs` before the next (#2874): a function's compile is a dozen
// passes of several kilobytes of code each, more together than the first-level instruction cache holds, so that a
// function at a time, each pass's code was fetched and decoded again for every function (on the 9700X a third of Tier
// 0's cycles on `sqlite3.c` had no instruction to run). Out of line each, so that a pass's code is one stretch.
static __attribute__((noinline)) void tier0_jobs_front(Tier0Job* jobs, uint32_t count, Arena* scratch)
{
    for (uint32_t j = 0; j < count; j += 1)
    {
        tier0_job_front(&jobs[j], scratch);
    }
}

static __attribute__((noinline)) void tier0_jobs_homes(Tier0Job* jobs, uint32_t count, Arena* scratch)
{
    for (uint32_t j = 0; j < count; j += 1)
    {
        tier0_job_homes(&jobs[j], scratch);
    }
}

static __attribute__((noinline)) void tier0_jobs_measure(Tier0Job* jobs, uint32_t count, Arena* scratch, Arena* output)
{
    for (uint32_t j = 0; j < count; j += 1)
    {
        tier0_job_measure(&jobs[j], scratch, output);
    }
}

static __attribute__((noinline)) void tier0_jobs_emit(Tier0Job* jobs, uint32_t count)
{
    for (uint32_t j = 0; j < count; j += 1)
    {
        tier0_job_emit(&jobs[j]);
    }
}

static __attribute__((noinline)) void tier0_jobs_finish(Tier0Job* jobs, uint32_t count, Arena* scratch, Arena* output)
{
    for (uint32_t j = 0; j < count; j += 1)
    {
        tier0_job_finish(&jobs[j], scratch, output);
        tier0_job_records(&jobs[j], output);
    }
}

static void tier0_run_jobs(Tier0Job* jobs, uint32_t count, Arena* scratch, Arena* output)
{
    tier0_jobs_front(jobs, count, scratch);
    tier0_jobs_homes(jobs, count, scratch);
    tier0_jobs_measure(jobs, count, scratch, output);
    tier0_jobs_emit(jobs, count);
    tier0_jobs_finish(jobs, count, scratch, output);
}

// tier0_compile's body, with a function's segment overrides (tier0_apply_segments; 0 without them): a batch of one job.
static Tier0Code tier0_compile_entries(const Tier0Function* function, const uint8_t* segments, Arena* output)
{
    Scratch scratch = scratch_begin(output);
    Tier0Job job;
    tier0_job_begin(&job, function, segments, output);
    tier0_run_jobs(&job, 1, scratch.arena, output);
    const Tier0Code code = tier0_conclude(job.code, job.error, output, job.output_length);
    scratch_end(scratch);
    return code;
}

// Compiles a function with segment overrides (tier0_compile's): its stripped copy (tier0_segments_strip), then the
// overrides on its records.
static __attribute__((noinline)) Tier0Code tier0_compile_segments(const Tier0Function* function, Arena* output)
{
    Tier0Code code;
    memset(&code, 0, sizeof(code));
    Scratch scratch = scratch_begin(output);
    uint64_t* values = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint64_t, (uint64_t)function->count + 1);
    uint8_t* segments = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint8_t, (uint64_t)function->count + 1);
    if (values == 0 || segments == 0)
    {
        code.error = TIER0_ERROR_MEMORY;
    }
    else
    {
        tier0_segments_strip(function, values, segments);
        Tier0Function stripped = *function;
        stripped.values = values;
        stripped.segments = false;
        stripped.volatiles = false;
        // Preserve volatile boundaries for the x87 transfer pass as well as segment overrides.
        const uint8_t* overrides = function->segments || function->x87 ? segments : 0;
        code = tier0_compile_entries(&stripped, overrides, output);
    }
    scratch_end(scratch);
    return code;
}

// One compilation of a function, as Tier0Function.zero_upper has it.
static Tier0Code tier0_compile_once(const Tier0Function* function, Arena* output)
{
    const bool stripped = __builtin_expect(function->segments || function->volatiles, 0);
    return stripped ? tier0_compile_segments(function, output) : tier0_compile_entries(function, 0, output);
}

// Rewrites a function's legacy SSE records as their VEX twins (x86_vex_forms_tier0, #3335), for a target with AVX
// (Tier0Function.avx), but in a function with an asm body, whose records are the program's own. One record for one, so
// that every index into the records (branches, references, entries, labels, tail calls, the frame's) stays. Thirty-two
// records a step: their forms read four records a load, each one's entry from the table's window in registers
// (x86_vex_find, #2874), the records with an entry rewritten one by one. Each twin computes its legacy form's low 128
// bits and zeroes the rest, which no later record of Tier 0's reads (test-tier1-emit runs each pair natively, and
// test-tier0 Tier 0's programs).
static void tier0_vex(const Tier0Function* function, Tier0Code* code)
{
    const X86VexWindow window = x86_vex_window(x86_vex_forms_tier0);
    for (uint32_t first = 0; function->asm_body_count == 0 && first < code->count; first += 32)
    {
        uint32_t found = x86_vex_find(code->records + first, code->count - first, &window);
        while (found != 0)
        {
            const uint32_t r = first + (uint32_t)__builtin_ctz(found);
            found &= found - 1;
            const X86Instruction record = code->records[r];
            const uint32_t legacy = record.form & BUSTER_X86_FORM_NUMBER;
            const uint32_t segment = legacy - (legacy % X86_FORM_COUNT);
            code->records[r] = x86_vex_record(record, x86_vex_forms_tier0[legacy - segment], segment);
        }
    }
}

// Whether a function's code may name a ymm or zmm register below 16 (#3335), which only its vector values' records (a
// function with `vectors`) and its asm bodies' do; at a target with AVX, and but in a preserving function's (#147), whose
// frame keeps the upper halves for its caller, as clang's VZeroUpperInsertion leaves a function that preserves them.
static bool tier0_upper_possible(const Tier0Function* function)
{
    return function->avx && (function->vectors || function->asm_body_count != 0) && !tier0_preserving(function);
}

// Whether a function's code likely names a ymm or zmm register below 16 (#3335): one of its machine operations (an X86
// entry's row, Tier0Operation) takes or gives a vector of 32 or 64 bytes, which its row's records keep in such a register.
// Tier 0's own moves of its vectors' slots go through zmm16 and past on the EVEX path, which leave the state clean, and an
// asm body may name one without such a row, which tier0_compile_upper finds in its code and compiles it again for.
static bool tier0_upper_likely(const Tier0Function* function)
{
    bool wide = false;
    for (uint32_t k = 0; function->vectors && k < function->operation_count; k += 1)
    {
        const Tier0Operation* operation = &function->operations[k];
        wide = wide || operation->result_bytes > 16;
        for (uint32_t o = 0; o < operation->operand_count; o += 1)
        {
            wide = wide || operation->operand_bytes[o] > 16;
        }
    }
    return wide;
}

// A function compiled (#140) with a vzeroupper before each call, tail call and ret where its code names ymm0 to ymm15 or
// zmm0 to zmm15 (Tier0Function.zero_upper, #3335), as clang's code has, then at a target with AVX with the VEX forms of
// its legacy SSE records (tier0_vex). Whether its code will is predicted (tier0_upper_likely, at a target with AVX) and
// checked on its records (x86_upper_dirty): a wrong prediction compiles it again, as the code says, so that only a
// mispredicted function, which has vector values or an asm body, pays a second compilation; any other function compiles
// once, as the front end gave it.
static Tier0Code tier0_compile_upper(const Tier0Function* function, Arena* output)
{
    Tier0Code code;
    if (__builtin_expect(tier0_upper_possible(function), 0))
    {
        Tier0Function predicted = *function;
        predicted.zero_upper = tier0_upper_likely(function);
        const uint64_t mark = output->length;
        code = tier0_compile_once(&predicted, output);
        const bool dirty = code.error == TIER0_OK && x86_upper_dirty(code.records, code.count);
        if (code.error == TIER0_OK && dirty != predicted.zero_upper)
        {
            arena_pop_to(output, mark);
            predicted.zero_upper = dirty;
            code = tier0_compile_once(&predicted, output);
        }
    }
    else
    {
        code = tier0_compile_once(function, output);
    }
    if (code.error == TIER0_OK && function->avx)
    {
        tier0_vex(function, &code);
    }
    return code;
}

static Tier0Code tier0_compile(const Tier0Function* function, Arena* output)
{
    return tier0_compile_upper(function, output);
}

// The functions the passes of a batch run over together (tier0_compile_batch): at most BUSTER_TIER0_BATCH_JOBS, and no
// more once they hold BUSTER_TIER0_BATCH_ENTRIES typed entries, so that a batch's columns stay in the first cache levels
// from one pass to the next.
#define BUSTER_TIER0_BATCH_JOBS 32
#define BUSTER_TIER0_BATCH_ENTRIES 2048

// A job's code as its passes left it, to `code`: on an error, only the error and its entry.
static void tier0_job_code(const Tier0Job* job, Tier0Code* code)
{
    *code = job->code;
    if (job->error != TIER0_OK)
    {
        const uint32_t node = code->node;
        memset(code, 0, sizeof(*code));
        code->node = node;
    }
    code->error = job->error;
}

// Compiles `count` functions: codes[i] is functions[i]'s code, as tier0_compile makes it. The functions go a batch at a
// time, each pass over every function of the batch before the next pass (tier0_run_jobs, #2874), but one compiled twice
// over (tier0_compile_upper) or from a stripped copy (tier0_compile_segments), which takes tier0_compile's path alone:
// they are rare. A function that fails in a batch leaves what it pushed to `output` there, since the others' columns
// come after its own, where tier0_compile pops it.
static void tier0_compile_batch(const Tier0Function* const* functions, uint32_t count, Arena* output, Tier0Code* codes)
{
    uint32_t first = 0;
    while (first < count)
    {
        Scratch scratch = scratch_begin(output);
        const uint32_t room = count - first < BUSTER_TIER0_BATCH_JOBS ? count - first : BUSTER_TIER0_BATCH_JOBS;
        Tier0Job* jobs = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, Tier0Job, room);
        uint32_t taken = 0;
        uint32_t job_count = 0;
        uint64_t entries = 0;
        while (taken < room && (taken == 0 || entries < BUSTER_TIER0_BATCH_ENTRIES))
        {
            const Tier0Function* function = functions[first + taken];
            const bool alone = tier0_upper_possible(function) || function->segments || function->volatiles;
            if (jobs == 0)
            {
                memset(&codes[first + taken], 0, sizeof(Tier0Code));
                codes[first + taken].error = TIER0_ERROR_MEMORY;
            }
            else if (__builtin_expect(alone, 0))
            {
                codes[first + taken] = tier0_compile(function, output);
            }
            else
            {
                tier0_job_begin(&jobs[job_count], function, 0, output);
                jobs[job_count].index = first + taken;
                job_count += 1;
                entries += function->count;
            }
            taken += 1;
        }
        tier0_run_jobs(jobs, job_count, scratch.arena, output);
        // Each job's code copied once, to its place, and finished there: copied to a local and from it, the second
        // copy's loads waited on the first one's stores, which lay otherwise (#2874).
        for (uint32_t j = 0; j < job_count; j += 1)
        {
            const Tier0Job* job = &jobs[j];
            Tier0Code* code = &codes[job->index];
            tier0_job_code(job, code);
            if (code->error == TIER0_OK && job->function->avx)
            {
                tier0_vex(job->function, code);
            }
        }
        scratch_end(scratch);
        first += taken;
    }
}
