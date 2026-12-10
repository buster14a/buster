// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The typed stream (#133): a function's body as the checker's lowering hands it to the back ends. One entry per node of
// the body in evaluation order, each a kind (BUSTER_TYPED_*), a machine class (BUSTER_TYPED_CLASS_*) and a 64-bit value,
// with control flow as branch and jump entries whose values are the entries they go to, and the function's locals and
// calls beside it (Tier0Function says exactly what each entry means). Expressions are in postorder, so the stream is a
// stack machine's program.
//
// This header is the stream's contract and typed_stream.c its rules (tier0_validate), a unit of their own (#3817) apart
// from Tier 0's code generation (tier0.c), which reads the stream as the IR lowering (ir_lower.c), the interpreter and
// the tests do; c_check_program_lower.c writes it. The names keep Tier 0's prefix, from when Tier 0 was its only
// reader. Include after x86_64_encoder.c (the registers, X86Instruction) and calling_convention.c (AbiCall).

#ifndef BUSTER_TYPED_STREAM_H
#define BUSTER_TYPED_STREAM_H

#include <stdbool.h>
#include <stdint.h>

// An entry's machine class: what a value is to the code generator. Integers by width and signedness (a pointer is U64),
// the two SSE floating types, long double's x87 extended type (F80), the 128-bit integers (I128 and U128) and vectors
// (VECTOR: 4, 8, 16, 32 or 64 bytes, GNU C's vector types and the intrinsics' __m64 and __m128 to __m512i). A value of
// a class narrower than its register holds its value in the register's low bits; the rest are unspecified, so a
// consumer reads only the class's width (a 32-bit operation, a movsx). An F80, I128 or U128 value (a memory class's,
// tier0_class_memory) takes an integer depth, as an integer would, and lives in that depth's 16-byte frame slot
// (Tier0Frame.memory_area), not in its register: calls and the arms of ?: then need nothing of their own for it. A
// VECTOR value does too, in that depth's 64-byte frame slot (Tier0Frame.vector_area), its bytes from the slot's first;
// its width is the entry's (LOAD's value, an object's size, a constant's), which tier0_validate follows from depth to
// depth, as a class. A MASK value (#179) is an AVX-512 opmask of 1, 2, 4 or 8 bytes (8, 16, 32 or 64 bits), its width
// the entry's too, followed the same way: it takes a depth of a third stack of its own, the mask stack, whose depths
// 0 to 6 are k1 to k7 (tier0_mask_register) and whose deeper ones live in their 8-byte frame slots (Tier0Frame's
// mask_area), its bits in the low bits and zeros past them, in a register or a slot.
#define BUSTER_TYPED_CLASS_VOID 0
#define BUSTER_TYPED_CLASS_I8 1
#define BUSTER_TYPED_CLASS_U8 2
#define BUSTER_TYPED_CLASS_I16 3
#define BUSTER_TYPED_CLASS_U16 4
#define BUSTER_TYPED_CLASS_I32 5
#define BUSTER_TYPED_CLASS_U32 6
#define BUSTER_TYPED_CLASS_I64 7
#define BUSTER_TYPED_CLASS_U64 8
#define BUSTER_TYPED_CLASS_F32 9
#define BUSTER_TYPED_CLASS_F64 10
#define BUSTER_TYPED_CLASS_F80 11
#define BUSTER_TYPED_CLASS_I128 12
#define BUSTER_TYPED_CLASS_U128 13
#define BUSTER_TYPED_CLASS_VECTOR 14
#define BUSTER_TYPED_CLASS_MASK 15
#define BUSTER_TYPED_CLASSES 16
// Every class below 16, so that a kind and a class make a byte table's index.
#define BUSTER_TYPED_CLASS_LIMIT 16

// The kinds. Below, "the operand" of an entry that takes one is the entry before it (the root of its last operand, in
// postorder), whose class is "the operand's class"; a two-operand entry's first operand comes before that one's
// subtree. Both paths read the last operand's class from the entry before, so tier0_validate refuses a last operand of
// another class; a value left under a store of its class (an increment's DUP leaves the old one under its SET) has it
// and is compiled right. `class` is the entry's own class column; `value` its value column.
//   - Leaves, which push one value of `class`:
//     CONST: the value's bits (an integer sign- or zero-extended by its class to 64 bits; a float's bits, or a
//     double's). LOCAL: local `value`'s value. LOCAL_ADDRESS: its address (class U64; the local must have
//     BUSTER_TYPED_LOCAL_ADDRESS_TAKEN). GLOBAL: the value of the object at SymbolId `value`. GLOBAL_ADDRESS: the
//     address of SymbolId `value` (an object, a string literal or a function; class U64). Each symbol is reached as
//     Tier0Function.symbol_access says (directly without the column), and so is STORE_GLOBAL's and SET_GLOBAL's.
//   - DUP: pushes a copy of the top value, which has `class`.
//   - NEG and NOT: the operand (of `class`) negated or complemented (NOT for integers alone).
//   - CONVERT: the operand converted to `class` (by C's rules for the two classes; a conversion to a narrower integer
//     keeps the low bits).
//   - LOAD: the value of `class` at the address the operand (U64) holds. An integer class's LOAD, STORE and SET take a
//     `value` (#1059): 0 for an ordinary access, or BUSTER_TYPED_ACCESS_ATOMIC with a C memory order
//     (BUSTER_TYPED_FENCE_ORDER's bits) for an atomic one, a single access of the class's bytes, naturally aligned. Its
//     code is an ordinary access's except for a seq_cst store: on x86-64 a naturally aligned access of 1, 2, 4 or 8 bytes
//     is atomic, and the total store order gives a load's and a release store's orders. A seq_cst STORE or SET uses a
//     memory xchg, discarding the old value and preserving STORE's desired result. The IR keeps the order
//     (BUSTER_IR_ATOMIC), and ir_lower refuses a marker of another shape.
//   - ADD ... SHR: the two operands' sum ... (by `class`, which both operands have, but a shift's count, any integer
//     class); DIV, MOD and SHR divide and shift right as `class`'s signedness says. The generated code wraps.
//   - PTR_ADD: the first operand (U64) plus the second (I64 or U64) times `value`, the element's size (nonzero).
//   - EQ ... GE: 1 or 0 (`class` I32) as the comparison of the two operands, of the operand's class, holds: signed or
//     unsigned by it, and for floating values IEEE's, false when either is NaN but for NE.
//   - STORE (and SET): stores the second operand (of `class`) at the address the first (U64) holds, and pushes the
//     value stored (and pushes nothing). STORE_LOCAL and SET_LOCAL store the operand in local `value`, and
//     STORE_GLOBAL and SET_GLOBAL in the object at SymbolId `value`, likewise.
//   - CALL: call `value` of the calls table, which pops its arguments, the first pushed first, and pushes its result
//     (of `class`, or nothing for VOID). An indirect call (a calls table's target 0) pops, under its arguments, the
//     address it calls (U64), which was pushed before them.
//   - DISCARD: pops the operand (of `class`): an expression statement's value.
//   - BRANCH_FALSE and BRANCH_TRUE: pop the operand (an integer of `class`) and go to entry `value` if it is zero, or
//     isn't.
//   - JUMP: goes to entry `value`. JUMP_VALUE: the same, taking the operand (of `class`) there: an arm of ?: or of a
//     value's && and ||, whose value the entry `value` finds on the stack as the arm after it leaves its own.
//   - RETURN: returns the operand (of `class`), or nothing when `class` is VOID; at statement level (with nothing else
//     on the stacks).
//   - COPY: copies `value` bytes (1 to BUSTER_TIER0_MAX_COPY_BYTES) to the address the first operand (U64) holds from
//     the one the last (U64) holds, and pushes nothing (`class` VOID): a struct's assignment. The two ranges are the
//     same or apart. A front end copies more through a runtime call (the C producer uses memmove for self-assignment).
//     A `value` past BUSTER_TIER0_MAX_COPY_BYTES, to BUSTER_TIER0_MAX_COPY_VALUE, is a move instead (#1373,
//     tier0_copy_moves): of BUSTER_TIER0_COPY_NARROW_BYTES + 1 to BUSTER_TIER0_MAX_MOVE_BYTES bytes (tier0_copy_bytes),
//     whose ranges may overlap either way, as memmove's: every byte is read before any is written.
//   - ALLOCA: reserves as many bytes as the operand (U64) says, rounded up to a multiple of 16 (of the frame's alignment
//     in a realigned frame, which so stays aligned), on the stack, and pushes their address (`class` U64, a multiple of
//     16; `value` 0): a variable-length array's storage. The bytes stay until a STACK_RESTORE releases them or the
//     function returns.
//   - STACK_SAVE: pushes the stack's position (`class` U64; `value` 0), which only STACK_RESTORE reads.
//   - STACK_RESTORE: pops the operand (U64), a position STACK_SAVE pushed in this function, and releases what ALLOCA
//     has reserved since (`class` U64; `value` 0): the end of a variable-length array's scope.
//   - JUMP_INDIRECT: pops the operand (U64), the address of one of the function's labels (Tier0Function.label_entries),
//     and goes there (`class` U64; `value` 0): GNU C's goto *, or a jump table's dispatch, which reaches only its table's
//     labels (Tier0Function.table_jumps). At statement level, as the labels are: an address of a label is a
//     GLOBAL_ADDRESS of the symbol a front end defines at its record (Tier0Code.label_records).
//   - X86: the machine operation `value` of Tier0Function.operations (Tier0Operation, a short run of records), which
//     pops its operands, the first pushed first, of the classes its row says, and pushes its result, of the row's result
//     class (`class`, or nothing for VOID): a vector operation, an intrinsic's instruction.
//   - FRAME_ADDRESS: pushes the function's frame address (`class` U64; `value` 0), its frame pointer: the address of the
//     caller's rbp that its prologue pushed, under the return address and 16 bytes below its incoming arguments, as
//     clang -O0's frame has it (__builtin_frame_address(0)).
//   - TAIL_CALL: call `value` of the calls table, a tail call (Tier0Function.call_tails says so of its row), as the
//     function's return (#147, clang's musttail): pops its operands as CALL does, pushes nothing (`class` VOID), and
//     returns whatever its callee returns, its result being the function's own (the call's AbiReturn the function's);
//     at statement level, as RETURN. Its arguments go where its callee's parameters arrive, which are where the
//     function's own arrive (the call's stack arguments within the function's incoming ones), the frame is released,
//     and it jumps to its callee (tier0_emit_call's tail).
//   - FENCE: a memory fence (#1059), which pops nothing and pushes nothing (`class` VOID): `value` its order, C's
//     memory_order (BUSTER_TYPED_FENCE_ORDER: 0 relaxed, 1 consume, 2 acquire, 3 release, 4 acq_rel, 5 seq_cst), and its
//     scope (BUSTER_TYPED_FENCE_SIGNAL: a signal fence, which orders the thread's accesses against a signal handler on the
//     same thread alone; without it, a thread fence, against every thread). A consumer moves no access to memory across
//     it, eliminates none past it and never drops it, as an unknown call's barrier; unlike a call, it reads and writes no
//     register. On x86-64, whose stores are seen in program order but for a later load's, only a thread fence of seq_cst
//     needs an instruction, mfence (tier0_fence_records); Tier 0, which moves no access across an entry, emits nothing
//     for the others: the C producer's __atomic_thread_fence, __atomic_signal_fence, __sync_synchronize and C11's
//     fences of a constant order (c_check_program_helpers.c's check_program_direct_fence).
//   - ATOMIC_RMW: an atomic read/modify/write (#1059), which pops an address (U64) and an operand of `class` (an
//     integer's, 1 to 8 bytes) and pushes the object's old value, of `class`: `value` its operation
//     (BUSTER_TYPED_RMW_ADD for an addition, an exchange without it) and its C memory order (BUSTER_TYPED_FENCE_ORDER's
//     bits). It is one locked access of the class's bytes at the address, naturally aligned: xchg (an exchange) or lock
//     xadd (an addition), each a full barrier on x86-64, which every order takes. A consumer keeps it as an atomic
//     store's and load's barrier: no access moves across it, and it is never eliminated. Tier 0 defers it
//     (tier0_emit_atomic_rmw); the C producer's exchanges, additions and subtractions of a constant order
//     (c_check_program_helpers.c's check_program_direct_rmw).
//   - ATOMIC_CAS: an atomic compare-exchange (#1059), which pops the expected value and the desired one, both of `class`
//     (an integer's, 1 to 8 bytes), and pushes the object's old value, of `class`: `value` its order
//     (BUSTER_TYPED_FENCE_ORDER's bits) and, from BUSTER_TYPED_CAS_LOCAL_SHIFT, the local, of U64, that holds the
//     object's address. It is one lock cmpxchg of the class's bytes at the address, naturally aligned, a full barrier
//     on x86-64, which every order takes: the object takes the desired value where it holds the expected one, and the
//     old value is pushed either way, so that the producer compares it with the expected one for the success. A
//     consumer keeps it as an atomic read/modify/write's barrier, and its local as a use of it (the references that
//     give a local its home: tier0_count_references_vector). Tier 0 defers it (tier0_emit_atomic_cas); the C producer's
//     compare-exchanges of a native object (c_check_program_atomic.c's plans).
// A function with ALLOCA, STACK_SAVE, STACK_RESTORE or FRAME_ADDRESS has a frame pointer, rbp, which then neither a depth
// nor a home takes: its integer stack has one depth fewer. So has a function whose frame is realigned (an object, or a call's
// outgoing area, aligned past 16 bytes: Tier0Frame.alignment_log2); with those entries too, r15 holds the realigned
// frame's address, which rsp leaves, and its integer stack has two depths fewer.
// Long double (F80) takes CONST (`value` an index into Tier0Function.x87_constants), DUP, NEG, CONVERT (to and from every
// class; to an integer by truncation, as C converts), LOAD, STORE and SET (its 10 bytes at the address), ADD, SUB, MUL and
// DIV, the compares (IEEE's, as the floating types'), CALL (arguments on the stack, a result in st0), DISCARD, JUMP_VALUE
// and RETURN (in st0). Its locals and parameters are objects and its globals are reached through their addresses: no
// GLOBAL, STORE_GLOBAL or SET_GLOBAL of F80, and LOCAL, STORE_LOCAL and SET_LOCAL of F80 only on an object of at least 16
// bytes, whose first 10 they read or write (a front end's temporaries of the class, and its locals'). Its arithmetic is
// the x87's at the control word the convention keeps (64-bit significands, rounding to nearest).
// The 128-bit integers (I128 and U128) take CONST (`value` the low 64 bits, sign-extended for I128 and zero-extended for
// U128: a front end builds a wider constant of them), DUP, NEG, NOT, CONVERT (to and from the classes I8 to U64, which
// keeps the low bits, and between the two), LOAD, STORE and SET (16 bytes at the address), ADD, SUB, MUL, AND, OR, XOR, SHL
// and SHR (by a count of a class I8 to U64, below 128; SHR by the class's signedness), the compares, DISCARD and
// JUMP_VALUE, with the same rules for their locals and globals as long double's: LOCAL, STORE_LOCAL and SET_LOCAL of them
// read or write an object's first 16 bytes. A front end divides them, converts them to and from the floating classes,
// and passes and returns them through calls of its runtime's functions and objects: an argument, a parameter or a result
// of one is a 16-byte object, two INTEGER eightbytes as the convention passes it.
// Vectors (VECTOR) take CONST (`value` an index into Tier0Function.vector_constants), DUP, LOAD, STORE and SET (`value`
// the vector's bytes at the address: 4, 8, 16, 32 or 64), LOCAL, STORE_LOCAL and SET_LOCAL (of an object of the
// vector's size, all of whose bytes they read or write), DISCARD and JUMP_VALUE, in a function that says it has them
// (Tier0Function.vectors). Their operations are X86 entries, whose rows may also take and push integers and floating
// values. Their globals are reached through their addresses, as long double's are, and a front end passes and returns
// them through calls as aggregates: an argument, a parameter or a result of one is an object whose bytes one vector
// register holds whole (an XMM, YMM or ZMM register) or a vector of 4 or 8 bytes an XMM register's low bytes, as the
// convention passes it, or the stack.
// Masks (MASK, #179) take CONVERT (to a mask from an integer class, its value's low bits, as C converts it to the
// unsigned integer of the mask's width; from a mask to an integer class, as C converts that unsigned integer; `value` the
// mask's bytes either way), LOAD, STORE and SET (`value` the mask's bytes at the address), LOCAL, STORE_LOCAL and
// SET_LOCAL (of an object of the mask's size), AND, OR, XOR and NOT (`value` their masks' bytes, which their operands
// have), DUP, DISCARD and JUMP_VALUE, in a function that says it has them (Tier0Function.masks); and X86 entries' rows take
// and push them. A constant is an integer's CONST converted. No call passes or returns a mask, nor does a RETURN: the
// convention passes nothing in the opmask registers, which are all caller-saved, so that a call saves the masks in them.
// A target `value` is an entry's index, or the entry count for the function's end. Every target is the start of a
// statement or of an arm, and the stacks there must hold the same values whichever way control arrives (as in a
// WebAssembly validator): tier0_validate checks it. A label of label_entries is a target JUMP_INDIRECT may reach, with
// nothing on the stacks.
#define BUSTER_TYPED_NONE 0
#define BUSTER_TYPED_CONST 1
#define BUSTER_TYPED_LOCAL 2
#define BUSTER_TYPED_LOCAL_ADDRESS 3
#define BUSTER_TYPED_GLOBAL 4
#define BUSTER_TYPED_GLOBAL_ADDRESS 5
#define BUSTER_TYPED_DUP 6
#define BUSTER_TYPED_NEG 7
#define BUSTER_TYPED_NOT 8
#define BUSTER_TYPED_CONVERT 9
#define BUSTER_TYPED_LOAD 10
#define BUSTER_TYPED_ADD 11
#define BUSTER_TYPED_SUB 12
#define BUSTER_TYPED_MUL 13
#define BUSTER_TYPED_DIV 14
#define BUSTER_TYPED_MOD 15
#define BUSTER_TYPED_AND 16
#define BUSTER_TYPED_OR 17
#define BUSTER_TYPED_XOR 18
#define BUSTER_TYPED_SHL 19
#define BUSTER_TYPED_SHR 20
#define BUSTER_TYPED_PTR_ADD 21
#define BUSTER_TYPED_EQ 22
#define BUSTER_TYPED_NE 23
#define BUSTER_TYPED_LT 24
#define BUSTER_TYPED_LE 25
#define BUSTER_TYPED_GT 26
#define BUSTER_TYPED_GE 27
#define BUSTER_TYPED_STORE 28
#define BUSTER_TYPED_SET 29
#define BUSTER_TYPED_STORE_LOCAL 30
#define BUSTER_TYPED_SET_LOCAL 31
#define BUSTER_TYPED_STORE_GLOBAL 32
#define BUSTER_TYPED_SET_GLOBAL 33
#define BUSTER_TYPED_CALL 34
#define BUSTER_TYPED_DISCARD 35
#define BUSTER_TYPED_BRANCH_FALSE 36
#define BUSTER_TYPED_BRANCH_TRUE 37
#define BUSTER_TYPED_JUMP 38
#define BUSTER_TYPED_JUMP_VALUE 39
#define BUSTER_TYPED_RETURN 40
#define BUSTER_TYPED_COPY 41
#define BUSTER_TYPED_ALLOCA 42
#define BUSTER_TYPED_STACK_SAVE 43
#define BUSTER_TYPED_STACK_RESTORE 44
// After the stack's other kinds, so that the four are one range (tier0_moves_stack).
#define BUSTER_TYPED_FRAME_ADDRESS 45
#define BUSTER_TYPED_JUMP_INDIRECT 46
// Right before the vectors' kind, so that the vector validator leaves both to the scalar one with one test.
#define BUSTER_TYPED_TAIL_CALL 47
// The vectors' kind, which the validators' paths test as one with the kinds past it.
#define BUSTER_TYPED_X86 48
// Past the vectors' kind, so that the vector validator leaves it to the scalar one, whose vectors' test takes it.
#define BUSTER_TYPED_FENCE 49
// Past the fence, as it is, for the scalar validator alone.
#define BUSTER_TYPED_ATOMIC_RMW 50
#define BUSTER_TYPED_ATOMIC_CAS 51
#define BUSTER_TYPED_KINDS 52
// A FENCE's value: its order (C's memory_order) and its scope (a signal fence's bit), and the one that takes mfence.
#define BUSTER_TYPED_FENCE_ORDER 0x07
#define BUSTER_TYPED_FENCE_SIGNAL 0x08
#define BUSTER_TYPED_FENCE_SEQ_CST 5
#define BUSTER_TYPED_ACCESS_ATOMIC 0x10
// A LOAD's, STORE's, SET's, ATOMIC_RMW's or ATOMIC_CAS's segment override (#1447), in its value's top two bits past what
// each one's value holds (an atomic marker and its order, a vector's or a mask's bytes, an operation, a CAS's local): FS
// (clang's address space 257, __seg_fs), GS (256, __seg_gs) or SS (258, whose base 64-bit mode ignores but whose 36
// clang emits), numbered as the encoder's overrides are (BUSTER_X86_SEGMENT_FS, _GS and _SS: form + segment *
// X86_FORM_COUNT is the form with the override). A function with one says so (Tier0Function.segments); no other kind
// takes it (another kind's value is its own whole: a constant's top bits are its own).
#define BUSTER_TYPED_ACCESS_SEGMENT_SHIFT 62
#define BUSTER_TYPED_ACCESS_SEGMENT (UINT64_C(3) << BUSTER_TYPED_ACCESS_SEGMENT_SHIFT)
// A LOAD's, STORE's or SET's volatile access (#3310): one of a volatile-qualified lvalue, below the segment's bits, past
// what any class's value holds (an atomic marker and its order, a vector's or a mask's bytes, #3329); and a COPY's of a
// volatile aggregate, past its bytes. A function with one says so (Tier0Function.volatiles). Tier 0 emits every access
// anyway and strips the bit out of line (tier0_segments_strip); the IR keeps it as BUSTER_IR_VOLATILE, on a copy's every
// piece, which no pass removes, merges or forwards (BUSTER_IR_OBSERVABLE).
#define BUSTER_TYPED_ACCESS_VOLATILE (UINT64_C(1) << 61)
#define BUSTER_TYPED_SEGMENT_FS 1
#define BUSTER_TYPED_SEGMENT_GS 2
#define BUSTER_TYPED_SEGMENT_SS 3
// An ATOMIC_RMW's operation: an addition (lock xadd), and without it an exchange (xchg).
#define BUSTER_TYPED_RMW_ADD 0x08
// Where an ATOMIC_CAS's value has its address's local, above its order.
#define BUSTER_TYPED_CAS_LOCAL_SHIFT 8
// Every kind below 64, so that a kind table is one ZMM register for vpermb.
#define BUSTER_TYPED_KIND_LIMIT 64
// Tier 0's own kinds, past the stream's: GLOBAL, GLOBAL_ADDRESS, STORE_GLOBAL and SET_GLOBAL, in that order from each
// one's first, of a symbol that Tier0Function.symbol_access reaches through its GOT slot, as a thread-local of the image's
// or as a thread-local through its GOT slot. Fusion keys an entry by them (tier0_access_kind), so that they select
// templates of their own; no stream has them, and a kind the stream gains moves them along.
#define BUSTER_TIER0_KIND_GOT BUSTER_TYPED_KINDS
#define BUSTER_TIER0_KIND_LOCAL_EXEC (BUSTER_TIER0_KIND_GOT + 4)
#define BUSTER_TIER0_KIND_INITIAL_EXEC (BUSTER_TIER0_KIND_LOCAL_EXEC + 4)
#define BUSTER_TIER0_KINDS (BUSTER_TIER0_KIND_INITIAL_EXEC + 4)
_Static_assert(BUSTER_TIER0_KINDS <= BUSTER_TYPED_KIND_LIMIT, "Tier 0's own kinds below the kind tables' limit");

// How the code reaches a symbol that GLOBAL, GLOBAL_ADDRESS, STORE_GLOBAL and SET_GLOBAL name (Tier0Function's
// symbol_access):
//   - DIRECT: the symbol is in the image, RIP-relative: [rip + symbol], a PC32.
//   - GOT: the symbol may be outside the image (in a shared library): its address from its GOT slot, mov r64, [rip +
//     slot] (a LOAD_GOT, which a linker relaxes to lea where the symbol turns out to be in the image), then the access
//     through that register. The direct path has no copy relocations, so a shared library's data is reached this way,
//     and so is a function's address that may be one.
//   - LOCAL_EXEC: a thread-local of the image's, fs:[its offset from the thread pointer] (a TPOFF32): an executable's.
//   - INITIAL_EXEC: a thread-local that may be outside the image: its offset from its GOT slot, mov r64, [rip + slot] (a
//     GOTTPOFF), then fs:[that register].
#define BUSTER_TIER0_ACCESS_DIRECT 0
#define BUSTER_TIER0_ACCESS_GOT 1
#define BUSTER_TIER0_ACCESS_LOCAL_EXEC 2
#define BUSTER_TIER0_ACCESS_INITIAL_EXEC 3
#define BUSTER_TIER0_ACCESSES 4

// A local's flags: its address is taken (LOCAL_ADDRESS), so it lives in the frame. The three object roles below
// are mutually exclusive, nonparameter U64 descriptors with ADDRESS_TAKEN, usable only through LOCAL_ADDRESS.
// VA_LIST owns exactly sizeof(AbiVaList) bytes. The other roles alias the incoming variadic frame's two anchors.
#define BUSTER_TYPED_LOCAL_ADDRESS_TAKEN 0x01
#define BUSTER_TYPED_LOCAL_VA_LIST 0x02
#define BUSTER_TYPED_LOCAL_REGISTER_SAVE_AREA 0x04
#define BUSTER_TYPED_LOCAL_OVERFLOW_ARG_AREA 0x08
#define BUSTER_TYPED_LOCAL_ADDRESS_ONLY (BUSTER_TYPED_LOCAL_VA_LIST | BUSTER_TYPED_LOCAL_REGISTER_SAVE_AREA | BUSTER_TYPED_LOCAL_OVERFLOW_ARG_AREA)
// A volatile or _Atomic declaration's local (#2718), with ADDRESS_TAKEN, which keeps it in the frame: its LOCAL and
// STORE_LOCAL are its accesses, each of which happens, which a pass neither removes nor takes another's value for. The
// IR's lowering makes its slot BUSTER_IR_SLOT_VOLATILE; Tier 0 needs nothing more than ADDRESS_TAKEN.
#define BUSTER_TYPED_LOCAL_VOLATILE 0x10

// A machine operation, a row of Tier0Function.operations, which X86 entries name: `record_count` records (up to
// BUSTER_TIER0_OPERATION_RECORDS), emitted in order, with `operand_count` operands (operand_classes, the first pushed
// first: integers, floating values, VECTORs and MASKs, each VECTOR or MASK one's bytes in operand_bytes) and a result
// (result_class, VOID for none; a VECTOR or MASK one's bytes in result_bytes). Its records name registers by role, never
// by number but an opmask register's (BUSTER_TIER0_ROLE_*), and Tier 0 places each role where the entry's depths leave
// room:
//   - in a vector register's field (XMM, YMM or ZMM: reg, vvvv, rm, a VSIB operand's index, and an /is4 operand, whose
//     immediate's bits 7 to 4 hold j for VECTOR(j)): VECTOR(j), the operation's vector register j (0 to 15), which
//     holds VECTOR operand j when the records start, and whose register 0 holds the VECTOR result when they end, the
//     others free; FLOATING(j), floating operand j's XMM register; FLOATING_RESULT, the floating result's;
//   - in a general register's field (reg, vvvv, rm, a memory operand's base and index): INTEGER(j), integer operand j's
//     register (an address among them); INTEGER_RESULT, the integer result's; SCRATCH(k), a free one (0 to 3);
//   - in an opmask register's field (a K field: reg, vvvv or rm): MASK(j), mask operand j's register (#179), which holds
//     it when the records start; MASK_RESULT, the mask result's, which holds it when they end; MASK_SCRATCH(k), a free
//     one (0 to 3); and in EVEX's opmask decoration (decorations' bits 0 to 2) MASK(j) and MASK_SCRATCH(k) by
//     BUSTER_TIER0_DECORATION_MASK(j) and BUSTER_TIER0_DECORATION_MASK_SCRATCH(k), in bits 3 and 4, which every 64-bit
//     mode record has zero: a segment override is theirs only in 16- and 32-bit modes (BUSTER_X86_DECORATION_SEGMENT),
//     and Tier 0's code is 64-bit mode's, whose FS and GS overrides are a form's (BUSTER_X86_FORM_FS and _GS), which no
//     row has (tier0_operation_form_valid). Placing a record clears them and keeps the rest: zeroing, and an _ER form's
//     rounding in bits 5 and 6. The roles are k1 to k7, the mask stack's (tier0_operation_mask_plan): a row with a mask
//     operand or result names its opmask registers by role, or k0, which no value takes. Any other row may name them by
//     number, k0 to k7, as its scratch, and Tier 0 saves around it the masks the ones it names hold (tier0_emit_operation).
// Each form is a VEX or an EVEX one with its operands in its fields alone, without a branch, a symbol or another class of
// register (tier0_operation_valid), so that a row reads and writes its operands, its result, its scratch registers, the
// opmask registers and memory through its addresses, and nothing else. The VECTOR registers are the floating stack's free
// ones from its depth on (tier0_operation_placement): a VEX form names them below 16, so a row whose VEX forms reach past
// the stack's room takes the deep slots (tier0_select_deep), as an integer depth past the table does, its operands loaded
// into the stack's first registers; an EVEX form names them to 31.
#define BUSTER_TIER0_OPERATION_RECORDS 8
#define BUSTER_TIER0_OPERATION_OPERANDS 8
#define BUSTER_TIER0_OPERATION_VECTORS 16
#define BUSTER_TIER0_SCRATCH 4
#define BUSTER_TIER0_ROLE 0x80
#define BUSTER_TIER0_ROLE_VECTOR(j) (BUSTER_TIER0_ROLE | (j))
#define BUSTER_TIER0_ROLE_FLOATING(j) (BUSTER_TIER0_ROLE | 0x20 | (j))
#define BUSTER_TIER0_ROLE_FLOATING_RESULT (BUSTER_TIER0_ROLE | 0x30)
#define BUSTER_TIER0_ROLE_INTEGER(j) (BUSTER_TIER0_ROLE | (j))
#define BUSTER_TIER0_ROLE_INTEGER_RESULT (BUSTER_TIER0_ROLE | 0x10)
#define BUSTER_TIER0_ROLE_SCRATCH(k) (BUSTER_TIER0_ROLE | 0x20 | (k))
#define BUSTER_TIER0_ROLE_MASK(j) (BUSTER_TIER0_ROLE | (j))
#define BUSTER_TIER0_ROLE_MASK_RESULT (BUSTER_TIER0_ROLE | 0x10)
#define BUSTER_TIER0_ROLE_MASK_SCRATCH(k) (BUSTER_TIER0_ROLE | 0x20 | (k))
#define BUSTER_TIER0_DECORATION_MASK(j) (0x08 | (j))
#define BUSTER_TIER0_DECORATION_MASK_SCRATCH(k) (0x10 | (k))
#define BUSTER_TIER0_DECORATION_ROLE 0x18

typedef struct Tier0Operation Tier0Operation;
struct Tier0Operation
{
    X86Instruction records[BUSTER_TIER0_OPERATION_RECORDS];
    uint8_t record_count;
    uint8_t operand_count;
    uint8_t operand_classes[BUSTER_TIER0_OPERATION_OPERANDS];
    uint8_t operand_bytes[BUSTER_TIER0_OPERATION_OPERANDS];
    uint8_t result_class;
    uint8_t result_bytes;
    // A secondary asm-body result (#2144): its register in BUSTER_TIER0_XMM's layout plus one, or zero for an ordinary
    // operation. Such a row has no operands or records. CALL, SET_LOCAL, then one X86/SET_LOCAL pair per secondary
    // result form one indivisible group; Tier 0 captures every result at CALL before restoring live values. The
    // register alone makes this row reusable when an always_inline callee's operations are shared between sites.
    uint8_t asm_result;
};

// An asm statement placed in its caller (#1839): a CALL whose callee is this body, not a symbol (Tier0Function.call_asm),
// and whose arguments are the template's register operands, each in its register (their locations), which the call's
// moves put there. Its records run in the call's place, with no call and no return, and read the
// statement's operand block, a frame object of the function's (`block`, a local): a record's base of
// BUSTER_TIER0_ASM_BLOCK addresses it, its displacement a slot's offset in it. They write the registers of `touched`
// (BUSTER_TIER0_XMM's layout), the flags and memory, nothing that holds the frame (rsp, rbp, r15), no opmask register
// and no x87 register past the template's own use of its stack, which it leaves empty; they have no reference and no
// effect on the stack, and leave control flow only by their own branches to their own records, or to their end
// (c_check_program_asm.c's check_asm_inline_code). Tier 0 takes the call
// as any other, its clobbers with `touched`'s: the values live across it saved and restored (every depth below it in a
// register, where `touched` has a callee-saved one), no home in a register it touches, and a callee-saved one it touches
// saved by the prologue.
#define BUSTER_TIER0_ASM_BLOCK 0xc0
// The block of an asm body that reads none: no record of its has BUSTER_TIER0_ASM_BLOCK's base.
#define BUSTER_TIER0_ASM_NO_BLOCK UINT32_MAX
// The target of a call row whose callee is an asm body (Tier0Function.call_asm): no symbol's.
#define BUSTER_TIER0_CALL_ASM_TARGET UINT32_MAX
typedef struct Tier0AsmBody Tier0AsmBody;
struct Tier0AsmBody
{
    const X86Instruction* records;
    uint32_t count;
    uint32_t block;
    uint32_t touched;
    // The opmask registers its records write (k0 to k7, a bit each; CheckProgramAsm.inline_masks), whose live masks Tier 1
    // saves around it (tier1_emit_cfg_asm). Tier 0 saves its mask stack around it as around any call.
    uint8_t masks;
    // The template's local branches (#1839): `branch_count` of its records, ascending, each a rel8 form that branch sizing
    // sizes, and each one's target, a record of the body or its count (the body's end), as Tier0Code's branch columns
    // have them but relative to the body's first record.
    const uint32_t* branches;
    const uint32_t* targets;
    uint32_t branch_count;
    // The template's named labels (#1839): `label_count` of them, each one's record (relative to the body's first, or its
    // count for its end) and its name, a front end's index that Tier 0 passes through (Tier0Code.asm_label_names). A
    // function whose bodies have labels isn't inlined (tier0_inline.c): each label is defined once.
    const uint32_t* label_records;
    const uint32_t* label_names;
    uint32_t label_count;
    // An asm goto's body (#2351): the record its exits start at, past the template's; 0 for any other body. Its
    // `goto_labels` labels' exits are a move of the exit's number and a jump each (the fall-through's first, the last
    // label's without its jump), then the outputs' stores (and the x87 inputs' pops), then the exit's move into eax, its
    // last record. Its call row's class is I32, and the statement's dispatch on the exit follows it: SET_LOCAL of a
    // temporary, then for each label l a LOCAL of it, a CONST of l + 1, an EQ and a BRANCH_TRUE to the label. Where
    // nothing runs after the row (tier0_asm_direct), Tier 0 drops the exits and the dispatch, and the template's jump to
    // label l (a branch to the exit's record, exits + 2 + 2l) branches to the label's entry, as clang's callbr does,
    // through a copy of the stores of its own where the body has stores (tier0_emit_call_record).
    uint32_t exits;
    uint32_t goto_labels;
    // The register its call row's primary result is in (#2144: an asm statement's scalar output, which the body then
    // doesn't store), in BUSTER_TIER0_XMM's layout plus one; 0 for a row of no result or an asm goto's exit in eax.
    uint8_t result;
    // All scalar register results, including `result`, and the subset that has eight bytes. A nonzero mask requires
    // the contiguous result group above; the old single-result form leaves both masks zero. General registers hold
    // I32/U32/I64/U64, XMM registers F32/F64. The masks contain no frame register and are subsets of `touched`.
    uint32_t result_registers;
    uint32_t result_wide;
    // Whether the template returns (#1839): its `ret`, and the records on the straight way to it (`leave`, `pop`), leave
    // the function as clang's object does, past the epilogue. Its function keeps no local and no value in a
    // callee-saved register, as one that calls __builtin_setjmp keeps none (tier0_leaves_callee_saved), so that the way
    // out leaves them as its caller had them but for the ones the template writes.
    bool leaves;
    // Whether it moves an input into rsp before its template (#1846: rsp's explicit register variable), as clang's code
    // does: the frame is then the program's to keep, which the frame verifier doesn't read (tier0_asm_stack).
    bool stack;
    // Some records reserve an opaque assembled byte span. They keep their order and length until emission copies
    // that span into the caller. The front end checks the matched instructions and the declared clobbers.
    bool opaque;
};

// The most a function may have of each (the columns' indices are 32-bit), and of its objects' bytes, each object's
// size rounded up to 16 and, aligned past 16, its alignment less 16 (the most its place may move by), so that every frame
// displacement can fit a disp32; layout still checks the complete allocation and each displacement before emission.
// An object's alignment, and a call's outgoing area's (AbiCall.stack_alignment_log2), is at
// most 2^30: past 16 bytes, the function's frame is realigned to the most any of them needs (Tier0Frame.alignment_log2).
#define BUSTER_TIER0_MAX_ENTRIES (1u << 24)
// Local identities and homes use 32-bit indices too; the former 16-bit cap refused large generated functions (#622).
#define BUSTER_TIER0_MAX_LOCALS BUSTER_TIER0_MAX_ENTRIES
// Masks retain byte depths (#179). Integer, floating and memory values use full-width depths in the deep path.
#define BUSTER_TIER0_MAX_MASK_DEPTH 240
// The ABI row's bound is independent of the number of values live across nested calls.
#define BUSTER_TIER0_MAX_CALL_ARGUMENTS 239
// The largest multiple of the validation rounding unit below INT32_MAX, not an unrelated 1 GB object cap (#1149).
#define BUSTER_TIER0_MAX_OBJECT_BYTES ((1u << 31) - 16)
#define BUSTER_TIER0_MAX_OBJECT_ALIGNMENT_LOG2 30
// The alignment an ordinary frame keeps (rsp's at every call, as the convention has it), past which it is realigned.
#define BUSTER_TIER0_FRAME_ALIGNMENT_LOG2 4
// A COPY's bytes, at most: 16 stores of 16 bytes, the most LLVM expands a memcpy into at -O0.
#define BUSTER_TIER0_MAX_COPY_BYTES 256
// An aggregate argument's bytes, at most (Tier0Function.argument_sizes): one on the stack is copied into place by a load
// and a store per 16 bytes, so that a call's records stay within 8,192 per argument.
#define BUSTER_TIER0_MAX_ARGUMENT_BYTES (1u << 16)
// A call's result object (Tier0Function.call_result_objects) that is the function's own hidden pointer's target (#2684):
// no local index plus one reaches it.
#define BUSTER_TIER0_RESULT_HIDDEN UINT32_MAX

// A function, as the front end hands it to Tier 0: the body's columns, the locals (parameters first, in order) with
// their classes and flags, the parameters' locations at entry and the result's (abi_assign of the function's own type),
// and the calls: call c's callee (a SymbolId, or 0 for an indirect call), its arguments' locations and classes
// (call_first[c] onward, in `argument_locations` and `argument_classes`, call_argument_counts[c] of them), whether it
// is variadic (al counts its vector registers), and its totals (AbiCall), from abi_assign of the call's signature. The
// ABI's work is the front end's, in one batch per unit (abi_assign is vectorized across calls), so Tier 0 needs no type
// table.
//
// The locals that are objects in the frame (arrays, structs and unions: anything that isn't one value of a class) are
// optional columns, 0 for a function without objects: local_sizes[l] is local l's size in bytes, nonzero for an
// object and 0 for a value, and local_alignments[l] its alignment's log2, at most BUSTER_TIER0_MAX_OBJECT_ALIGNMENT_LOG2
// (an object aligned past 16 bytes realigns its function's frame). An object's class is VOID, its flags have
// BUSTER_TYPED_LOCAL_ADDRESS_TAKEN, and LOCAL_ADDRESS refers to it: its bytes are loaded and stored through that address
// (PTR_ADD, LOAD, SET). LOCAL, STORE_LOCAL and SET_LOCAL of a class may name an object too, of at least the class's
// bytes (a memory class's slot's 16; tier0_value_object), whose first bytes they read or write: a front end's value
// that must live in memory, as a long double's local, or one aligned past 8 bytes. Its first contents are the front
// end's to write, but for a parameter's. The objects take at most BUSTER_TIER0_MAX_OBJECT_BYTES in all.
//
// Structs and unions passed and returned by value (#137) are three optional parts, 0 for a function without them. An
// aggregate's value on the stacks is its address (U64), as a front end evaluates one:
//   - argument_sizes[a] (argument_count of them): argument a's bytes, nonzero for an aggregate (class U64, its address)
//     and 0 for a value. The call reads its bytes where its location says: copied to the stack area (STACK), its
//     eightbytes loaded into registers (REGISTERS; SPLIT, a part each in a register and in a stack slot), or nothing
//     (IGNORE). A load reads only the aggregate's own bytes, whatever its size. An empty aggregate has size 0 here: it
//     passes as the value its address is, which a register or a slot then holds and no callee reads.
//   - A parameter that is an object: an aggregate passed by value. Its location says where its bytes arrive, and the
//     prologue stores a register's in its home; one on the stack whole (STACK) keeps its incoming bytes as its home at a
//     multiple of its alignment, and the prologue copies the others' slots into their homes (tier0_parameter_in_place).
//   - call_result_objects[c] (call_count of them): 1 + the local index of the object that receives call c's aggregate
//     result, or 0. Its result (AbiCall.result) is REGISTERS, whose parts the call stores in the object, or MEMORY, the
//     object's address the hidden pointer it passes in rdi. The call's class is VOID: its result is the object's. Or
//     BUSTER_TIER0_RESULT_HIDDEN (#2684), in a function whose own result goes through a hidden pointer, for a call whose
//     result goes through one too and is the function's own, of its type, size and ABI (the front end's to know):
//     the call passes the function's own hidden pointer on, parameter 0's value, in rdi, so that its callee writes the
//     result where the function's caller wants it, as clang -O0 passes its sret pointer on for `return f();`. The
//     call is no tail call: the function's frame, its arguments' evaluation and its return stay as they are.
//   - result_size: the bytes of the function's own aggregate result when `result` returns it in registers (REGISTERS),
//     else 0. Every RETURN has class U64, the address of the result's bytes, which the epilogue loads into the result
//     registers; control never reaches the function's end but through a RETURN. A result through a hidden pointer
//     (MEMORY) is the front end's: the pointer is parameter 0 (U64, arriving in rdi), its bytes copied there, and each
//     RETURN returns it (U64).
//   - hidden_size and hidden_alignment: the bytes of such a result through a hidden pointer and their alignment's log2
//     (at most BUSTER_TIER0_MAX_OBJECT_ALIGNMENT_LOG2), which a call of BUSTER_TIER0_RESULT_HIDDEN writes, or 0. Tier 0
//     needs neither; ir_lower's frame object for such a call's result and the interpreter's native calls take them.
//     hidden_copy is the symbol of the memmove that ir_lower's copy of that object calls where it is past
//     BUSTER_TIER0_MAX_COPY_BYTES, as the front end's copy of a call's object would, or 0; Tier 0 calls nothing through it.
// The parts of an aggregate in registers come from abi_assign's locations alone: eightbyte k (0 and 8, or the high one
// alone with BUSTER_ABI_FLAG_HIGH) in registers[k], a general or an XMM register, an XMM one whole (16 bytes) when it is
// the only part of a 16-byte aggregate. A vector's value is returned the same way, from its object's bytes (result_size
// its bytes): in its vector register whole, or split across vector registers (#1193) where it is wider than the
// target's, as LLVM returns it: xmm0 and xmm1, or xmm0 to xmm3, without AVX, ymm0 and ymm1 without AVX-512F.
//
// How the code reaches the symbols of GLOBAL, GLOBAL_ADDRESS, STORE_GLOBAL and SET_GLOBAL is an optional column, 0 for
// every symbol in the image: symbol_access[s] is SymbolId s's BUSTER_TIER0_ACCESS_*, for each of the `symbol_count`
// SymbolIds from 0, which must cover every symbol those entries name. It is per unit, so that one column serves every
// function of a unit, and a front end that knows which symbols its unit defines fills it: a thread-local by one of the
// two TLS accesses, any other symbol directly or through the GOT. Calls are unaffected: a call of a function outside the
// image goes through the linker's stub.
//
// Long double's constants are an optional column too, 0 for a function without them: x87_constants holds
// x87_constant_count 80-bit values, two words each (the significand, then the sign and exponent in the low 16 bits), and
// a CONST of class F80 is the one its value indexes. `x87` says whether the function has long double values at all: an
// entry of class F80, or a long double result; and `int128` whether it has 128-bit integer values: an entry of class I128
// or U128. A function with either has the memory classes' slots in its frame, and only its compile looks for their
// entries: one without them compiles as if Tier 0 had none.
//
// The vectors' constants and the machine operations are optional columns too, 0 for a function without them:
// vector_constants holds vector_constant_count constants of 64 bytes each (eight words, the vector's first bytes first,
// those past its bytes unread), vector_constant_bytes each one's bytes (4, 8, 16, 32 or 64), and a CONST of class
// VECTOR is the one its value indexes; operations holds operation_count rows (Tier0Operation), the one an X86 entry's
// value indexes. `vectors` says whether the function has VECTOR values or X86 entries. A function with them has the
// vectors' slots in its frame, and only its compile looks for their entries, as long double's are looked for; and it
// runs on a processor with AVX-512 (F, VL, BW and DQ), whose EVEX forms Tier 0's own records for its vectors are: a
// front end gives one to a unit whose target has them, as the intrinsics that make vectors of 64 bytes need. `masks` says
// whether it has MASK values (#179): a function with them has `vectors` too, on the EVEX path (vector_bytes 0), the mask
// stack's depths per entry and its masks' slots, and only its compile looks for them.
//
// The labels whose addresses the code takes (GNU C's labels as values, which JUMP_INDIRECT goes to) are an optional
// column too, 0 for a function without them: label_entries holds label_count entries' indices, each a statement's start
// or the count for the function's end. Tier0Code.label_records gives each one's first record, where the front end
// defines the symbol whose GLOBAL_ADDRESS is the label's address. Jump tables (#785) are optional columns of their own,
// table_count of them: label_tables gives each label its table, 1 + t for table t's and 0 for a label whose address the
// code takes, table t's labels after table t - 1's, and table_jumps each table's JUMP_INDIRECT, its entry's index, in
// increasing order. A table's jump reaches its table's labels alone, and any other JUMP_INDIRECT (a goto *) the labels of
// no table; Tier 0's code takes every label for a target of every JUMP_INDIRECT all the same.
// table_addresses optionally gives each table's GLOBAL_ADDRESS entry, in increasing order and before its jump: a U64
// direct symbol address, which ir_lower may materialize once in its preheader (#1217). NULL preserves ordinary entry
// lowering; GOT and TLS accesses cannot be moved by this column. Tier 0 validates it and leaves its code unchanged.
//
// The tail calls (TAIL_CALL entries, #147's musttail) are an optional column too, 0 for a function without them:
// call_tails[c] is 1 for a row of the calls table that a TAIL_CALL calls, and 0 for a CALL's. A tail call's row passes
// what the function's own entry takes (a front end checks that their signatures match, as clang does): it isn't
// variadic, nor is the function (incoming_variadic is null), its result (AbiReturn) is the function's, its stack
// arguments end within the function's own incoming ones (tier0_incoming_bytes), and it has no result object: a result
// through a hidden pointer goes where the function's own hidden pointer (parameter 0) points, which the call passes on.
// Tier0Code.tail_records gives each one's jump.
//
// A function that calls __builtin_eh_return (#148, `eh_return`) unwinds to a handler through a tail call's row of its
// own, call_tails[c] BUSTER_TIER0_TAIL_EH: an indirect one, whose callee is the handler, of one U64 argument in rcx, the
// offset (tier0_tail_call_valid). The function may be variadic, and its other tail calls musttail ones. Its frame has a
// frame pointer and saves every callee-saved register and then rdx and rax (LLVM's CSR_64EHRet, which libgcc's unwinder,
// uw_install_context, writes through the CFI), and its TAIL_CALL tears the frame down with them all, rsp the CFA plus
// the offset, and jumps to the handler (tier0_emit_tail). Its ordinary returns and its musttail calls step over rax's and
// rdx's slots and leave rax and rdx as the body left them (tier0_emit_teardown).
//
// entry_records asks for each entry's first record in the code (Tier0Code.entry_records), for source rows (#395); a
// compile without it allocates and copies nothing for them. choice_requests asks, the same way, for the immediates'
// requests to the form choice (Tier0Code.choice_records and the rest), for measuring the choice on real functions
// (#221, benchmark-backend-source).
typedef struct Tier0Function Tier0Function;
struct Tier0Function
{
    const uint8_t* kinds;
    const uint8_t* classes;
    const uint64_t* values;
    uint32_t count;
    // Optional bit per typed entry. A set bit on a conditional branch asks Tier 1 to keep it.
    const uint64_t* predictable_branches;
    const uint8_t* local_classes;
    const uint8_t* local_flags;
    uint32_t local_count;
    uint32_t parameter_count;
    const AbiLocation* parameters;
    AbiReturn result;
    const SymbolId* call_targets;
    const uint32_t* call_first;
    const uint32_t* call_argument_counts;
    const uint8_t* call_variadic;
    // Optional row per call: 0 or the one-based index of an AVX-512 intel_ocl_bicc call that can clobber rbp, r12 and r13.
    const uint32_t* call_avx512_ocl;
    uint32_t call_avx512_ocl_count;
    const AbiCall* calls;
    const AbiLocation* argument_locations;
    const uint8_t* argument_classes;
    uint32_t call_count;
    uint32_t argument_count;
    const uint32_t* local_sizes;
    const uint8_t* local_alignments;
    // NULL preserves the ordinary frame. Otherwise abi_assign's named-only own signature, with variadic=true:
    // count == named_count, GP count includes a hidden result pointer, stack_bytes is the end of the named stack
    // slots (not a frame/outgoing-area rounding). The producer retains this borrowed metadata through compilation.
    const AbiCall* incoming_variadic;
    const uint32_t* argument_sizes;
    const uint32_t* call_result_objects;
    uint32_t result_size;
    uint32_t hidden_size;
    uint8_t hidden_alignment;
    SymbolId hidden_copy;
    const uint8_t* symbol_access;
    uint32_t symbol_count;
    const uint64_t* x87_constants;
    uint32_t x87_constant_count;
    bool x87;
    // The output consumer resolves BUSTER_EMITTED_LITERAL references and places the read-only bytes.
    bool pool_x87_constants;
    bool int128;
    // Whether the function saves every callee-saved register and restores it, as LLVM's llvm.eh.unwind.init makes a
    // function that calls __builtin_unwind_init (#148): its frame then holds their values, which an unwinder reads.
    bool unwind_init;
    // Whether the function calls __builtin_setjmp (#148), which returns again when a deeper frame's __builtin_longjmp
    // restores rbp and rsp, leaving every other register as that frame left it, as LLVM's setjmp, which clobbers every
    // register, has it: the function saves every callee-saved register and restores it (as unwind_init's), keeps no
    // local in one (tier0_assign_homes) and no value of its stacks either (its integer depths are the caller-saved
    // registers' alone), and a realigned frame whose base is r15 is refused.
    bool returns_twice;
    // Whether the function calls another function that returns twice (#1847): setjmp's library kin, the catalogue's
    // entries with the 'j' attribute, or one a declaration gives returns_twice. Their longjmp restores the callee-saved
    // registers, and C's contexts for setjmp hold no value of the stacks across its call, so Tier 0's frame needs nothing
    // more. Its IR lowers as any other's, but Tier 1 leaves it to Tier 0 (check_tier1_compile): its call-save rows and
    // spill slots are shared by values whose ranges don't meet on the CFG, which has no edge from a longjmp back to the
    // call, as LLVM's StackSlotColoring stays out of such a function; and neither inliner takes such a callee, as LLVM's
    // isInlineViable doesn't.
    bool calls_returns_twice;
    // Whether the function calls __builtin_eh_return (#148): its frame, and its TAIL_CALL of a BUSTER_TIER0_TAIL_EH row.
    bool eh_return;
    // Whether the function has cleanup landing pads (#4701, under -fexceptions): FRAME_ADDRESS entries of value 1
    // (the exception object in rax, where value 0 is the frame pointer's) after its body's, unreachable by its
    // branches, which the LSDA ranges reach. Tier 1 leaves it to Tier 0, and neither inliner splices it or into it.
    bool eh_pads;
    const uint64_t* vector_constants;
    const uint8_t* vector_constant_bytes;
    uint32_t vector_constant_count;
    const Tier0Operation* operations;
    uint32_t operation_count;
    // The asm statements placed in their callers (#1839), an optional column, 0 for a function without them: call_asm[c]
    // is 1 + b for a CALL of call row c whose callee is asm body b (Tier0AsmBody) of `asm_bodies`, of asm_body_count, and 0
    // for any other call. Such a row has a VOID result and a target of BUSTER_TIER0_CALL_ASM_TARGET, and its arguments
    // are in the registers the template finds them in.
    const uint32_t* call_asm;
    const Tier0AsmBody* asm_bodies;
    uint32_t asm_body_count;
    bool vectors;
    bool masks;
    // Whether a LOAD, STORE, SET, ATOMIC_RMW or ATOMIC_CAS has a segment override (#1447, BUSTER_TYPED_ACCESS_SEGMENT): an
    // access in __seg_fs, __seg_gs or address space 258 (%ss). Validation and compilation strip the overrides out of line (tier0_segments_strip), so that
    // their paths never see one, and the compilation adds each to its entry's records after (tier0_apply_segments).
    // ir_lower refuses such a function, which Tier 0 compiles.
    bool segments;
    // Whether a LOAD, STORE or SET is a volatile access (#3310, BUSTER_TYPED_ACCESS_VOLATILE), which validation and
    // compilation strip as they strip the segment overrides.
    bool volatiles;
    // Vector transport: 0 preserves the EVEX path; 16 uses SSE2 and 32 uses AVX. BUSTER_TIER0_VECTOR_WIDE (64) is the
    // EVEX path at a target with AVX-512F but not AVX512VL (#3880), for a function whose vectors are 4, 8 or 64 bytes,
    // none 16 or 32 (tier0_vector_widths): its moves are AVX-512F's own (vmovdqu64 of a zmm register, EVEX's vmovd and
    // vmovq), its zero vpxord's of a zmm register, and it has no masks.
    // This is the generated function's target, never the compiler host's ISA.
    uint8_t vector_bytes;
    const uint32_t* label_entries;
    uint32_t label_count;
    const uint32_t* label_tables;
    const uint32_t* table_jumps;
    const uint32_t* table_addresses;
    uint32_t table_count;
    const uint8_t* call_tails;
    // The calls that never return (#3910), an optional column, 0 for a function without one: call_noreturn[c] is 1 for a
    // row of the calls table whose callee is declared noreturn (C11's _Noreturn, C23's [[noreturn]], GNU's noreturn, or a
    // library function clang makes so, such as exit and abort) or is called through a noreturn function type, and 0 for any
    // other. Returning from such a call is undefined, so ir_lower ends its CALL's path there (IR_UNREACHABLE), as clang's
    // code generation ends it: no value is live across the call. Tier 0 ignores it.
    const uint8_t* call_noreturn;
    bool entry_records;
    bool choice_requests;
    // The callee-saved registers written by Swift context and error argument moves in this function's calls.
    uint16_t context_call_registers;
    // A caller whose callee pops its arguments needs a frame pointer across the stack-pointer adjustment.
    bool asynchronous_calls;
    // The incoming error value's local plus one. Its address supplies the C parameter; its value returns in r12.
    uint32_t swift_error_parameter;
    // Optional lifetimes of the frame's objects (#177), which Tier 0 ignores and ir_lower turns into IR_LIFETIME markers
    // before their entries: lifetime_count events, event k before entry lifetime_entries[k] (nondecreasing, below
    // count), of local lifetime_locals[k] without BUSTER_TIER0_LIFETIME_END, the end of its object's lifetime where that
    // bit is set and its start otherwise. A local without events lives throughout its function.
    const uint32_t* lifetime_entries;
    const uint32_t* lifetime_locals;
    uint32_t lifetime_count;
    // The frame pointer the options ask for (#177, predefines_frame_pointer's BUSTER_TIER0_FRAME_POINTER_*): none (rbp
    // set only where the function's entries move rsp or its frame is realigned), every frame's, or every frame's whose
    // function calls (BUSTER_TIER0_FRAME_POINTER_NON_LEAF, -momit-leaf-frame-pointer's). A kept frame pointer is pushed
    // first and set to rsp (tier0_frame_registers), so that rbp chains the frames, and is no depth's register. Tier 1's
    // frame takes it too (c_check_tier1.c's Tier1EmitOptions.frame_flags).
    uint8_t frame_pointer;
    // A swift_async_context parameter gives a framed definition an extended frame record.
    bool swift_async_context;
    // Whether the frame and the allocations probe the stack as they grow it (#177, -fstack-clash-protection,
    // predefines_stack_clash): each page below rsp touched before rsp moves past it (tier0_emit_probes,
    // tier0_emit_stack), so that no frame or allocation steps over a guard page. Tier 1's frame takes it too
    // (BUSTER_TIER1_FRAME_PROBE_STACK).
    bool probe_stack;
    // The stack protector (#3558, -fstack-protector, -fstack-protector-strong and -fstack-protector-all, the lowering's
    // check_lower_guard): BUSTER_TIER0_GUARD_ON for a function whose frame keeps a guard, a copy of the thread's canary
    // (fs:0x28) in a slot above its objects (Tier0Frame.guard), which the prologue stores and which the epilogue and each
    // musttail call compare with the canary before the frame goes, calling `stack_check_fail` (__stack_chk_fail's symbol)
    // where they differ (tier0_emit_guard_check); BUSTER_TIER0_GUARD_EXEMPT for one whose no_stack_protector attribute
    // keeps it unguarded whatever the callees spliced into it need (tier0_inline); NONE for any other. Tier 1 leaves a
    // guarded function to Tier 0 (check_tier1_compile).
    uint8_t stack_protector;
    SymbolId stack_check_fail;
    // Indirect branch tracking (#3570, -fcf-protection=branch and =full, CET's IBT), as LLVM's X86IndirectBranchTracking
    // and its jump tables' lowering have it (tier0_mark_branches): an endbr64 right after each direct call of a function
    // that returns twice (one of `twice_symbols`, twice_symbol_count of them), where its longjmp's indirect jump comes back,
    // and at each label whose address the code takes (label_tables' 0s), where a goto * lands; and each jump table's jump
    // (table_jumps) a notrack jmp, so that its labels need none. The function's own entry's endbr64 is the emission's,
    // which decides it by the unit's references (check_program_emit_code). Tier 1 leaves a function with labels to Tier 0.
    bool branch_tracking;
    const SymbolId* twice_symbols;
    uint32_t twice_symbol_count;
    // The registers the function keeps for its caller past System V's callee-saved ones (#147, #1447): preserve_most's
    // and preserve_all's (and no_caller_saved_registers', as clang's x86 handlers keep them), but those its result returns
    // in, which the caller reads (tier0_preserved_general, tier0_preserved_vectors). `preserve_general` has a bit per
    // general register of Tier 0's register set among the caller-saved ones (BUSTER_TIER0_GENERAL_CALLER_SAVED), each
    // pushed after the callee-saved ones and popped before them. `preserve_vectors` keeps the vector registers of its bits
    // (a bit per register: xmm0 to xmm15 or zmm0 to zmm31 for those, and intel_ocl_bicc's xmm8 to xmm15 or zmm16 to zmm31),
    // `preserve_vector_bytes` of each (16, 32 or 64: an XMM's, a YMM's or a ZMM's, which the function's instruction set
    // must have; 64 for any of 16 to 31), and `preserve_mask_bytes` the mask registers k0 to k7 (0, 2 for AVX-512F's kmovw or 8
    // for AVX-512BW's kmovq): each stored into the frame's preserve block, which the prologue reserves right below the
    // pushes, and loaded back before the epilogue's release (tier0_emit_preserve). Such a frame has a frame pointer
    // (tier0_kept_pointer), so that the pushes past rbp's are no transitions of the unwind tables, and no eh_return, tail
    // call or __builtin_setjmp, whose teardowns and frames know nothing of these (tier0_frame_input_valid).
    uint16_t preserve_general;
    uint32_t preserve_vectors;
    uint8_t preserve_vector_bytes;
    uint8_t preserve_mask_bytes;
    // An x86 interrupt service routine (#147, clang's `interrupt`, LLVM's x86_intrcc): BUSTER_TIER0_INTERRUPT_HANDLER, or
    // _ERROR_CODE for one whose exception pushes an error code. The processor enters it with the interrupted code's rip,
    // cs, rflags, rsp and ss on the stack (and the error code below them), not a call's return address, so that a
    // preserving frame of every register (preserve_general and the rest) keeps the interrupted code's registers; its
    // prologue clears the direction flag (cld), as the interrupted code's may be set, and gives its parameters from that
    // stack: the first, the frame's address, in rdi, and the second, the error code, in rsi, both of which the frame
    // saved, so that their System V locations take them as ever (tier0_emit_interrupt). The error code's frame is 8
    // bytes out of a call's alignment, which its reservation makes up; its epilogue steps over the error code. It ends
    // with iretq. It keeps no temporary below rsp, where a nested interrupt's frame would land: its red zone's
    // temporaries are its frame's (Tier0Frame.temporaries). Its result is void. A variadic one's list (#1447) starts at
    // the interrupted code's registers, which its prologue saves before its entry gives rdi and rsi its parameters.
    uint8_t interrupt;
    // Whether the prologue realigns the stack to 16 bytes at least (#1447, x86's force_align_arg_pointer, LLVM's
    // stackrealign), as a frame whose objects need more does (tier0_frame_alignment_vector): its caller, an interrupt
    // handler or code of another ABI, may leave rsp misaligned. Its objects are then aligned whatever rsp was; its
    // incoming stack arguments stay where the caller put them, read through rbp.
    bool realign_stack;
    // Whether the function's target has AVX (#3335), which a front end gives from its target's features: its code then
    // has the VEX forms of Tier 0's legacy SSE records (tier0_vex, x86_vex_forms_tier0), and a vzeroupper before each
    // call, each tail call's teardown and the epilogue's where it names ymm0 to ymm15 or zmm0 to zmm15 (`zero_upper`).
    bool avx;
    // Whether the generated target has AVX-512F: its scalar float/double to U32/U64 truncations use the unsigned
    // forms, including their floating exceptions. Independent of vector transport, which can also need AVX512VL.
    bool avx512f;
    // Tier 0's own (#3335): set by tier0_compile on its copy of the function, never by a front end. Whether the code
    // names a ymm or zmm register below 16, which leaves the upper state dirty, so that a vzeroupper precedes each call but
    // an asm body's, each musttail call's teardown and the epilogue's, but where a ymm or zmm argument or result is live
    // there (tier0_call_wide, tier0_parameters_wide, tier0_result_wide), as clang's VZeroUpperInsertion places them.
    bool zero_upper;
};

#define BUSTER_TIER0_INTERRUPT_HANDLER 1
#define BUSTER_TIER0_INTERRUPT_ERROR_CODE 2

#define BUSTER_TIER0_GUARD_NONE 0
#define BUSTER_TIER0_GUARD_ON 1
#define BUSTER_TIER0_GUARD_EXEMPT 2

#define BUSTER_TIER0_LIFETIME_END 0x80000000u
#define BUSTER_TIER0_FRAME_POINTER_NONE 0
#define BUSTER_TIER0_FRAME_POINTER_ALL 1
#define BUSTER_TIER0_FRAME_POINTER_NON_LEAF 2
// A call_tails value: a musttail call's row, or __builtin_eh_return's (Tier0Function.eh_return).
#define BUSTER_TIER0_TAIL_CALL 1
#define BUSTER_TIER0_TAIL_EH 2
// The registers an eh_return function saves past the callee-saved ones, rdx's push then rax's (Tier0Frame.eh_return).
#define BUSTER_TIER0_EH_PUSHES 2
#define BUSTER_TIER0_CONTEXT_REGISTERS (1u << X86_REGISTER_R13 | 1u << X86_REGISTER_R14)
#define BUSTER_TIER0_SWIFT_ERROR_REGISTER (1u << X86_REGISTER_R12)
#define BUSTER_TIER0_FIXED_ARGUMENT_REGISTERS (BUSTER_TIER0_CONTEXT_REGISTERS | BUSTER_TIER0_SWIFT_ERROR_REGISTER)

// ---------------------------------------------------------------------------------------------------------------------
// Registers and moves the stream names

// A register set: a bit per general register (bits 0 to 15) and per XMM register (bits 16 to 31).
#define BUSTER_TIER0_GENERAL_REGISTERS 16
// The mask registers a preserving frame keeps (Tier0Function.preserve_mask_bytes): k0 to k7.
#define BUSTER_TIER0_PRESERVE_MASKS 8
#define BUSTER_TIER0_XMM(n) (BUSTER_TIER0_GENERAL_REGISTERS + (n))
#define BUSTER_TIER0_GENERAL_CALLER_SAVED                                                                              \
    (1u << X86_REGISTER_RAX | 1u << X86_REGISTER_RCX | 1u << X86_REGISTER_RDX | 1u << X86_REGISTER_RSI |               \
     1u << X86_REGISTER_RDI | 1u << X86_REGISTER_R8 | 1u << X86_REGISTER_R9 | 1u << X86_REGISTER_R10 |                \
     1u << X86_REGISTER_R11)
#define BUSTER_TIER0_XMM_ALL 0xffff0000u
// The convention's registers: arguments and parameters arrive in rdi, rsi, rdx, rcx, r8, r9 and xmm0 to xmm7, and
// results in rax, rdx, xmm0 and xmm1 (and xmm2 and xmm3, a vector's split across four: tier0_vector_result_parts, which
// checks its registers itself), and a call's static chain in r10 (#148), which __builtin_call_with_static_chain's front
// end puts there. abi_assign's locations name no others, and the emitters take no others there: the
// prologue sets a frame pointer's rbp and copies through rax and xmm15 before the parameters move, and doesn't save a
// register a parameter stays in; a call sets al and calls through r11; the epilogue loads the result before it pops the
// callee-saved registers.
#define BUSTER_TIER0_ARGUMENT_REGISTERS                                                                                \
    (1u << X86_REGISTER_RDI | 1u << X86_REGISTER_RSI | 1u << X86_REGISTER_RDX | 1u << X86_REGISTER_RCX |               \
     1u << X86_REGISTER_R8 | 1u << X86_REGISTER_R9 | 1u << X86_REGISTER_R10 | 0xffu << BUSTER_TIER0_XMM(0))
#define BUSTER_TIER0_RESULT_REGISTERS (1u << X86_REGISTER_RAX | 1u << X86_REGISTER_RDX | 3u << BUSTER_TIER0_XMM(0))

// The mask stack's depths in registers (#179), k1 to k7: deeper masks live in their frame slots, and an operation's
// masks fit in these (tier0_operation_valid). Tier 0 maps a depth to its register (tier0_mask_register).
#define BUSTER_TIER0_MASK_DEPTHS 7

// Tier0Function.vector_bytes of the EVEX path at a target with AVX-512F but not AVX512VL (#3880).
#define BUSTER_TIER0_VECTOR_WIDE 64

// A copy of at most this many bytes moves 8 bytes at a time through a general register, as Tier 1 does: a small
// aggregate is often built by 8-byte stores, and a 16-byte load spanning two of them can't forward (#1375). A larger
// one moves 16 bytes at a time through an XMM register, in one of two shapes (#2693), which tier0_copy's `halves`
// chooses by where the source's bytes likely come from:
// - a local (tier0_copy_local_source), which its fields' 8-byte stores often built just before: each 16 bytes loaded
//   as two 8-byte halves (movsd, movhps) and stored whole (movups), so that no load spans two of the stores;
// - any other source, and a call's aggregate arguments, which a 16-byte copy stored: a 16-byte load and store (movups)
//   per 16 bytes, half the loads, which bound the copy of a cold source or of one a 16-byte copy wrote.
// On the 9700X, against 16-byte loads, halves copy a 64- to 256-byte struct just built by 8-byte stores in 0.26 to
// 0.63 times the cycles, a cold one in 1.0 to 1.70 times, and one a 16-byte copy just wrote in 1.44 to 1.65 times;
// 8-byte pieces are no faster than halves for the struct just built or the cold one (buster-performance's
// copy-shapes-2693-2026-11-15).
#define BUSTER_TIER0_COPY_NARROW_BYTES 32

// Each range encodes a move length and a vector width, with at most eight live pieces.
// Keep all values contiguous so the typed validators can use a single upper bound.
#define BUSTER_TIER0_MOVE_PIECES 8u
#define BUSTER_TIER0_MAX_MOVE_BYTES (64u * BUSTER_TIER0_MOVE_PIECES)
#define BUSTER_TIER0_MOVE_XMM_BIAS (BUSTER_TIER0_MAX_COPY_BYTES - BUSTER_TIER0_COPY_NARROW_BYTES)
#define BUSTER_TIER0_MOVE_XMM_LAST (BUSTER_TIER0_MOVE_XMM_BIAS + 16u * BUSTER_TIER0_MOVE_PIECES)
#define BUSTER_TIER0_MOVE_YMM_BIAS (BUSTER_TIER0_MOVE_XMM_LAST - BUSTER_TIER0_COPY_NARROW_BYTES)
#define BUSTER_TIER0_MOVE_YMM_LAST (BUSTER_TIER0_MOVE_YMM_BIAS + 32u * BUSTER_TIER0_MOVE_PIECES)
#define BUSTER_TIER0_MOVE_ZMM_BIAS (BUSTER_TIER0_MOVE_YMM_LAST + 1u - 64u)
#define BUSTER_TIER0_MAX_COPY_VALUE (BUSTER_TIER0_MOVE_ZMM_BIAS + BUSTER_TIER0_MAX_MOVE_BYTES)

// ---------------------------------------------------------------------------------------------------------------------
// Errors and validation

typedef enum Tier0Error
{
    TIER0_OK,
    // An entry no template or deferred emitter covers yet: `node` names it.
    TIER0_ERROR_UNSUPPORTED,
    // The mask stack exceeds its byte-depth bound, or one deferred entry needs more registers than its window has.
    TIER0_ERROR_DEPTH,
    // The output arena or the scratch arena has no room.
    TIER0_ERROR_MEMORY,
    // tier0_validate's alone: the stream breaks a rule (`node` and Tier0Check.rule say which).
    TIER0_ERROR_INVALID,
} Tier0Error;

// What tier0_validate found: TIER0_OK, or TIER0_ERROR_INVALID with the first entry that breaks a rule and the rule
// (a short description, for the tests' messages).
typedef struct Tier0Check Tier0Check;
struct Tier0Check
{
    Tier0Error error;
    uint32_t node;
    const char* rule;
};

// Whether the function keeps the typed stream's rules (the kinds, classes and values, operands and depths, targets and
// the stacks at them, locals and calls): the lowering's check of every function it lowers, and the tests'. The vector
// path, which leaves to the scalar validator whatever it doesn't take, so that a refusal is always the scalar's.
static __attribute__((unused)) Tier0Check tier0_validate(const Tier0Function* function);
// The same an entry at a time: the twin, with identical results.
static __attribute__((unused)) Tier0Check tier0_validate_scalar(const Tier0Function* function);

#endif
