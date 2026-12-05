// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The System V AMD64 calling convention (#137): where each argument and result of a call or of a function's entry is
// passed, as data for the code generator (Tier 0, #136), which emits every instruction. docs/calling-convention.md has
// the design and its 9700X measurements. The reference is clang 23 on x86-64 Linux, as #154 decided: its X86_64ABIInfo
// (classify, merge, postMerge, classifyArgumentType, classifyReturnType, getIndirectResult and computeInfo) decides,
// and LLVM's x86-64 calling convention places what clang leaves to it. Their sources were read for these rules; none of
// them is copied. test-calling-convention checks them against clang and GCC by linking callers and callees made of
// encoder records with C that they compiled.
//
// Classification (the psABI's 3.2.3): each eightbyte of a type gets a class, BUSTER_ABI_INTEGER to BUSTER_ABI_MEMORY in
// clang's order, and a type's two classes are an AbiClasses byte (the low eightbyte's in bits 0 to 2, the high one's in
// bits 4 to 6). clang classifies an aggregate's members at their offsets within the outermost aggregate, so each type is
// classified once into a row: its classes at each byte offset 0 to 15 of an enclosing aggregate of at most 16 bytes,
// which is every place clang's recursion can ask for them (row[0] is the type's own, and a place the type can't be at
// holds MEMORY). A record's or an array's row is then a fold of its members' rows, each shifted by its member's offset,
// merged lane by lane with clang's merge (a 64-entry table) and post-merged, its 16 offsets at once: n members cost n
// merges, whatever the nesting. MEMORY is canonical: a class pair with MEMORY in either half is MEMORY in both
// (BUSTER_ABI_IN_MEMORY), since MEMORY in either half passes the whole value in memory.
//
// clang's own rules, mimicked where GCC passes otherwise (the tests skip them with GCC; the document lists them):
// _Atomic types are MEMORY, so _Atomic aggregates and records with an _Atomic or nullptr_t member go in memory, and
// _Atomic scalars and nullptr_t are passed as their values, in registers LLVM gives them without clang counting them
// (BUSTER_ABI_PASS_UNCOUNTED), which shifts the arguments after them; records with a flexible array member go in memory;
// __fp16 is MEMORY; vectors of 4 bytes or less are INTEGER whatever their elements. And where clang's LLVM types decide
// the registers (abi_storage and abi_layout model the types it needs, a struct's bit-fields in clang's access units:
// abi_bit_field_unit): an i128 at a record's offset 0 makes it one value LLVM never splits (BUSTER_ABI_PASS_PAIR) when
// its low eightbyte is INTEGER, whatever the high one is, and with another low eightbyte an INTEGER high one is refused
// (UNSUPPORTED); a narrow low part with a high part not aligned to 8, or a union's fp128, goes in a general register
// (LOW_GENERAL); a vector result LLVM demotes to a hidden pointer isn't in clang's count (DEMOTED); a vector of one
// element is its element's value (HALVES for a <1 x i128>); an _Atomic of a type of no size is larger to LLVM than in
// C, and so is a packed struct that ends in one, whose copies take LLVM's size (LARGER, GROWN: abi_copy_bytes); an
// _Atomic vector of bools is the integer clang stores it as; a vector LLVM packs in memory (of bools, narrow _BitInts or
// long doubles) is smaller to LLVM than in C (SMALLER), and one LLVM breaks into its elements returns them as LLVM
// does (abi_vector_llvm); and what LLVM splits into more values than a location holds, or lays out otherwise than C,
// is refused (UNSUPPORTED: abi_value_splits, abi_vector_llvm, abi_single_member, abi_copy_bytes).
//
// Assignment (computeInfo): an argument whose classes need general and vector registers takes them in order (rdi,
// rsi, rdx, rcx, r8 and r9; xmm0 to xmm7) if all of them are free, and otherwise goes whole to the stack, the registers
// staying free for the arguments after it. A result in MEMORY makes the caller pass its address in rdi. The stack
// arguments are at increasing offsets from rsp at the call, each aligned to 8 or to its alignment if larger. Where
// clang's count runs ahead of the registers LLVM gives (after an UNCOUNTED one, a PAIR LLVM put on the stack, a
// LOW_GENERAL one or a DEMOTED result), what clang leaves to LLVM as a value, a scalar or a small aggregate passed as an
// integer, takes the register LLVM still has (abi_assign_lanes); one that needs two may be split (SPLIT).
//
// Entry points: abi_initialize (the table, with the builtin types classified), abi_classify_all (every complete type
// not yet classified, in levels whose types depend only on earlier ones) and abi_classify (one such level: the vector
// path); abi_assign (many calls' arguments and results: the vector path, 16 arguments at a time across calls);
// abi_classes and abi_va_arg (va_arg's plan for a type). The classification has one implementation, the vector fold,
// which needs no memory but the stack, as do abi_classify_levels' scans (#2957). The assignment is the prefix sums for
// most calls and a per-call kernel, a call's arguments 16 at a time, for those the sums can't place, with no memory but
// the stack either (#2958, #3375).
//
// Who writes what: the table is the code generator's, which classifies after the front end has made the types (the
// type table's columns never change once written, but a tag's at its completion, after which abi_classify_all
// classifies it). Lanes may read it while none writes.
//
// main.c and calling_convention_benchmark.c include this file after lane.c (Arena, Scratch) and c_types.c (TypeTable).
// Layout, in this order:
//   - API: the classes (BUSTER_ABI_INTEGER ...) and AbiClasses, the registers (BUSTER_ABI_RAX ...), the convention's
//     constants, the pass bits (BUSTER_ABI_PASS_*), AbiReturn, AbiLocation, AbiCall, AbiSignatures, AbiVaArg, AbiVaList,
//     AbiTable and the prototypes.
//   - Classes: abi_merge_class (the merge table's definition) and abi_canonical.
//   - Simple types (everything but records and arrays): AbiSimple, abi_simple_fixed, abi_simple_current,
//     abi_resolved_index, abi_simple_floating, abi_simple, abi_simple_row and abi_alignment_bytes_log2.
//   - Finishing a type: abi_atomic_alignment_log2, abi_canonical_alignment_log2; clang's LLVM types
//     (abi_member_storage, a struct's bit-fields' access units (abi_integer_bytes, abi_unit_limit, AbiUnit,
//     abi_bit_field_unit), a large record's storage for an array of no elements of it (abi_wide_record, AbiWideFrame,
//     abi_wide_alignment, abi_open_storage), abi_union_storage_member, abi_storage, abi_layout and its helpers (a unit's
//     abi_unit_leaves, abi_unit_covered and abi_bit_field_data among them), abi_sse_part, abi_integer_part,
//     abi_low_general, abi_is_pair); values and results (abi_value_type, abi_vector_element, abi_value_class,
//     abi_value_splits, abi_value_alignment_log2, abi_is_aggregate, abi_is_illegal_vector, abi_extension,
//     abi_value_result, abi_result); abi_end_memory, abi_copy_bytes; the rare path (AbiRare, abi_demoted_result,
//     abi_registers_result, abi_vector_llvm, abi_single_member, abi_finish_rare); abi_finish_passing, abi_finish and
//     abi_copy.
//   - The vector classification: AbiFold, the members' and elements' parts (AbiPart, AbiPartState, abi_member_part,
//     abi_element_part, abi_finish_parts), abi_lane_offsets, abi_aligned_lanes, abi_possible_lanes, abi_shifted_row,
//     abi_member_entry, AbiFoldLane, abi_fold_lane, abi_fold_lane_empty, abi_fold_entry, abi_merge_vector,
//     abi_post_merge_vector, abi_fold_group, abi_fold_window, abi_store_row and abi_classify.
//   - The drivers: abi_capacity_bytes, abi_initialize, abi_classifiable, abi_is_classified, abi_wide_classified,
//     abi_members_classified, abi_dependencies_classified, abi_is_larger_root, abi_schedule_wide, abi_unclassified,
//     AbiCensus, abi_census, AbiScanned, abi_classify_scan, abi_classify_pending, abi_classify_levels, abi_classify_all
//     and abi_classes.
//   - Assignment: abi_stack_place (the interpreter's), the prefix sums' AbiScan, abi_scan, abi_scan_add and abi_scan_or,
//     the per-call kernel (AbiLanesArguments, AbiLanesDecision, abi_lanes_decide, abi_lanes_sum, abi_lanes_sum64,
//     abi_lanes_place, abi_assign_lanes), abi_assign_deferred and abi_assign.
//   - va_arg: abi_va_arg.

#include <stdint.h>
#include <stdbool.h>
#include <string.h>

// CPU architecture dependent includes
#include "host_isa.h"

// ---------------------------------------------------------------------------------------------------------------------
// API

// The classes, in clang's order (X86_64ABIInfo::Class), which the merge table's index follows.
#define BUSTER_ABI_INTEGER 0
#define BUSTER_ABI_SSE 1
#define BUSTER_ABI_SSEUP 2
#define BUSTER_ABI_X87 3
#define BUSTER_ABI_X87UP 4
#define BUSTER_ABI_COMPLEX_X87 5
#define BUSTER_ABI_NO_CLASS 6
#define BUSTER_ABI_MEMORY 7
#define BUSTER_ABI_CLASS_COUNT 8

// A type's classes: the low eightbyte's in bits 0 to 2 and the high one's in bits 4 to 6.
typedef uint8_t AbiClasses;
#define BUSTER_ABI_CLASSES(low, high) ((AbiClasses)((low) | (high) << 4))
#define BUSTER_ABI_LOW(classes) ((uint8_t)((classes) & 7))
#define BUSTER_ABI_HIGH(classes) ((uint8_t)((classes) >> 4 & 7))
#define BUSTER_ABI_IN_MEMORY BUSTER_ABI_CLASSES(BUSTER_ABI_MEMORY, BUSTER_ABI_MEMORY)
#define BUSTER_ABI_NOTHING BUSTER_ABI_CLASSES(BUSTER_ABI_NO_CLASS, BUSTER_ABI_NO_CLASS)
// A row: a type's classes at each byte offset of an enclosing aggregate of at most this many bytes.
#define BUSTER_ABI_ROW_BYTES 16
// The largest aggregate the psABI passes in registers (two eightbytes), and the largest clang classifies at all (eight
// eightbytes, Rule 1; beyond that, MEMORY).
#define BUSTER_ABI_REGISTER_BYTES 16
#define BUSTER_ABI_MAX_CLASSIFIED_BYTES 64

// Registers, as the encoder numbers them (X86Register: RAX 0 ... R15 15), a vector register's number (XMM0 0, or YMM0
// or ZMM0 by the value's size) plus BUSTER_ABI_REGISTER_VECTOR, and an x87 register's (ST0 0) plus
// BUSTER_ABI_REGISTER_X87.
#define BUSTER_ABI_RAX 0
#define BUSTER_ABI_RCX 1
#define BUSTER_ABI_RDX 2
#define BUSTER_ABI_RBX 3
#define BUSTER_ABI_RSP 4
#define BUSTER_ABI_RBP 5
#define BUSTER_ABI_RSI 6
#define BUSTER_ABI_RDI 7
#define BUSTER_ABI_R8 8
#define BUSTER_ABI_R9 9
#define BUSTER_ABI_R10 10
#define BUSTER_ABI_R11 11
#define BUSTER_ABI_R12 12
#define BUSTER_ABI_R13 13
#define BUSTER_ABI_R14 14
#define BUSTER_ABI_R15 15
#define BUSTER_ABI_REGISTER_VECTOR 0x20
#define BUSTER_ABI_REGISTER_X87 0x40
#define BUSTER_ABI_REGISTER_NONE 0xff

// The convention's constants: the argument registers, in order, the result registers, the registers a function must
// preserve (a bit per general register; also the x87 control word and MXCSR's control bits), the red zone below rsp
// that a leaf function may use, and rsp's alignment at a call (more when an argument on the stack is aligned more).
#define BUSTER_ABI_INTEGER_ARGUMENTS 6
#define BUSTER_ABI_VECTOR_ARGUMENTS 8
static const uint8_t abi_integer_arguments[BUSTER_ABI_INTEGER_ARGUMENTS] = {
    BUSTER_ABI_RDI,
    BUSTER_ABI_RSI,
    BUSTER_ABI_RDX,
    BUSTER_ABI_RCX,
    BUSTER_ABI_R8,
    BUSTER_ABI_R9,
};
#define BUSTER_ABI_INTEGER_RESULTS 2
static const uint8_t abi_integer_results[BUSTER_ABI_INTEGER_RESULTS] = {
    BUSTER_ABI_RAX,
    BUSTER_ABI_RDX,
};
#define BUSTER_ABI_CALLEE_SAVED                                                                                        \
    (1u << BUSTER_ABI_RBX | 1u << BUSTER_ABI_RBP | 1u << BUSTER_ABI_R12 | 1u << BUSTER_ABI_R13 | 1u << BUSTER_ABI_R14 | \
     1u << BUSTER_ABI_R15)
#define BUSTER_ABI_RED_ZONE_BYTES 128
#define BUSTER_ABI_STACK_ALIGNMENT_LOG2 4
// A stack argument's slot: its size rounded up to this, aligned to this or to its alignment if larger.
#define BUSTER_ABI_SLOT_BYTES 8
// Swift's extended frame adds the context and a second word below the tagged frame pointer.
#define BUSTER_ABI_SWIFT_CONTEXT_FRAME_SLOTS 2
#define BUSTER_ABI_SWIFT_CONTEXT_FRAME_BYTES (BUSTER_ABI_SWIFT_CONTEXT_FRAME_SLOTS * BUSTER_ABI_SLOT_BYTES)
#define BUSTER_ABI_SWIFT_CONTEXT_FRAME_TAG_BIT 60
#define BUSTER_ABI_SLOT_LOG2 3
// A variadic call sets al to the number of vector registers its arguments use (an upper bound, 0 to 8).
#define BUSTER_ABI_VARIADIC_COUNT_REGISTER BUSTER_ABI_RAX

// A variadic function's register save area, which its prologue fills: rdi to r9 at 0, 8 ... 40, then xmm0 to xmm7 in
// 16-byte slots from 48 (the vector ones only when al isn't 0). va_list is a one-element array of AbiVaList, whose
// offsets point into it: gp_offset from 0 to 48, fp_offset from 48 to 176.
#define BUSTER_ABI_SAVE_AREA_BYTES 176
#define BUSTER_ABI_SAVE_AREA_VECTOR_OFFSET 48
#define BUSTER_ABI_SAVE_AREA_VECTOR_SLOT_BYTES 16

typedef struct AbiVaList AbiVaList;
struct AbiVaList
{
    uint32_t gp_offset;
    uint32_t fp_offset;
    uint64_t overflow_arg_area;
    uint64_t reg_save_area;
};
_Static_assert(sizeof(AbiVaList) == 24, "the psABI's va_list element is 24 bytes");

// How a classified type is passed (AbiTable.pass), from its classes and what it is:
//   - LOW_INTEGER ... HIGH_SSE: the register class of each eightbyte passed in a register (none for a MEMORY or
//     IGNORE type). A high eightbyte without a low one (the low one is padding) passes the high one alone.
//   - VECTOR: SSE then SSEUP: one vector register holds the value's payload (XMM, or a YMM or ZMM register when WIDE:
//     abi_vector_payload_bytes and abi_vector_register_bytes). A record of a size no vector register has carries its
//     first bytes alone, as clang's <size / 8 x double> (#2113), while its object and byval copies keep the C size.
//   - WIDE: a VECTOR whose payload is past 16 bytes, in a YMM or a ZMM register. LLVM passes it in that register only in
//     a call that isn't variadic, and on the stack otherwise, as it does any VECTOR value it has no register left for (a
//     slot of the register's width, aligned to it: PAYLOAD): named, after clang has counted a vector register for it;
//     unnamed, MEMORY, uncounted. (clang classifies a WIDE union of a 16-byte member and a long array SSE, SSEUP as an
//     unnamed argument too, counts a vector register for it and puts it on the stack all the same, while its va_arg
//     reads it from the save area: there is no convention there to follow but GCC's, memory.)
//   - MEMORY: on the stack as an argument (MEMORY, X87 and COMPLEX_X87). As a result: through a hidden pointer if
//     AGGREGATE, otherwise in st0 (X87), st0 and st1 (COMPLEX_X87) or as UNCOUNTED says.
//   - UNCOUNTED: MEMORY by its class, but a scalar clang passes as its value, in a register LLVM gives it (VALUE says
//     which kind) and clang doesn't count, or on the stack once there is none: nullptr_t and _Atomic scalars.
//   - IGNORE: nothing to pass (both classes NO_CLASS: an empty struct, a struct of unnamed bit-fields).
//   - PAIR: one 128-bit integer value (clang's i128) that LLVM never splits between a register and the stack; with a
//     high eightbyte NO_CLASS or SSE too (an i128 a union stores, as union { int a; unsigned _BitInt(128) : 127; }),
//     which clang counts and passes as two INTEGER eightbytes (HIGH_INTEGER is set and HIGH_SSE isn't, whatever the
//     row says).
//   - SIGN, ZERO: clang's Extend: the caller sign- or zero-extends the value to 32 bits (the callee, for a result).
//   - AGGREGATE: clang's byval: a copy of it on the stack (and, 8 bytes or less with no general register left in
//     clang's count, an integer value instead). Results don't read it: a vector LLVM has no register type for is
//     AGGREGATE as an argument but returned as its value (abi_result reads abi_is_aggregate).
//   - END_MEMORY: a type of no size that is MEMORY at offset 16 though not at 0 (see abi_member_row_at), which only the
//     classification reads.
//   - UNSUPPORTED: what the module doesn't place as clang and LLVM do, which the code generator refuses: an UNCOUNTED
//     value LLVM splits into more parts than a location holds, as no class says (abi_value_splits: an _Atomic vector
//     wider than 16 bytes and than the target's vector registers, or one LLVM breaks into its elements, and an integer
//     of more than 128 bits); a type holding a LARGER one that clang lays out otherwise than the C type, or whose LLVM
//     size the module doesn't keep (abi_copy_bytes); one whose INTEGER high eightbyte clang reads as an i128 from
//     offset 8, under an SSE or NO_CLASS low one (abi_finish).
//   - CLASSIFIED: the type's row and these bits are in the table.
//   - VALUE (bits 16 to 18): an UNCOUNTED value's kind: a general register (GENERAL), two (PAIR), a vector register
//     (VECTOR), x87's, always on the stack (X87), or two halves, each in a general register while one is left and
//     then on the stack (HALVES: a <1 x i128>, which LLVM splits as it never does an i128).
//   - ALIGNMENT (bits 20 to 25): the log2 of its stack slot's alignment: 3, or its own if larger (a scalar's natural
//     one, an aggregate's own, an _Atomic aggregate's canonical type's: abi_atomic_alignment_log2).
//   - LOW_GENERAL (bit 27): the low eightbyte, SSE by its class (LOW_SSE, which clang counts), goes in a general
//     register: clang's type for it is narrow (a bfloat, <2 x half> or <2 x bfloat>) and the high part's isn't aligned
//     to 8, or it is a union's fp128, 16 bytes, so GetX86_64ByValArgumentPair widens it to an i64 (it widens a half or a
//     float to a double).
//   - EMPTY (bit 26): a type of no size. One in memory (a record of a flexible array member alone) takes an 8-byte slot,
//     as LLVM gives a byval argument, unless clang has no general register free and its alignment is 8 or less: clang
//     then passes an aggregate of 8 bytes or less as an integer of its size (getIndirectResult), here an i0, which
//     takes no slot.
//   - LARGER (bit 29): clang's LLVM type for it is larger than its C type, and stack_bytes holds that type's size, which
//     a byval copy takes, rounded up to 8: an _Atomic of a type of no size ({T, [1 x i8]}, as large as T is aligned in
//     LLVM's layout) and a struct that ends in one running past its end (abi_copy_bytes). A type holding one reads it.
//   - GROWN (bit 28): a LARGER type of 8 bytes or less, aligned to 8 or less, whose copy takes more than 8 bytes, so
//     that its slot depends on clang's count: a byval copy of stack_bytes while clang has a general register free, and
//     once it has none an integer of its size (getIndirectResult), in a general register LLVM has left or 8 bytes of the
//     stack.
//   - SMALLER (bit 30): clang's LLVM type for it is smaller than its C type: a vector whose elements LLVM packs in
//     memory (bools, _BitInts narrower than a byte, long doubles: abi_vector_llvm), whose objects clang makes that small
//     though sizeof says more. stack_bytes holds that type's size, rounded up to 8: a copy of it takes those bytes, and
//     so does what a callee stores through a hidden pointer, the rest of the C type being padding.
#define BUSTER_ABI_PASS_LOW_INTEGER 0x0001u
#define BUSTER_ABI_PASS_LOW_SSE 0x0002u
#define BUSTER_ABI_PASS_HIGH_INTEGER 0x0004u
#define BUSTER_ABI_PASS_HIGH_SSE 0x0008u
#define BUSTER_ABI_PASS_REGISTER_CLASSES 0x000fu
#define BUSTER_ABI_PASS_VECTOR 0x0010u
#define BUSTER_ABI_PASS_WIDE 0x0020u
#define BUSTER_ABI_PASS_MEMORY 0x0040u
#define BUSTER_ABI_PASS_UNCOUNTED 0x0080u
#define BUSTER_ABI_PASS_IGNORE 0x0100u
#define BUSTER_ABI_PASS_PAIR 0x0200u
#define BUSTER_ABI_PASS_SIGN 0x0400u
#define BUSTER_ABI_PASS_ZERO 0x0800u
#define BUSTER_ABI_PASS_AGGREGATE 0x1000u
#define BUSTER_ABI_PASS_END_MEMORY 0x2000u
#define BUSTER_ABI_PASS_UNSUPPORTED 0x4000u
#define BUSTER_ABI_PASS_CLASSIFIED 0x8000u
#define BUSTER_ABI_PASS_VALUE_SHIFT 16
#define BUSTER_ABI_PASS_VALUE (7u << BUSTER_ABI_PASS_VALUE_SHIFT)
#define BUSTER_ABI_PASS_HIGH_I32 0x00080000u
#define BUSTER_ABI_PASS_ALIGNMENT_SHIFT 20
#define BUSTER_ABI_PASS_ALIGNMENT (63u << BUSTER_ABI_PASS_ALIGNMENT_SHIFT)
#define BUSTER_ABI_PASS_EMPTY 0x04000000u
#define BUSTER_ABI_PASS_LOW_GENERAL 0x08000000u
#define BUSTER_ABI_PASS_GROWN 0x10000000u
#define BUSTER_ABI_PASS_LARGER 0x20000000u
#define BUSTER_ABI_PASS_SMALLER 0x40000000u
#define BUSTER_ABI_PASS_LOW_I32 0x80000000u
#define BUSTER_ABI_VALUE_NONE 0
#define BUSTER_ABI_VALUE_GENERAL 1
#define BUSTER_ABI_VALUE_PAIR 2
#define BUSTER_ABI_VALUE_VECTOR 3
#define BUSTER_ABI_VALUE_X87 4
#define BUSTER_ABI_VALUE_HALVES 5

// A result: IGNORE (void, or nothing to return), REGISTERS (registers[] in order, part i at byte i * part_bytes, past
// the low eightbyte with HIGH: eightbytes, a vector register's, or for an x87 register 16 for an 80-bit value, 10 for
// one of a vector of long doubles, which LLVM packs, and 8 for a double), or MEMORY (the caller passes the address of
// the result in rdi, and the callee returns it in rax). flags: SIGN or ZERO (clang's IR has the callee extend to 32
// bits, which LLVM's x86-64 code doesn't, nor GCC's: a caller extends a narrow result itself), HIGH, and DEMOTED: a
// value clang returns that LLVM returns through a hidden pointer, rdi, which clang doesn't count.
#define BUSTER_ABI_RESULT_IGNORE 0
#define BUSTER_ABI_RESULT_REGISTERS 1
#define BUSTER_ABI_RESULT_MEMORY 2
#define BUSTER_ABI_RESULT_PARTS 4

typedef struct AbiReturn AbiReturn;
struct AbiReturn
{
    uint8_t kind;
    uint8_t flags;
    uint8_t part_bytes;
    uint8_t registers[BUSTER_ABI_RESULT_PARTS];
    union
    {
        // The generated ordinary ABI catalogue initializes this byte as padding.
        uint8_t padding;
        // Number of 8-byte caller stack slots popped by a Swift asynchronous return.
        uint8_t callee_pop_slots;
    };
};
_Static_assert(sizeof(AbiReturn) == 8, "a result is 8 bytes");

// A mixed Swift record encodes component starts, widths and register classes. A layout
// uses two-byte units for adjacent halves, four for ordinary scalars and eight for full vectors.
typedef struct AbiSwiftLayout AbiSwiftLayout;
struct AbiSwiftLayout
{
    uint8_t starts;
    uint8_t floating;
    uint8_t wide;
    uint8_t upper_shift;
    uint8_t unit_bytes;
    uint8_t integer_pairs;
    uint8_t byte_parts;
    uint8_t overlap;
    uint8_t align32;
    uint8_t scalar_bytes[BUSTER_ABI_RESULT_PARTS];
    uint32_t object_offsets[BUSTER_ABI_RESULT_PARTS];
    uint8_t value_bytes[BUSTER_ABI_RESULT_PARTS];
    bool storage;
    uint8_t extended;
    uint8_t count;
    bool indirect_result;
};

// High lanes address a second sixteen-byte region beginning at 16 << upper_shift.
#define BUSTER_ABI_SWIFT_MAX_UPPER_SHIFT 11u
static inline uint16_t abi_swift_lane_offset(uint32_t lane, uint32_t upper_shift)
{
    return (uint16_t)(lane < 4 ? 4 * lane : (16u << upper_shift) + 4 * (lane - 4));
}

static inline uint16_t abi_swift_offset(uint8_t starts, uint32_t k, uint32_t upper_shift)
{
    while (k != 0 && starts != 0)
    {
        starts &= (uint8_t)(starts - 1);
        k -= 1;
    }
    return starts != 0 ? abi_swift_lane_offset((uint32_t)__builtin_ctz((unsigned)starts), upper_shift) : 0;
}

static inline uint8_t abi_swift_width(uint8_t wide, uint32_t k)
{
    return (wide & (1u << k)) != 0 ? 8 : 4;
}

// Two width bits per eightbyte suffice for the halfword layout. A component alone
// at its start may use 2, 4 or 8 bytes. Otherwise each aligned four-byte slot
// has one bit to distinguish a two-byte component from a four-byte component.
static inline bool abi_swift_half_group_valid(uint32_t starts, uint32_t widths)
{
    const uint32_t allowed = ((starts & 3u) == 1) | ((uint32_t)((starts >> 2) == 1) << 1);
    return starts == 1 ? widths < 3 : (widths & ~allowed) == 0;
}

static inline bool abi_swift_widths_valid(uint32_t starts, uint32_t widths, uint32_t count, bool half)
{
    return half ? abi_swift_half_group_valid(starts & 15u, widths & 3u) && abi_swift_half_group_valid(starts >> 4, widths >> 2) :
                  (widths >> count) == 0;
}

static inline uint8_t abi_swift_half_width(uint8_t starts, uint8_t widths, uint32_t k)
{
    const uint32_t lane = abi_swift_offset(starts, k, 0) / 4u;
    const uint32_t group = (starts >> (lane & 4u)) & 15u;
    const uint32_t bits = (widths >> ((lane & 4u) / 2)) & 3u;
    const uint32_t shift = group == 1 ? bits : (lane & 1u) == 0 ? (bits >> ((lane & 3u) / 2)) & 1u : 0;
    return (uint8_t)(2u << shift);
}

// The natural format stores log2(width / 2) per component. The low half of
// an integer pair begins at a 16-byte boundary even though its width is eight.
static inline uint8_t abi_swift_natural_width(uint8_t widths, uint32_t byte_parts, uint32_t k)
{
    const uint32_t code = (widths >> (2 * k)) & 3u;
    return code == 3 && (byte_parts & (1u << k)) != 0 ? 1u : (uint8_t)(2u << code);
}

// A rounded GP component may cover bytes also carried by an adjacent SSE
// component. The ABI still assigns both registers in source field order.
static inline uint32_t abi_swift_natural_start(uint32_t end, uint32_t alignment, bool overlap, bool floating)
{
    return !overlap ? (end + alignment - 1) & ~(alignment - 1) :
           floating ? end - alignment : (end - 1) & ~(alignment - 1);
}

static inline uint16_t abi_swift_natural_offset(uint8_t widths, uint32_t pairs, uint32_t byte_parts, uint32_t floating, uint32_t overlap, uint32_t align32, uint32_t k)
{
    uint32_t end = 0;
    for (uint32_t j = 0; j <= k; j += 1)
    {
        const uint32_t bytes = abi_swift_natural_width(widths, byte_parts, j);
        const uint32_t alignment = align32 != 0 && j == align32 ? 32u : (pairs & (1u << j)) != 0 ? 16u : bytes;
        end = abi_swift_natural_start(end, alignment, ((overlap << 1) & (1u << j)) != 0, (floating & (1u << j)) != 0);
        end += j < k ? bytes : 0;
    }
    return (uint16_t)end;
}

#define BUSTER_ABI_RESULT_SWIFT_OVERLAP 0x10u
#define BUSTER_ABI_RESULT_SWIFT_NATURAL 0x18u
// Adjacent pair starts are impossible. Two such bit patterns instead mark
// the component beginning a 32-byte-aligned source field.
#define BUSTER_ABI_RESULT_SWIFT_ALIGN32_AT_1 0x1bu
#define BUSTER_ABI_RESULT_SWIFT_ALIGN32_AT_2 0x1eu
#define BUSTER_ABI_RESULT_SWIFT_PAIR_OVERLAP 0x1fu
#define BUSTER_ABI_RESULT_SWIFT_HALF 0xf0u
#define BUSTER_ABI_RESULT_SWIFT_VECTOR 0x20u
#define BUSTER_ABI_RESULT_SWIFT_MIXED 0x30u
static const uint8_t abi_swift_integer_results[] = { BUSTER_ABI_RAX, BUSTER_ABI_RDX, BUSTER_ABI_RCX, BUSTER_ABI_R8 };

static inline bool abi_swift_direct_result(AbiReturn result)
{
    return result.kind == BUSTER_ABI_RESULT_REGISTERS && result.flags > BUSTER_ABI_RESULT_SWIFT_OVERLAP;
}

static inline uint32_t abi_swift_result_align32(AbiReturn result)
{
    return result.flags == BUSTER_ABI_RESULT_SWIFT_ALIGN32_AT_1 ? 1u : result.flags == BUSTER_ABI_RESULT_SWIFT_ALIGN32_AT_2 ? 2u : 0;
}

static inline uint32_t abi_swift_result_pairs(AbiReturn result)
{
    if (result.flags == BUSTER_ABI_RESULT_SWIFT_PAIR_OVERLAP)
    {
        // Four parts: an integer pair and an overlapping GP/SSE pair.
        return (result.registers[0] & 0xe0u) == BUSTER_ABI_REGISTER_VECTOR || (result.registers[1] & 0xe0u) == BUSTER_ABI_REGISTER_VECTOR ? 4u : 1u;
    }
    return result.flags >= BUSTER_ABI_RESULT_SWIFT_NATURAL && result.flags < BUSTER_ABI_RESULT_SWIFT_VECTOR && abi_swift_result_align32(result) == 0 ? result.flags & 7u : 0;
}

static inline uint32_t abi_swift_result_overlaps(AbiReturn result)
{
    return result.flags == BUSTER_ABI_RESULT_SWIFT_PAIR_OVERLAP ? (abi_swift_result_pairs(result) == 1 ? 4u : 1u) :
           result.flags < BUSTER_ABI_RESULT_SWIFT_NATURAL ? result.flags & 7u : 0;
}

static inline uint16_t abi_swift_result_offset(AbiReturn result, uint32_t k)
{
    if (result.flags < BUSTER_ABI_RESULT_SWIFT_VECTOR)
    {
        uint32_t general = 0;
        uint32_t floating = 0;
        for (uint32_t j = 0; j < BUSTER_ABI_RESULT_PARTS; j += 1)
        {
            general |= (uint32_t)(result.registers[j] < BUSTER_ABI_REGISTER_VECTOR) << j;
            floating |= (uint32_t)((result.registers[j] & 0xe0u) == BUSTER_ABI_REGISTER_VECTOR) << j;
        }
        return abi_swift_natural_offset(result.part_bytes, abi_swift_result_pairs(result), general, floating, abi_swift_result_overlaps(result), abi_swift_result_align32(result), k);
    }
    return result.flags >= BUSTER_ABI_RESULT_SWIFT_HALF ? abi_swift_offset(result.part_bytes, k, 0) / 2 :
           result.flags < BUSTER_ABI_RESULT_SWIFT_MIXED ? 2 * abi_swift_offset(result.part_bytes, k, 0) :
           abi_swift_offset(result.part_bytes, k, (result.flags - BUSTER_ABI_RESULT_SWIFT_MIXED) >> 4);
}

static inline bool abi_x87_register(uint8_t reg)
{
    return reg == BUSTER_ABI_REGISTER_X87 || reg == (BUSTER_ABI_REGISTER_X87 | 1);
}

static inline uint32_t abi_swift_x87_results(AbiReturn result)
{
    uint32_t count = 0;
    for (uint32_t k = 0; abi_swift_direct_result(result) && k < BUSTER_ABI_RESULT_PARTS; k += 1)
    {
        count += abi_x87_register(result.registers[k]);
    }
    return count;
}

static inline uint16_t abi_x87_result_offset(AbiReturn result, uint32_t ordinal)
{
    for (uint32_t k = 0; abi_swift_direct_result(result) && k < BUSTER_ABI_RESULT_PARTS; k += 1)
    {
        if (result.registers[k] == (BUSTER_ABI_REGISTER_X87 | ordinal))
        {
            return abi_swift_result_offset(result, k);
        }
    }
    return (uint16_t)(16u * ordinal);
}

static inline uint8_t abi_swift_result_width(AbiReturn result, uint32_t k)
{
    return result.flags < BUSTER_ABI_RESULT_SWIFT_VECTOR ? abi_swift_natural_width(result.part_bytes, result.registers[k] < BUSTER_ABI_REGISTER_VECTOR ? 1u << k : 0, k) :
           abi_x87_register(result.registers[k]) ? 16u : result.flags >= BUSTER_ABI_RESULT_SWIFT_HALF ? abi_swift_half_width(result.part_bytes, result.flags & 15u, k) :
           abi_swift_width(result.flags, k) * (result.flags < BUSTER_ABI_RESULT_SWIFT_MIXED ? 2u : 1u);
}

static inline uint32_t abi_swift_result_components(AbiReturn result)
{
    const bool natural = result.flags < BUSTER_ABI_RESULT_SWIFT_VECTOR;
    uint32_t count = 0;
    while (natural && count < BUSTER_ABI_RESULT_PARTS && result.registers[count] != BUSTER_ABI_REGISTER_NONE)
    {
        count += 1;
    }
    count = natural ? count : (uint32_t)__builtin_popcount(result.part_bytes);
    const uint32_t overlap = natural ? abi_swift_result_overlaps(result) : 0;
    const uint32_t align32 = abi_swift_result_align32(result);
    const uint32_t pairs = abi_swift_result_pairs(result);
    bool valid = abi_swift_direct_result(result) && count > align32 && count <= BUSTER_ABI_RESULT_PARTS &&
                 (natural ? (result.part_bytes >> (2 * count)) == 0 && ((pairs | (pairs << 1) | (overlap << 1)) >> count) == 0 && (pairs & (pairs << 1)) == 0 :
                  abi_swift_widths_valid(result.part_bytes, result.flags & 15u, count, result.flags >= BUSTER_ABI_RESULT_SWIFT_HALF) &&
                  (result.flags >= BUSTER_ABI_RESULT_SWIFT_HALF || result.flags < BUSTER_ABI_RESULT_SWIFT_MIXED + 16 || (result.part_bytes & 0xf0u) != 0));
    uint32_t general = 0;
    uint32_t vector = 0;
    uint32_t extended = 0;
    uint32_t end = 0;
    for (uint32_t k = 0; valid && k < BUSTER_ABI_RESULT_PARTS; k += 1)
    {
        const uint8_t reg = result.registers[k];
        if (k >= count)
        {
            valid = reg == BUSTER_ABI_REGISTER_NONE;
            continue;
        }
        const bool x87 = abi_x87_register(reg);
        const bool floating = (reg & 0xe0u) == BUSTER_ABI_REGISTER_VECTOR;
        const uint8_t bytes = abi_swift_result_width(result, k);
        const uint32_t offset = abi_swift_result_offset(result, k);
        valid = reg == (x87 ? (BUSTER_ABI_REGISTER_X87 | extended++) : floating ? BUSTER_ABI_REGISTER_VECTOR + vector++ : abi_swift_integer_results[general++]) &&
                ((((overlap << 1) & (1u << k)) != 0) == (offset < end)) && offset % bytes == 0 && (bytes != 16 || floating || x87) && (!x87 || result.flags < BUSTER_ABI_RESULT_SWIFT_HALF);
        if (((overlap << 1) & (1u << k)) != 0)
        {
            const uint8_t previous = result.registers[k - 1];
            valid = valid && !x87 && !abi_x87_register(previous) && (floating ? bytes == 2 && previous < BUSTER_ABI_REGISTER_VECTOR :
                                    (previous & 0xe0u) == BUSTER_ABI_REGISTER_VECTOR) && offset + bytes >= end;
        }
        valid = valid && (!x87 || bytes == 16) && (((pairs | (pairs << 1)) & (1u << k)) == 0 || (!x87 && !floating && bytes == 8));
        end = offset + bytes;
    }
    return valid ? count : 0;
}

static inline uint32_t abi_swift_result_extent(AbiReturn result)
{
    const uint32_t count = abi_swift_result_components(result);
    return count == 0 ? 0 : abi_swift_result_offset(result, count - 1) + abi_swift_result_width(result, count - 1);
}

// A Swift indirect result uses a dedicated pointer in rax independently of ordinary arguments.
#define BUSTER_ABI_RESULT_SWIFT_INDIRECT 0x10u
static inline __attribute__((unused)) uint8_t abi_hidden_register(AbiReturn result)
{
    return result.kind == BUSTER_ABI_RESULT_MEMORY && (result.flags & BUSTER_ABI_RESULT_SWIFT_INDIRECT) != 0 ? BUSTER_ABI_RAX : BUSTER_ABI_RDI;
}

// Swift asynchronous calls pad the argument area so its size plus the return address is a multiple of 16 bytes.
static inline __attribute__((unused)) uint64_t abi_swift_callee_pop_slots(uint64_t stack_bytes)
{
    return (stack_bytes + BUSTER_ABI_SLOT_BYTES - 1) / BUSTER_ABI_SLOT_BYTES | 1;
}

// An argument: IGNORE (nothing passed), REGISTERS (registers[0] holds its first part and registers[1] its second, or
// NONE: eightbytes, or a vector register for a VECTOR, two general ones for a PAIR), STACK (the whole value at
// stack_offset from rsp at the call) or SPLIT (a part LLVM couldn't give a register, where clang's count runs ahead of
// LLVM's registers: the register of the part that has one, NONE for the one in the 8-byte slot at stack_offset).
// flags: SIGN or ZERO (the caller extends the value to 32 bits), HIGH (the parts are the value's high eightbyte alone:
// its low one is padding) and LOW (the part is the low eightbyte alone of a value larger than 8 bytes, whose high one is
// NO_CLASS, in the 8-byte slot of a STACK location: an eightbyte at a time where clang's count has a general register
// that LLVM hasn't, rather than a copy of the whole value, which takes a slot of its size), and PAYLOAD (a STACK
// location of a VECTOR value that LLVM puts on the stack as its vector, of a record whose C size runs past its payload,
// abi_vector_payload_bytes: the slot, its vector register's width and aligned to it, holds the payload alone, the C
// type's bytes past it lost as they are in the register, #2113), and FIRST (the parts, or a STACK location's slots, are
// those of the value's first 16 bytes alone, as a value of 16 bytes would have them: a transparent union of a slot of its
// own past 16 bytes, its member's eightbytes, pair or 16-byte vector, AbiTable.transparent, #1844; the union's bytes
// past them are padding). PREFIX tags an exact prefix instead: bit 7 is set and bits 0--6 hold its byte count, with
// no other flags. A transparent union's single scalar or vector value may carry fewer bytes than its object, including
// a vector payload of 24, 40, 48 or 56 bytes. Its stack slot is that value's, rounded to the vector register's width
// above 8 bytes. The tagged form keeps every location eight bytes; abi_location_flags and abi_location_size decode it.
#define BUSTER_ABI_LOCATION_IGNORE 0
#define BUSTER_ABI_LOCATION_REGISTERS 1
#define BUSTER_ABI_LOCATION_STACK 2
#define BUSTER_ABI_LOCATION_SPLIT 3
// Two stack parts, one packed. registers[0] gives their byte separation instead of a register; LOW or HIGH says
// which part uses four bytes. Their offsets in the C value are zero and eight, independent of the stack layout.
#define BUSTER_ABI_LOCATION_STACK_PARTS 4
#define BUSTER_ABI_LOCATION_SWIFT_MIXED 5
#define BUSTER_ABI_LOCATION_SWIFT_VECTOR (BUSTER_ABI_LOCATION_SWIFT_MIXED + BUSTER_ABI_SWIFT_MAX_UPPER_SHIFT + 1)
#define BUSTER_ABI_LOCATION_SWIFT_HALF (BUSTER_ABI_LOCATION_SWIFT_VECTOR + 1)
// An aligned 128-bit integer binds two consecutive components. Their start mask
// is 1, 2, 4 or 5. Scalar-unit kinds also carry the second region's offset.
#define BUSTER_ABI_LOCATION_SWIFT_PAIR_BASE BUSTER_ABI_LOCATION_SWIFT_HALF
#define BUSTER_ABI_SWIFT_PAIR_MASK_MAX 5u
#define BUSTER_ABI_LOCATION_SWIFT_SCALAR_PAIRS (BUSTER_ABI_LOCATION_SWIFT_PAIR_BASE + BUSTER_ABI_SWIFT_PAIR_MASK_MAX + 1u)
// x87 components always use 16-byte stack slots. The low nibble marks them
// and the next two bits identify the optional integer pair at component 0, 1 or 2.
#define BUSTER_ABI_LOCATION_SWIFT_X87 (BUSTER_ABI_LOCATION_SWIFT_SCALAR_PAIRS + (BUSTER_ABI_SWIFT_MAX_UPPER_SHIFT + 1u) * BUSTER_ABI_SWIFT_PAIR_MASK_MAX)
#define BUSTER_ABI_LOCATION_SWIFT_X87_VECTOR (BUSTER_ABI_LOCATION_SWIFT_X87 + 64u)
#define BUSTER_ABI_SWIFT_MAX_PARTS 4
#define BUSTER_ABI_LOCATION_SWIFT_NATURAL (BUSTER_ABI_LOCATION_SWIFT_X87_VECTOR + 64u)
#define BUSTER_ABI_LOCATION_SWIFT_OVERLAP (BUSTER_ABI_LOCATION_SWIFT_NATURAL + BUSTER_ABI_SWIFT_MAX_PARTS)
#define BUSTER_ABI_LOCATION_SWIFT_ALIGN32 (BUSTER_ABI_LOCATION_SWIFT_OVERLAP + 11u)
#define BUSTER_ABI_LOCATION_SWIFT_LAST (BUSTER_ABI_LOCATION_SWIFT_ALIGN32 + 4u)
_Static_assert(BUSTER_ABI_LOCATION_SWIFT_LAST <= UINT8_MAX, "Swift location kinds fit in one byte");
#define BUSTER_ABI_FLAG_SIGN 0x01
#define BUSTER_ABI_FLAG_ZERO 0x02
// The two scalar extension flags are mutually exclusive. Together on an aggregate they mark two
// four-byte Swift components, independently passed in registers or eight-byte stack slots.
#define BUSTER_ABI_FLAG_SWIFT_PAIR (BUSTER_ABI_FLAG_SIGN | BUSTER_ABI_FLAG_ZERO)
#define BUSTER_ABI_FLAG_HIGH 0x04
#define BUSTER_ABI_FLAG_DEMOTED 0x08
// The same bit in an AbiLocation marks a four-byte intel_ocl_bicc stack slot.
#define BUSTER_ABI_FLAG_PACKED_I32 0x08
#define BUSTER_ABI_FLAG_LOW 0x10
#define BUSTER_ABI_FLAG_PAYLOAD 0x20
#define BUSTER_ABI_FLAG_FIRST 0x40
#define BUSTER_ABI_FLAG_PREFIX 0x80
#define BUSTER_ABI_PREFIX_BYTES 0x7f

typedef struct AbiLocation AbiLocation;
struct AbiLocation
{
    uint32_t stack_offset;
    uint8_t registers[2];
    uint8_t kind;
    uint8_t flags;
};
_Static_assert(sizeof(AbiLocation) == 8, "a location is 8 bytes");

// A Swift record keeps its first general and floating register indices in registers[0].
// In a lane layout registers[1] marks floating components and their widths,
// and flags marks component starts. A natural layout puts its four width
// codes in flags. The register byte marks SSE, integer pairs and byte fields,
// while the kind encodes the count and any overlap or 32-byte alignment.
static inline bool abi_swift_direct_location(AbiLocation location)
{
    return location.kind >= BUSTER_ABI_LOCATION_SWIFT_MIXED &&
           location.kind <= BUSTER_ABI_LOCATION_SWIFT_LAST;
}

static inline uint32_t abi_swift_part_count(AbiLocation location)
{
    if (location.kind >= BUSTER_ABI_LOCATION_SWIFT_ALIGN32)
    {
        const uint32_t tag = location.kind - BUSTER_ABI_LOCATION_SWIFT_ALIGN32;
        return tag < 3 ? tag + 2 : tag;
    }
    if (location.kind >= BUSTER_ABI_LOCATION_SWIFT_OVERLAP)
    {
        const uint32_t tag = location.kind - BUSTER_ABI_LOCATION_SWIFT_OVERLAP;
        return tag == 0 ? 2 : tag < 4 ? 3 : 4;
    }
    return location.kind >= BUSTER_ABI_LOCATION_SWIFT_NATURAL ? location.kind - BUSTER_ABI_LOCATION_SWIFT_NATURAL + 1u : (uint32_t)__builtin_popcount(location.flags);
}

static inline uint32_t abi_swift_overlaps(AbiLocation location)
{
    const uint32_t tag = (uint32_t)location.kind - BUSTER_ABI_LOCATION_SWIFT_OVERLAP;
    return location.kind < BUSTER_ABI_LOCATION_SWIFT_OVERLAP || location.kind >= BUSTER_ABI_LOCATION_SWIFT_ALIGN32 ? 0 : tag == 0 ? 1 : tag < 4 ? tag : tag - 3;
}

static inline uint32_t abi_swift_location_align32(AbiLocation location)
{
    return location.kind < BUSTER_ABI_LOCATION_SWIFT_ALIGN32 ? 0 : location.kind < BUSTER_ABI_LOCATION_SWIFT_ALIGN32 + 3u ? 1u : 2u;
}

static inline uint8_t abi_swift_location_kind(AbiSwiftLayout layout)
{
    if (layout.align32 != 0)
    {
        return (uint8_t)(BUSTER_ABI_LOCATION_SWIFT_ALIGN32 + layout.count - (layout.align32 == 1 ? 2u : 0u));
    }
    if (layout.overlap != 0)
    {
        const uint32_t base = layout.count == 2 ? BUSTER_ABI_LOCATION_SWIFT_OVERLAP - 1u : layout.count == 3 ? BUSTER_ABI_LOCATION_SWIFT_OVERLAP : BUSTER_ABI_LOCATION_SWIFT_OVERLAP + 3u;
        return (uint8_t)(base + layout.overlap);
    }
    if (layout.unit_bytes == 0)
    {
        return (uint8_t)(BUSTER_ABI_LOCATION_SWIFT_NATURAL + layout.count - 1u);
    }
    if (layout.extended != 0)
    {
        const uint32_t pair = layout.integer_pairs == 4 ? 3u : layout.integer_pairs;
        const uint32_t base = layout.unit_bytes == 8 ? BUSTER_ABI_LOCATION_SWIFT_X87_VECTOR : BUSTER_ABI_LOCATION_SWIFT_X87;
        return (uint8_t)(base + 16 * pair + layout.extended);
    }
    if (layout.integer_pairs != 0)
    {
        return layout.unit_bytes == 8 ? (uint8_t)(BUSTER_ABI_LOCATION_SWIFT_PAIR_BASE + layout.integer_pairs) :
               (uint8_t)(BUSTER_ABI_LOCATION_SWIFT_SCALAR_PAIRS + layout.upper_shift * BUSTER_ABI_SWIFT_PAIR_MASK_MAX + layout.integer_pairs - 1u);
    }
    return layout.unit_bytes == 2 ? BUSTER_ABI_LOCATION_SWIFT_HALF : layout.unit_bytes == 8 ? BUSTER_ABI_LOCATION_SWIFT_VECTOR :
           (uint8_t)(BUSTER_ABI_LOCATION_SWIFT_MIXED + layout.upper_shift);
}

// A three in the width field denotes a full vector, an x87 field, or a
// one-byte GP component. Only the last uses the high class bit. On an
// eight-byte GP component the same bit marks the start of an integer pair.
static inline uint32_t abi_swift_natural_widest(AbiLocation location)
{
    uint32_t mask = 0;
    for (uint32_t j = 0; j < BUSTER_ABI_SWIFT_MAX_PARTS; j += 1)
    {
        mask |= (uint32_t)(((location.flags >> (2 * j)) & 3u) == 3) << j;
    }
    return mask;
}

static inline uint32_t abi_swift_x87_arguments(AbiLocation location)
{
    if (location.kind >= BUSTER_ABI_LOCATION_SWIFT_NATURAL)
    {
        return abi_swift_natural_widest(location) & ~(location.registers[1] | (location.registers[1] >> 4));
    }
    return location.kind >= BUSTER_ABI_LOCATION_SWIFT_X87 ? (location.kind - BUSTER_ABI_LOCATION_SWIFT_X87) & 15u : 0;
}

static inline uint32_t abi_swift_integer_pairs(AbiLocation location)
{
    if (location.kind >= BUSTER_ABI_LOCATION_SWIFT_NATURAL)
    {
        return (location.registers[1] >> 4) & ~abi_swift_natural_widest(location);
    }
    if (location.kind >= BUSTER_ABI_LOCATION_SWIFT_X87)
    {
        const uint32_t pair = ((location.kind - BUSTER_ABI_LOCATION_SWIFT_X87) >> 4) & 3u;
        return pair == 3 ? 4u : pair;
    }
    return location.kind >= BUSTER_ABI_LOCATION_SWIFT_SCALAR_PAIRS ? (location.kind - BUSTER_ABI_LOCATION_SWIFT_SCALAR_PAIRS) % BUSTER_ABI_SWIFT_PAIR_MASK_MAX + 1u :
           location.kind > BUSTER_ABI_LOCATION_SWIFT_PAIR_BASE ? (uint32_t)location.kind - BUSTER_ABI_LOCATION_SWIFT_PAIR_BASE : 0;
}

static inline bool abi_swift_eightbyte_units(AbiLocation location)
{
    return location.kind == BUSTER_ABI_LOCATION_SWIFT_VECTOR || location.kind >= BUSTER_ABI_LOCATION_SWIFT_X87_VECTOR ||
           (location.kind > BUSTER_ABI_LOCATION_SWIFT_PAIR_BASE && location.kind < BUSTER_ABI_LOCATION_SWIFT_SCALAR_PAIRS);
}

static inline uint32_t abi_swift_location_upper_shift(AbiLocation location)
{
    return location.kind >= BUSTER_ABI_LOCATION_SWIFT_X87 ? 0 : location.kind >= BUSTER_ABI_LOCATION_SWIFT_SCALAR_PAIRS ? (location.kind - BUSTER_ABI_LOCATION_SWIFT_SCALAR_PAIRS) / BUSTER_ABI_SWIFT_PAIR_MASK_MAX :
           location.kind < BUSTER_ABI_LOCATION_SWIFT_VECTOR ? (uint32_t)location.kind - BUSTER_ABI_LOCATION_SWIFT_MIXED : 0;
}

static inline uint8_t abi_swift_part_bytes(AbiLocation location, uint32_t k)
{
    return location.kind >= BUSTER_ABI_LOCATION_SWIFT_NATURAL ? abi_swift_natural_width(location.flags, location.registers[1] >> 4, k) :
           (abi_swift_x87_arguments(location) & (1u << k)) != 0 ? 16u : location.kind == BUSTER_ABI_LOCATION_SWIFT_HALF ? abi_swift_half_width(location.flags, location.registers[1] >> 4, k) :
           abi_swift_width(location.registers[1] >> 4, k) * (abi_swift_eightbyte_units(location) ? 2u : 1u);
}

static inline uint16_t abi_swift_part_offset(AbiLocation location, uint32_t k)
{
    return location.kind >= BUSTER_ABI_LOCATION_SWIFT_NATURAL ? abi_swift_natural_offset(location.flags, abi_swift_integer_pairs(location), location.registers[1] >> 4, location.registers[1] & 15u, abi_swift_overlaps(location), abi_swift_location_align32(location), k) :
           location.kind == BUSTER_ABI_LOCATION_SWIFT_HALF ? abi_swift_offset(location.flags, k, 0) / 2 :
           abi_swift_eightbyte_units(location) ? 2 * abi_swift_offset(location.flags, k, 0) :
           abi_swift_offset(location.flags, k, abi_swift_location_upper_shift(location));
}

static inline uint8_t abi_swift_component_register(AbiLocation location, uint32_t k)
{
    const uint32_t extended = abi_swift_x87_arguments(location);
    if ((extended & (1u << k)) != 0)
    {
        return BUSTER_ABI_REGISTER_NONE;
    }
    const uint32_t floats = location.registers[1] & 15u;
    const bool vector = (floats & (1u << k)) != 0;
    const uint32_t previous = (uint32_t)__builtin_popcount(floats & ((1u << k) - 1u));
    const uint32_t pairs = abi_swift_integer_pairs(location);
    if (!vector && pairs != 0)
    {
        uint32_t gp = location.registers[0] & 15u;
        for (uint32_t j = 0; j <= k; j += 1)
        {
            if ((pairs & (1u << j)) != 0)
            {
                const bool fits = gp + 2 <= BUSTER_ABI_INTEGER_ARGUMENTS;
                if (k <= j + 1)
                {
                    return fits ? abi_integer_arguments[gp + k - j] : BUSTER_ABI_REGISTER_NONE;
                }
                gp += fits ? 2u : 0u;
                j += 1;
            }
            else if (((floats | extended) & (1u << j)) == 0)
            {
                if (j == k)
                {
                    return gp < BUSTER_ABI_INTEGER_ARGUMENTS ? abi_integer_arguments[gp] : BUSTER_ABI_REGISTER_NONE;
                }
                gp += 1;
            }
        }
        return BUSTER_ABI_REGISTER_NONE;
    }
    const uint32_t used = vector ? (location.registers[0] >> 4) + previous : (location.registers[0] & 15u) + k - previous - (uint32_t)__builtin_popcount(extended & ((1u << k) - 1u));
    return used >= (vector ? BUSTER_ABI_VECTOR_ARGUMENTS : BUSTER_ABI_INTEGER_ARGUMENTS) ? BUSTER_ABI_REGISTER_NONE :
           vector ? (uint8_t)(BUSTER_ABI_REGISTER_VECTOR + used) : abi_integer_arguments[used];
}

static inline uint32_t abi_swift_spills_before(AbiLocation location, uint32_t k)
{
    uint32_t spilled = 0;
    for (uint32_t j = 0; j < k; j += 1)
    {
        spilled += abi_swift_component_register(location, j) == BUSTER_ABI_REGISTER_NONE;
    }
    return spilled;
}

// Stack offset for component k when spilled, or the end of the area when k is the count.
static inline uint64_t abi_swift_stack_position(AbiLocation location, uint32_t k)
{
    if (!abi_swift_eightbyte_units(location) && abi_swift_integer_pairs(location) == 0 && abi_swift_x87_arguments(location) == 0)
    {
        return (uint64_t)location.stack_offset + abi_swift_spills_before(location, k) * BUSTER_ABI_SLOT_BYTES;
    }
    uint64_t cursor = location.stack_offset;
    const uint32_t count = abi_swift_part_count(location);
    for (uint32_t j = 0; j < count && j <= k; j += 1)
    {
        if (abi_swift_component_register(location, j) == BUSTER_ABI_REGISTER_NONE)
        {
            const uint32_t width = abi_swift_part_bytes(location, j);
            const uint32_t bytes = width < BUSTER_ABI_SLOT_BYTES ? BUSTER_ABI_SLOT_BYTES : width;
            const uint32_t alignment = (abi_swift_integer_pairs(location) & (1u << j)) != 0 ? 16u : bytes;
            cursor = (cursor + alignment - 1) & ~(uint64_t)(alignment - 1);
            cursor += j < k ? bytes : 0;
        }
    }
    return cursor;
}

static inline uint32_t abi_swift_registered(AbiLocation location)
{
    const uint32_t count = abi_swift_part_count(location);
    return count - abi_swift_spills_before(location, count);
}

static inline bool abi_swift_components_valid(AbiLocation location, uint64_t size)
{
    if (!abi_swift_direct_location(location))
    {
        return false;
    }
    const bool natural = location.kind >= BUSTER_ABI_LOCATION_SWIFT_NATURAL;
    const uint32_t first = location.registers[0];
    const uint32_t count = abi_swift_part_count(location);
    const uint32_t mask = (1u << count) - 1u;
    uint32_t end = 0;
    bool valid = (abi_swift_location_upper_shift(location) == 0 || (location.flags & 0xf0u) != 0) && count != 0 && count <= BUSTER_ABI_SWIFT_MAX_PARTS && (first & 15u) <= BUSTER_ABI_INTEGER_ARGUMENTS && (first >> 4) <= BUSTER_ABI_VECTOR_ARGUMENTS &&
                 (location.registers[1] & 15u & ~mask) == 0 && (natural ? (location.flags >> (2 * count)) == 0 : abi_swift_widths_valid(location.flags, location.registers[1] >> 4, count, location.kind == BUSTER_ABI_LOCATION_SWIFT_HALF));
    const uint32_t pairs = abi_swift_integer_pairs(location);
    const uint32_t extended = abi_swift_x87_arguments(location);
    valid = valid && (!natural || (((location.registers[1] >> 4) & (~mask | location.registers[1])) & 15u) == 0) && (natural || location.kind < BUSTER_ABI_LOCATION_SWIFT_X87 || extended != 0) && (extended & (~mask | (location.registers[1] & 15u))) == 0;
    const uint32_t paired_parts = pairs | (pairs << 1);
    valid = valid && (pairs & (pairs << 1)) == 0 && (paired_parts & (~mask | (location.registers[1] & 15u) | extended)) == 0;
    for (uint32_t k = 0; valid && k < count; k += 1)
    {
        const uint32_t offset = abi_swift_part_offset(location, k);
        const uint8_t width = abi_swift_part_bytes(location, k);
        const uint32_t bit = 1u << k;
        const bool overlapping = ((abi_swift_overlaps(location) << 1) & bit) != 0;
        valid = (overlapping == (offset < end)) && offset % width == 0 && (width != 16 || ((location.registers[1] | extended) & (1u << k)) != 0);
        if (overlapping)
        {
            const bool floating = (location.registers[1] & bit) != 0;
            valid = valid && ((extended | paired_parts) & (bit | (bit >> 1))) == 0 && (floating ? width == 2 && (location.registers[1] & (bit >> 1)) == 0 :
                            (location.registers[1] & (bit >> 1)) != 0) && offset + width >= end;
        }
        if ((pairs & (1u << k)) != 0)
        {
            valid = valid && width == 8 && abi_swift_part_bytes(location, k + 1) == 8 && offset % 16 == 0 && abi_swift_part_offset(location, k + 1) == offset + 8;
        }
        end = offset + width;
    }
    return valid && end <= size && location.stack_offset % BUSTER_ABI_SLOT_BYTES == 0;
}

// A call's (or a function entry's) totals and result: the size of its argument area, whose start
// is rsp at the call, aligned to 2^stack_alignment_log2 (16, or more for an argument aligned more); the general and the
// vector registers its arguments use (the hidden pointer's among the former; al is vector_registers in a variadic call,
// and va_start's gp_offset and fp_offset start at 8 times the first and 48 plus 16 times the second).
// OpenCL's register form of byval and variadic signatures with packed integers cannot be consumed by the ordinary C ABI machinery.
#define BUSTER_ABI_OCL_BYVAL_REGISTER 0x01u
#define BUSTER_ABI_OCL_VARIADIC_I32 0x02u

typedef struct AbiCall AbiCall;
struct AbiCall
{
    uint32_t stack_bytes;
    uint8_t stack_alignment_log2;
    uint8_t integer_registers;
    uint8_t vector_registers;
    uint8_t flags;
    AbiReturn result;
};
_Static_assert(sizeof(AbiCall) == 16, "a call is 16 bytes");

// Calls, as columns: call c returns results[c] (BUSTER_TYPE_VOID for none) and takes counts[c] arguments, the first
// named[c] of them named (the rest are a variadic call's, after the default argument promotions); variadic[c] says
// whether the callee's type has "...", which LLVM's assignment depends on even where the call passes nothing past the
// named arguments (a call with unnamed ones must say variadic). Its arguments' types follow those of call c - 1 in
// `arguments`, which holds the sum of the counts. A function's entry is the call of its own type. The variadic column
// also carries the optional intel_ocl_bicc argument rules; a plain variadic flag remains 0 or 1.
#define BUSTER_ABI_SIGNATURE_VARIADIC 0x01u
#define BUSTER_ABI_SIGNATURE_INTEL_OCL 0x02u
typedef struct AbiSignatures AbiSignatures;
struct AbiSignatures
{
    const TypeId* results;
    const uint32_t* counts;
    const uint32_t* named;
    const uint8_t* variadic;
    uint32_t count;
    const TypeId* arguments;
};

// va_arg's plan for a type (the psABI's 3.5.7 and clang's EmitVAArg), its kind a location's: IGNORE (nothing to read:
// va_list stays as it is), STACK (from overflow_arg_area alone) or REGISTERS (from the save area if gp_offset <= 48 - 8
// * integer_registers and fp_offset <= 176 - 16 * vector_registers, else from overflow_arg_area). sources[i] says where
// eightbyte i comes from in the save area: BUSTER_ABI_VA_GENERAL (gp_offset's slots, 8 bytes each),
// BUSTER_ABI_VA_VECTOR (fp_offset's, 16 bytes each, of which a VECTOR takes one for both eightbytes) or none; flags'
// HIGH: the value's low eightbyte is padding, and the register holds its high one. From overflow_arg_area: aligned to
// 2^overflow_alignment_log2 (8, or the type's if larger), stack_bytes read, and advanced past them.
#define BUSTER_ABI_VA_NONE 0
#define BUSTER_ABI_VA_GENERAL 1
#define BUSTER_ABI_VA_VECTOR 2

typedef struct AbiVaArg AbiVaArg;
struct AbiVaArg
{
    uint8_t kind;
    uint8_t integer_registers;
    uint8_t vector_registers;
    uint8_t sources[2];
    uint8_t flags;
    uint8_t overflow_alignment_log2;
    uint32_t stack_bytes;
};

// The table: per type index (the type table's), its row, how it passes, its stack bytes (its size, or clang's LLVM
// type's where that is LARGER, rounded up to 8; UINT32_MAX past 4 GB, which no argument may be), its canonical alignment
// (ALIGNED looked through, as clang's canonical types have no typedefs, and arrays' elements too) and its result. merge
// is clang's merge, indexed by accumulated << 3 | field. vector_bytes is the widest vector register the generated code
// may use (16, 32 or 64: no AVX, AVX, AVX-512F), which decides how 32- and 64-byte vectors pass. larger counts the
// LARGER types classified: while there are none, no record holds one. rare counts those and the vectors LLVM breaks up
// that are UNSUPPORTED (abi_vector_llvm): while there are none, abi_finish looks at no record's or array's members.
typedef struct AbiTable AbiTable;
// AbiTable.storage: clang's LLVM type of each type, as far as passing needs it (abi_storage): the log2 of its alignment
// in LLVM's layout, whether its storage at offset 0 is an i128 (which makes a record's two INTEGER eightbytes one value
// that LLVM never splits), EMPTY: a record clang's layout counts empty (isEmptyRecordForLayout: each member a
// zero-width bit-field or of such a record's type), which doesn't end a struct's bit-fields' room (abi_unit_limit),
// and INEXACT: its alignment may not be LLVM's, for a record larger than 16 bytes, which keeps none (abi_wide_alignment
// works out its LLVM type's where an array of no elements of it needs it, see abi_storage), a record with a flexible
// array member and a size, which may be finished before its members (abi_dependencies_classified), and what holds one.
// Passing reads only the storage of types of 16 bytes or less, but an _Atomic of a type of no size takes its value's
// alignment as its size, and refuses an INEXACT one (abi_copy_bytes).
#define BUSTER_ABI_STORAGE_ALIGNMENT 0x0fu
#define BUSTER_ABI_STORAGE_I128 0x10u
#define BUSTER_ABI_STORAGE_EMPTY 0x20u
#define BUSTER_ABI_STORAGE_INEXACT 0x40u
// An indirect argument Clang can coerce to a 24- or 32-bit integer when all of its general registers are counted.
#define BUSTER_ABI_STORAGE_FALLBACK_I32 0x80u

// AbiTable.layout: the scalars of clang's LLVM type of each type in its first 16 bytes, as GetSSETypeAtOffset and
// GetINTEGERTypeAtOffset find them (abi_layout): 4 bits for each even offset (bits 0 to 31: the kind of the scalar that
// starts there), and which of the 16 bytes hold data of the C type (bits 32 to 47, BitsContainNoUserData's). FP128 is a
// __float128's fp128, the one floating type of 16 bytes getFPTypeAtOffset finds (an x86_fp80 is X87's).
#define BUSTER_ABI_LEAF_NONE 0u
#define BUSTER_ABI_LEAF_I8 1u
#define BUSTER_ABI_LEAF_I16 2u
#define BUSTER_ABI_LEAF_I32 3u
#define BUSTER_ABI_LEAF_I64 4u
#define BUSTER_ABI_LEAF_HALF 5u
#define BUSTER_ABI_LEAF_BFLOAT 6u
#define BUSTER_ABI_LEAF_FLOAT 7u
#define BUSTER_ABI_LEAF_DOUBLE 8u
#define BUSTER_ABI_LEAF_OTHER 9u
#define BUSTER_ABI_LEAF_FP128 10u
#define BUSTER_ABI_LAYOUT_DATA_SHIFT 32

struct AbiTable
{
    uint8_t* rows;
    uint32_t* pass;
    uint32_t* stack_bytes;
    uint8_t* alignment_log2;
    uint8_t* storage;
    uint64_t* layout;
    AbiReturn* results;
    // Per type, a transparent union's first member's index where the union's stack slot is another's than the member's
    // (its own aligned or packed attribute), else 0 (#1844, abi_finish_transparent): clang classifies and passes the
    // argument as the member, but where it has no register for it, gives the union's bytes their own slot
    // (getIndirectResult), byval.
    uint32_t* transparent;
    uint32_t capacity;
    uint32_t vector_bytes;
    uint32_t larger;
    uint32_t rare;
    _Alignas(64) uint8_t merge[64];
};

// How many bytes abi_initialize pushes for a table of `types` types.
static __attribute__((unused)) uint64_t abi_capacity_bytes(uint32_t types);
// Pushes the columns from `arena` for every type `table` has room for and classifies the builtin types. Returns false,
// with the arena as it was, if it can't hold them or vector_bytes isn't 16, 32 or 64.
static __attribute__((unused)) bool abi_initialize(AbiTable* abi, Arena* arena, const TypeTable* table, uint32_t vector_bytes);
// The same for the table's first `types` types alone, from its count to its capacity: a table no type will be made in
// after it (a code generator's whose front end has finished) needs no columns for the room past its types, which
// abi_initialize would clear (#442: the checker's room is four times a unit's tokens). A caller may also reserve extra
// rows for ABI-only aliases, which it initializes and uses only in signatures; classification visits TypeTable's
// logical types alone. abi_classify_all leaves a type
// made after it unclassified; abi_classify, abi_classes and the rest must be given types below `types` alone.
static __attribute__((unused)) bool abi_initialize_types(AbiTable* abi, Arena* arena, const TypeTable* table, uint32_t vector_bytes, uint32_t types);
// Classifies every complete type the table has that isn't yet, a level at a time (each level's types depend only on
// types classified before it). Returns how many types it classified. It needs no scratch memory: with too little, a
// deep table takes a scan per level.
static __attribute__((unused)) uint32_t abi_classify_all(AbiTable* abi, const TypeTable* table);
// Classifies `count` types, every one of whose members, elements or bases is classified: records and arrays folded four
// at a time, one per 128-bit lane, with no memory but the stack. A type classified already is classified again, to the
// same result.
static __attribute__((unused)) void abi_classify(AbiTable* abi, const TypeTable* table, const TypeId* types, uint32_t count);
// A classified type's classes, as a named argument, a result and a member see them, or as an unnamed (variadic) one.
static __attribute__((unused)) AbiClasses abi_classes(const AbiTable* abi, TypeId type, bool named);
// Each call's arguments' locations (`locations`, as `arguments` is indexed) and its totals and result (`calls`). Every
// argument's and result's type must be classified, and its pass bits not UNSUPPORTED, nor its stack bytes UINT32_MAX:
// the code generator refuses those first. The vector path takes 16 arguments at a time across calls, and gives the
// calls it can't decide exactly to its per-call kernel, which takes a call's arguments 16 at a time.
static __attribute__((unused)) void abi_assign(const AbiTable* abi, AbiSignatures signatures, AbiLocation* locations, AbiCall* calls);
// va_arg's plan for a classified type, after the default argument promotions.
static __attribute__((unused)) AbiVaArg abi_va_arg(const AbiTable* abi, const TypeTable* table, TypeId type);

// The bytes of a VECTOR value of `size` bytes that its vector register carries, its payload (#2113): a vector's all (16,
// 32 or 64); and of a record SSE, SSEUP of a size no vector register has, clang's GetByteVectorType's <size / 8 x
// double>: two doubles from 17 to 23 bytes, and past them its size rounded down to 8 (24, 32, 40, 48 or 56 bytes), the
// rest of the record lost. A result's part_bytes is its payload.
static __attribute__((unused)) uint32_t abi_vector_payload_bytes(uint64_t size)
{
    const uint64_t doubles = size & ~(uint64_t)(BUSTER_ABI_SLOT_BYTES - 1);
    return (uint32_t)(size <= BUSTER_ABI_REGISTER_BYTES ? size : doubles == BUSTER_ABI_REGISTER_BYTES ? BUSTER_ABI_REGISTER_BYTES : doubles);
}

// The width of the vector register that carries a payload of `payload` bytes: LLVM widens <N x double> to the next
// power of two, so 24 bytes take a YMM register and 40 to 56 a ZMM one, as 32 and 64 do (an XMM register's 16 for 16 or
// less).
static __attribute__((unused)) uint32_t abi_vector_register_bytes(uint32_t payload)
{
    return payload <= BUSTER_ABI_REGISTER_BYTES ? BUSTER_ABI_REGISTER_BYTES : payload <= 2 * BUSTER_ABI_REGISTER_BYTES ? 2 * BUSTER_ABI_REGISTER_BYTES : 4 * BUSTER_ABI_REGISTER_BYTES;
}

// A PREFIX location's low bits are its byte count, not independent flags. Its value occupies one register or one
// stack slot; eightbyte pairs and split values keep FIRST and the ordinary flags.
static __attribute__((unused)) uint8_t abi_location_flags(AbiLocation location)
{
    return abi_swift_direct_location(location) || (location.flags & BUSTER_ABI_FLAG_PREFIX) != 0 ? 0 : location.flags;
}

static __attribute__((unused)) uint32_t abi_location_size(AbiLocation location, uint32_t size)
{
    if (abi_swift_direct_location(location))
    {
        return size;
    }
    const uint32_t prefix = (location.flags & BUSTER_ABI_FLAG_PREFIX) != 0 ? location.flags & BUSTER_ABI_PREFIX_BYTES :
                            (location.flags & BUSTER_ABI_FLAG_FIRST) != 0 ? BUSTER_ABI_REGISTER_BYTES : size;
    return prefix < size ? prefix : size;
}

static __attribute__((unused)) bool abi_location_prefix_valid(AbiLocation location, uint32_t size)
{
    if (abi_swift_direct_location(location))
    {
        return true;
    }
    const uint32_t bytes = location.flags & BUSTER_ABI_PREFIX_BYTES;
    return (location.flags & BUSTER_ABI_FLAG_PREFIX) == 0 ||
           (bytes != 0 && bytes <= 64 && bytes <= size && (bytes <= 8 || bytes % 8 == 0) && location.registers[1] == BUSTER_ABI_REGISTER_NONE &&
            (location.kind == BUSTER_ABI_LOCATION_STACK ? location.registers[0] == BUSTER_ABI_REGISTER_NONE :
             location.kind == BUSTER_ABI_LOCATION_REGISTERS && location.registers[0] != BUSTER_ABI_REGISTER_NONE &&
             (bytes <= 8 || (location.registers[0] & 0xe0) == BUSTER_ABI_REGISTER_VECTOR)));
}

// ---------------------------------------------------------------------------------------------------------------------
// Classes

// clang's merge (the psABI's 3.2.3 rule 4), with MEMORY absorbing on either side, as clang's loops stop at it: what
// tools/generate_builtin_abi.c bakes into the merge table (AbiTable.merge) that the fold's vpermb reads.
static __attribute__((unused)) uint8_t abi_merge_class(uint8_t accumulated, uint8_t field)
{
    uint8_t result = BUSTER_ABI_SSE;
    if (accumulated == BUSTER_ABI_MEMORY || field == BUSTER_ABI_MEMORY)
    {
        result = BUSTER_ABI_MEMORY;
    }
    else if (accumulated == field || field == BUSTER_ABI_NO_CLASS)
    {
        result = accumulated;
    }
    else if (accumulated == BUSTER_ABI_NO_CLASS)
    {
        result = field;
    }
    else if (accumulated == BUSTER_ABI_INTEGER || field == BUSTER_ABI_INTEGER)
    {
        result = BUSTER_ABI_INTEGER;
    }
    else if (field == BUSTER_ABI_X87 || field == BUSTER_ABI_X87UP || field == BUSTER_ABI_COMPLEX_X87 || accumulated == BUSTER_ABI_X87 ||
             accumulated == BUSTER_ABI_X87UP)
    {
        result = BUSTER_ABI_MEMORY;
    }
    return result;
}

// MEMORY in either half is MEMORY in both.
static AbiClasses abi_canonical(uint8_t low, uint8_t high)
{
    return low == BUSTER_ABI_MEMORY || high == BUSTER_ABI_MEMORY ? BUSTER_ABI_IN_MEMORY : BUSTER_ABI_CLASSES(low, high);
}

// ---------------------------------------------------------------------------------------------------------------------
// Simple types: everything but records and arrays, whose classes at an offset follow from what they are.

// FIXED: (low, high) at every offset the type can be at, as clang assigns both regardless of the offset (only offset 0
// is possible for these, which are 16 bytes or more, or MEMORY anywhere). CURRENT: `low` goes to the eightbyte the
// offset falls in, and to the high one too when the type crosses into it: when offset + span > 8 (span 1 for a scalar,
// which clang never splits; an element's size plus one for a complex type, whose imaginary part's start decides; the
// size for a vector, whose last byte does).
#define BUSTER_ABI_RULE_FIXED 0
#define BUSTER_ABI_RULE_CURRENT 1

typedef struct AbiSimple AbiSimple;
struct AbiSimple
{
    uint8_t rule;
    uint8_t low;
    uint8_t high;
    uint8_t span;
    uint64_t size;
};

static AbiSimple abi_simple_fixed(uint8_t low, uint8_t high, uint64_t size)
{
    const AbiSimple result = {
        .rule = BUSTER_ABI_RULE_FIXED,
        .low = low,
        .high = high,
        .span = 1,
        .size = size,
    };
    return result;
}

static AbiSimple abi_simple_current(uint8_t class, uint8_t span, uint64_t size)
{
    const AbiSimple result = {
        .rule = BUSTER_ABI_RULE_CURRENT,
        .low = class,
        .high = class,
        .span = span,
        .size = size,
    };
    return result;
}

// The index whose classes a type has: ALIGNED looked through (a typedef's alignment changes no class), qualifiers
// dropped.
static uint32_t abi_resolved_index(const TypeTable* table, TypeId type)
{
    uint32_t index = type >> BUSTER_TYPE_INDEX_SHIFT;
    while (table->types.kind[index] == BUSTER_TYPE_KIND_ALIGNED || table->types.kind[index] == BUSTER_TYPE_KIND_QUALIFIED)
    {
        index = table->types.base[index] >> BUSTER_TYPE_INDEX_SHIFT;
    }
    return index;
}

// A floating type's code: what decides its class.
static AbiSimple abi_simple_floating(uint8_t code, uint64_t size)
{
    AbiSimple result = abi_simple_fixed(BUSTER_ABI_MEMORY, BUSTER_ABI_MEMORY, size);
    if (code == BUSTER_TYPE_CODE_FLOAT || code == BUSTER_TYPE_CODE_DOUBLE || code == BUSTER_TYPE_CODE_FLOAT16 || code == BUSTER_TYPE_CODE_BF16)
    {
        result = abi_simple_current(BUSTER_ABI_SSE, 1, size);
    }
    else if (code == BUSTER_TYPE_CODE_FLOAT128)
    {
        result = abi_simple_fixed(BUSTER_ABI_SSE, BUSTER_ABI_SSEUP, size);
    }
    else if (code == BUSTER_TYPE_CODE_LONG_DOUBLE)
    {
        result = abi_simple_fixed(BUSTER_ABI_X87, BUSTER_ABI_X87UP, size);
    }
    return result;
}

// What a simple type is, by its kind; `type_index` is resolved (not ALIGNED), and an enum is its underlying integer
// type (complete enums only reach here). Records and arrays aren't simple.
static AbiSimple abi_simple(const AbiTable* abi, const TypeTable* table, uint32_t type_index)
{
    const bool enumeration = table->types.kind[type_index] == BUSTER_TYPE_KIND_ENUM;
    const uint32_t index = enumeration ? table->types.base[type_index] >> BUSTER_TYPE_INDEX_SHIFT : type_index;
    const uint8_t kind = table->types.kind[index];
    const uint8_t code = table->types.code[index];
    const uint64_t size = table->types.size[index];
    AbiSimple result = abi_simple_fixed(BUSTER_ABI_MEMORY, BUSTER_ABI_MEMORY, size);
    if (kind == BUSTER_TYPE_KIND_VOID)
    {
        result = abi_simple_fixed(BUSTER_ABI_NO_CLASS, BUSTER_ABI_NO_CLASS, size);
    }
    else if (kind == BUSTER_TYPE_KIND_INTEGER && (code == BUSTER_TYPE_CODE_INT128 || code == BUSTER_TYPE_CODE_UINT128))
    {
        result = abi_simple_fixed(BUSTER_ABI_INTEGER, BUSTER_ABI_INTEGER, size);
    }
    else if (kind == BUSTER_TYPE_KIND_INTEGER || kind == BUSTER_TYPE_KIND_POINTER)
    {
        result = abi_simple_current(BUSTER_ABI_INTEGER, 1, size);
    }
    else if (kind == BUSTER_TYPE_KIND_FLOATING)
    {
        result = abi_simple_floating(code, size);
    }
    else if (kind == BUSTER_TYPE_KIND_BIT_INT)
    {
        const uint64_t width = table->types.extent[index];
        if (width <= 64)
        {
            result = abi_simple_current(BUSTER_ABI_INTEGER, 1, size);
        }
        else if (width <= 128)
        {
            result = abi_simple_fixed(BUSTER_ABI_INTEGER, BUSTER_ABI_INTEGER, size);
        }
    }
    else if (kind == BUSTER_TYPE_KIND_COMPLEX)
    {
        const uint32_t element = table->types.base[index] >> BUSTER_TYPE_INDEX_SHIFT;
        const uint8_t element_kind = table->types.kind[element];
        const uint8_t element_code = table->types.code[element];
        const uint64_t element_size = table->types.size[element];
        const uint8_t span = (uint8_t)(element_size + 1);
        if (element_kind == BUSTER_TYPE_KIND_INTEGER || element_kind == BUSTER_TYPE_KIND_BIT_INT)
        {
            if (size <= 8)
            {
                result = abi_simple_current(BUSTER_ABI_INTEGER, span, size);
            }
            else if (size <= BUSTER_ABI_REGISTER_BYTES)
            {
                result = abi_simple_fixed(BUSTER_ABI_INTEGER, BUSTER_ABI_INTEGER, size);
            }
        }
        else if (element_code == BUSTER_TYPE_CODE_FLOAT || element_code == BUSTER_TYPE_CODE_FLOAT16 || element_code == BUSTER_TYPE_CODE_BF16)
        {
            result = abi_simple_current(BUSTER_ABI_SSE, span, size);
        }
        else if (element_code == BUSTER_TYPE_CODE_DOUBLE)
        {
            result = abi_simple_fixed(BUSTER_ABI_SSE, BUSTER_ABI_SSE, size);
        }
        else if (element_code == BUSTER_TYPE_CODE_LONG_DOUBLE)
        {
            result = abi_simple_fixed(BUSTER_ABI_COMPLEX_X87, BUSTER_ABI_COMPLEX_X87, size);
        }
    }
    else if (kind == BUSTER_TYPE_KIND_VECTOR || kind == BUSTER_TYPE_KIND_EXT_VECTOR)
    {
        const uint32_t element = table->types.base[index] >> BUSTER_TYPE_INDEX_SHIFT;
        const uint8_t element_code = table->types.code[element];
        const bool double_element = table->types.kind[element] == BUSTER_TYPE_KIND_FLOATING && element_code == BUSTER_TYPE_CODE_DOUBLE;
        const bool int128_element = table->types.kind[element] == BUSTER_TYPE_KIND_INTEGER &&
                                    (element_code == BUSTER_TYPE_CODE_INT128 || element_code == BUSTER_TYPE_CODE_UINT128);
        if (size <= 4)
        {
            // gcc passed these as integers once (clang keeps it; GCC 16 passes floating ones as SSE).
            result = abi_simple_current(BUSTER_ABI_INTEGER, (uint8_t)size, size);
        }
        else if (size == 8)
        {
            // <1 x double> in memory; everything else, <1 x long long> included (Linux), SSE.
            result = double_element ? abi_simple_fixed(BUSTER_ABI_MEMORY, BUSTER_ABI_MEMORY, size) : abi_simple_current(BUSTER_ABI_SSE, 8, size);
        }
        else if (size == BUSTER_ABI_REGISTER_BYTES || size <= abi->vector_bytes)
        {
            // Wider vectors of __int128 in memory, as GCC passes them (Linux).
            result = int128_element && size != BUSTER_ABI_REGISTER_BYTES ? abi_simple_fixed(BUSTER_ABI_MEMORY, BUSTER_ABI_MEMORY, size)
                                                                          : abi_simple_fixed(BUSTER_ABI_SSE, BUSTER_ABI_SSEUP, size);
        }
    }
    // ATOMIC, NULLPTR, __fp16 (a FLOATING code above), _BitInt past 128 bits: MEMORY.
    return result;
}

// A simple type's classes at the 16 offsets of an enclosing aggregate (MEMORY where it can't be: past offset 0, the
// aggregate would be larger than 16 bytes).
static __m128i abi_simple_row(AbiSimple simple)
{
    const __m128i lanes = _mm_setr_epi8(0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15);
    const uint64_t room = simple.size < BUSTER_ABI_ROW_BYTES ? BUSTER_ABI_ROW_BYTES - simple.size : 0;
    // The offsets the type can be at: 0, and those that leave the aggregate at most 16 bytes.
    const __mmask16 possible = _mm_cmple_epu8_mask(lanes, _mm_set1_epi8((char)room)) | 1;
    __m128i classes = _mm_set1_epi8((char)abi_canonical(simple.low, simple.high));
    if (simple.rule == BUSTER_ABI_RULE_CURRENT)
    {
        const __mmask16 low_half = _mm_cmplt_epu8_mask(lanes, _mm_set1_epi8(8));
        const __mmask16 crossing = _mm_cmpgt_epu8_mask(_mm_add_epi8(lanes, _mm_set1_epi8((char)simple.span)), _mm_set1_epi8(8));
        const __m128i low_only = _mm_set1_epi8((char)BUSTER_ABI_CLASSES(simple.low, BUSTER_ABI_NO_CLASS));
        const __m128i both = _mm_set1_epi8((char)BUSTER_ABI_CLASSES(simple.low, simple.low));
        const __m128i high_only = _mm_set1_epi8((char)BUSTER_ABI_CLASSES(BUSTER_ABI_NO_CLASS, simple.low));
        classes = _mm_mask_blend_epi8(low_half, high_only, _mm_mask_blend_epi8(crossing, low_only, both));
    }
    return _mm_mask_blend_epi8(possible, _mm_set1_epi8((char)BUSTER_ABI_IN_MEMORY), classes);
}

static uint32_t abi_alignment_bytes_log2(const TypeTable* table, TypeId type)
{
    return table->types.alignment_log2[type >> BUSTER_TYPE_INDEX_SHIFT];
}

// ---------------------------------------------------------------------------------------------------------------------
// Finishing a type: what follows from its row and what it is (both paths share it).

// The alignment of clang's canonical type for an _Atomic one, whose value type has no typedefs either, so that an aligned
// attribute there doesn't count (getTypeInfo of an _Atomic of the value without ALIGNED): the value's for one of no size
// or of more than 16 bytes, and otherwise its size rounded up to a power of two, as its width.
__attribute__((cold, noinline)) static uint8_t abi_atomic_alignment_log2(const TypeTable* table, uint32_t index)
{
    const uint32_t value = abi_resolved_index(table, table->types.base[index]);
    const uint64_t size = table->types.size[value];
    const uint8_t width_log2 = size <= 1 ? 0 : (uint8_t)(64 - __builtin_clzll(size - 1));
    return size == 0 || size > BUSTER_ABI_REGISTER_BYTES ? table->types.alignment_log2[value] : width_log2;
}

// The alignment clang's record classification checks a member's offset against: its canonical type's, with no
// ALIGNED, in arrays' elements and _Atomic types' values either.
static uint8_t abi_canonical_alignment_log2(const AbiTable* abi, const TypeTable* table, uint32_t index)
{
    const uint8_t kind = table->types.kind[index];
    uint8_t result = table->types.alignment_log2[index];
    if (kind == BUSTER_TYPE_KIND_ALIGNED || kind == BUSTER_TYPE_KIND_QUALIFIED || kind == BUSTER_TYPE_KIND_ARRAY)
    {
        result = abi->alignment_log2[table->types.base[index] >> BUSTER_TYPE_INDEX_SHIFT];
    }
    else if (kind == BUSTER_TYPE_KIND_ATOMIC)
    {
        result = abi_atomic_alignment_log2(table, index);
    }
    return result;
}

// A member's storage in clang's LLVM type of its record (see abi_storage): its type's, or for a union's bit-field iN, N
// the smaller of its width and its type's bits rounded up to bytes (lowerUnion's getStorageType, an i128 for 121 to 128
// bits). A struct's bit-field is stored in its access unit, which its callers take from abi_bit_field_unit. A flexible
// array member (`open`), whose type is never classified, is an array of no elements: its element's storage, never
// EMPTY. `bytes` is its size there.
static uint8_t abi_member_storage(const AbiTable* abi, const TypeTable* table, uint32_t member, bool in_union, bool open, uint64_t* bytes)
{
    const uint32_t resolved = abi_resolved_index(table, table->members.type[member]);
    const bool bit_field = (table->members.flags[member] & BUSTER_TYPE_MEMBER_BIT_FIELD) != 0;
    const uint32_t width = table->members.bit_width[member];
    const uint64_t type_bits = table->types.size[resolved] * 8;
    // getIntNType rounds the bits up to bytes: an i128 for 121 to 128.
    const uint64_t bits = ((width < type_bits ? width : type_bits) + 7) & ~(uint64_t)7;
    // iN's alignment and size: those of the smallest of i8, i16, i32, i64 and i128 that holds it.
    const uint8_t integer_log2 = bits <= 8 ? 0 : bits <= 16 ? 1 : bits <= 32 ? 2 : bits <= 64 ? 3 : 4;
    uint8_t result = open ? (uint8_t)(abi->storage[abi_resolved_index(table, table->types.base[resolved])] & ~BUSTER_ABI_STORAGE_EMPTY) : abi->storage[resolved];
    *bytes = table->types.size[resolved];
    if (bit_field && in_union)
    {
        result = (uint8_t)(integer_log2 | (bits == 128 ? BUSTER_ABI_STORAGE_I128 : 0));
        *bytes = 1ull << integer_log2;
    }
    return result;
}

// LLVM's size of an integer of `bytes` bytes (getTypeAllocSize in x86-64's data layout): an i24 takes an i32's 4 bytes,
// an i40 to an i56 an i64's 8, and one of more than 8 bytes is aligned as an i128, to 16.
static uint64_t abi_integer_bytes(uint64_t bytes)
{
    return bytes <= 2 ? bytes : bytes <= 4 ? 4 : bytes <= 8 ? 8 : (bytes + 15) & ~(uint64_t)15;
}

// Where the room of a struct's bit-fields before `member` ends: the offset of the first member from `member` on that
// clang's layout stores (isEmptyFieldForLayout: but a zero-width bit-field and a member of an EMPTY record's type; a
// zero-length array does count), or else the struct's end, `size` (CGRecordLowering's scissor, a C record's data size,
// which is its size). `members` end at `end`.
static uint64_t abi_unit_limit(const AbiTable* abi, const TypeTable* table, uint32_t member, uint32_t end, uint64_t size)
{
    uint64_t result = size;
    bool found = false;
    for (uint32_t probe = member; probe < end && !found; probe += 1)
    {
        const bool bit_field = (table->members.flags[probe] & BUSTER_TYPE_MEMBER_BIT_FIELD) != 0;
        const bool zero_width = bit_field && table->members.bit_width[probe] == 0;
        const uint32_t type = abi_resolved_index(table, table->members.type[probe]);
        const bool empty = !bit_field && (abi->storage[type] & BUSTER_ABI_STORAGE_EMPTY) != 0;
        found = !zero_width && !empty;
        result = found ? table->members.offset[probe] >> 3 : result;
    }
    return result;
}

// An access unit of a struct's bit-fields (abi_bit_field_unit): its first byte and its bytes, the member after its last
// bit-field, its storage (abi_storage's bits: an integer's alignment and I128, 0 for an array of bytes, aligned to 1),
// and whether it is an array of bytes, clipped where no integer of them fits.
typedef struct AbiUnit AbiUnit;
struct AbiUnit
{
    uint64_t offset;
    uint64_t bytes;
    uint32_t end;
    uint8_t storage;
    bool clipped;
};

// The access unit clang stores a struct's bit-fields in, from `member` on (CGRecordLowering::accumulateBitFields, with
// x86-64's cheap unaligned accesses). `member` is a bit-field of some width at a byte's start that begins a span: the
// first after a member that isn't a bit-field or after a zero-width one, or the end of the unit before it. A run is a
// bit-field that starts at a byte and those after it that start inside one (they share bytes). The span's first run is
// its unit, then each run after it joins the span while the span's bytes are no more than a register's (8; a first
// run may be wider), and the unit is the span's longest integer, of LLVM's size for its bytes, that fits before the
// next member clang stores, or the struct's end (abi_unit_limit): `{ unsigned a : 8, b : 8, c : 8; }` stores an i32,
// and `{ unsigned char a : 8, b : 8, c : 8; }`, of 3 bytes, an i16 and an i8. If none fits, it is an array of the
// first run's bytes: `{ unsigned a : 24; char c; }` stores a [3 x i8], and `{ unsigned __int128
// x : 65; char c; }` a [9 x i8] where `{ unsigned __int128 x : 65; }` stores an i128. A zero-width bit-field at a
// byte or a member that isn't a bit-field ends the span, past which no unit reaches, though a unit's room does. The
// unit's integer may be off its alignment: `{ char c; int a : 16; }` stores an i16 at 1, and LLVM's struct is packed
// (abi_storage). `members` end at `end`, in a struct of `size` bytes.
static AbiUnit abi_bit_field_unit(const AbiTable* abi, const TypeTable* table, uint32_t member, uint32_t end, uint64_t size)
{
    const uint64_t start = table->members.offset[member] >> 3;
    uint64_t bits = 0;
    uint32_t field = member;
    // The unit so far: the member after it (the span's start while its first run isn't taken), its bytes, and whether
    // it is an array of them, as it is until an integer fits.
    uint32_t best_end = member;
    uint64_t best_bytes = 0;
    bool clipped = true;
    bool install = false;
    while (!install)
    {
        bits += table->members.bit_width[field];
        field += 1;
        while (field < end && (table->members.flags[field] & BUSTER_TYPE_MEMBER_BIT_FIELD) != 0 && (table->members.offset[field] & 7) != 0)
        {
            bits += table->members.bit_width[field];
            field += 1;
        }
        // `field` is at a byte: another run, or what ends the span.
        const bool run = field < end && (table->members.flags[field] & BUSTER_TYPE_MEMBER_BIT_FIELD) != 0 && table->members.bit_width[field] != 0;
        const uint64_t bytes = (bits + 7) >> 3;
        const bool first = best_end == member;
        best_bytes = first ? bytes : best_bytes;
        best_end = first ? field : best_end;
        install = !first && bytes > 8;
        if (!install)
        {
            // A run's own offset is the limit: probe past the span's end alone.
            const uint64_t limit = run ? table->members.offset[field] >> 3 : abi_unit_limit(abi, table, field, end, size);
            const uint64_t natural = abi_integer_bytes(bytes);
            const bool fits = start + natural <= limit;
            best_end = fits ? field : best_end;
            best_bytes = fits ? natural : best_bytes;
            clipped = clipped && !fits;
            install = !run;
            // The next run starts at the limit, its own offset: the span's bits run to there.
            bits = (limit - start) * 8;
        }
    }
    // A clipped unit's bytes need not be a power of two (3 gives ctz 0), so this alignment means something only for an
    // integer unit; the storage drops it for a clipped one, an array of bytes aligned to 1.
    const uint8_t alignment = best_bytes >= 16 ? 4 : (uint8_t)__builtin_ctzll(best_bytes);
    const AbiUnit result = {
        .offset = start,
        .bytes = best_bytes,
        .end = best_end,
        .storage = clipped ? 0 : (uint8_t)(alignment | (best_bytes == 16 ? BUSTER_ABI_STORAGE_I128 : 0)),
        .clipped = clipped,
    };
    return result;
}

// Whether a type index is a record whose storage the table doesn't keep (abi_storage: INEXACT), which
// abi_wide_alignment walks: one larger than 16 bytes, or one with a flexible array member and a size.
static bool abi_is_wide(const TypeTable* table, uint32_t index)
{
    const uint8_t kind = table->types.kind[index];
    const uint64_t size = table->types.size[index];
    const bool flexible = (table->types.flags[index] & BUSTER_TYPE_FLAG_FLEXIBLE) != 0;
    return (kind == BUSTER_TYPE_KIND_STRUCT || kind == BUSTER_TYPE_KIND_UNION) && (size > BUSTER_ABI_REGISTER_BYTES || (flexible && size != 0));
}

// The record larger than 16 bytes, or with a flexible array member and a size, that a type is, or is an array, an
// aligned typedef or an _Atomic type of, or 0: what a zero-length array holds that the table keeps no storage for.
static uint32_t abi_wide_record(const TypeTable* table, TypeId type)
{
    uint32_t index = type >> BUSTER_TYPE_INDEX_SHIFT;
    while (table->types.kind[index] == BUSTER_TYPE_KIND_ARRAY || table->types.kind[index] == BUSTER_TYPE_KIND_ALIGNED || table->types.kind[index] == BUSTER_TYPE_KIND_QUALIFIED ||
           table->types.kind[index] == BUSTER_TYPE_KIND_ATOMIC)
    {
        index = table->types.base[index] >> BUSTER_TYPE_INDEX_SHIFT;
    }
    return abi_is_wide(table, index) ? index : 0;
}

// abi_wide_alignment's flag for a walk that read the storage of a type not classified yet.
#define BUSTER_ABI_WIDE_UNREADY 0x100u

// A record on abi_wide_alignment's stack: its next member, the largest alignment of its members so far, whether one
// is off its own, whether one's storage is INEXACT, the member of the record below it whose type holds it, and its
// bit-fields' current access unit (abi_bit_field_unit's; its end is the record's first member until there is one).
typedef struct AbiWideFrame AbiWideFrame;
struct AbiWideFrame
{
    AbiUnit unit;
    uint32_t index;
    uint32_t member;
    uint32_t holder;
    uint8_t largest;
    bool packed;
    bool inexact;
};

// A record abi_wide_alignment has finished, with its storage.
typedef struct AbiWideDone AbiWideDone;
struct AbiWideDone
{
    uint32_t record;
    uint8_t storage;
};

// A finished record's storage folded into the frame of the record whose member `holder` holds it: its alignment among
// the frame's, off it unless in a union, and its INEXACT.
static void abi_wide_fold(const TypeTable* table, AbiWideFrame* frame, uint32_t holder, uint32_t storage)
{
    const uint8_t alignment = (uint8_t)(storage & BUSTER_ABI_STORAGE_ALIGNMENT);
    const bool in_union = table->types.kind[frame->index] == BUSTER_TYPE_KIND_UNION;
    frame->largest = alignment > frame->largest ? alignment : frame->largest;
    frame->packed = frame->packed || (!in_union && ((table->members.offset[holder] >> 3) & ((1ull << alignment) - 1)) != 0);
    frame->inexact = frame->inexact || (storage & BUSTER_ABI_STORAGE_INEXACT) != 0;
}

// The storage of clang's LLVM type of a record larger than 16 bytes, or with a flexible array member and a size, which
// AbiTable.storage doesn't keep (abi_storage's for it, but the i128 and EMPTY; a flexible array member is an array of
// none of its element): the log2 of its alignment, a struct's members' largest storage alignment (a bit-field's access
// unit's, abi_bit_field_unit) and a union's most aligned member's (abi_member_storage's), unless a struct's member or
// unit is off its own or the size isn't a multiple of it (determinePacked: 1); and INEXACT if a member's storage is. A
// member that holds such a record by value has its storage, walked in turn on an explicit stack in scratch memory (no
// record holds itself, so it is no deeper than the table has types), once: a record finished in this walk goes in a
// sparse set (`done[place[r]].record == r` for its index r, and `place` is left uninitialized), whose storage the next
// record that holds it takes, so that a walk takes each distinct record and its members once, however many paths lead
// to it (a chain of n unions of two members of the one before has 2^n). With
// BUSTER_ABI_WIDE_UNREADY if a type whose storage it reads isn't classified yet: a flag in the result rather than through
// a pointer, which would make its callers take a local's address, and so check a stack protector's canary at every call
// (abi_dependencies_classified's, once a type, at every level); a known record's reads are in it already. Without
// scratch memory for the stack and the set it gives INEXACT, ready, so that what needs the alignment is refused rather
// than left waiting.
__attribute__((cold, noinline)) static uint32_t abi_wide_alignment(const AbiTable* abi, const TypeTable* table, uint32_t record)
{
    Scratch scratch = scratch_begin(0);
    AbiWideFrame* stack = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, AbiWideFrame, table->types.count);
    uint32_t* place = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint32_t, table->types.count);
    AbiWideDone* done = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, AbiWideDone, table->types.count);
    uint32_t finished = 0;
    uint32_t depth = 0;
    uint32_t result = BUSTER_ABI_STORAGE_INEXACT;
    if (stack != 0 && place != 0 && done != 0)
    {
        const uint32_t begin = table->tags.member_begin[table->types.index[record]];
        stack[0] = (AbiWideFrame){
            .unit = {
                .offset = 0,
                .bytes = 0,
                .end = begin,
                .storage = 0,
                .clipped = false,
            },
            .index = record,
            .member = begin,
            .holder = 0,
            .largest = 0,
            .packed = false,
            .inexact = false,
        };
        depth = 1;
    }
    bool ready = true;
    while (depth != 0)
    {
        AbiWideFrame* frame = &stack[depth - 1];
        const uint32_t tag = table->types.index[frame->index];
        const uint32_t end = table->tags.member_begin[tag] + table->tags.member_count[tag];
        const bool in_union = table->types.kind[frame->index] == BUSTER_TYPE_KIND_UNION;
        // A flexible array member, the last, is an array of no elements of its element: the element's storage, walked
        // when it is a record the table keeps none for, and its element what must be classified.
        const uint32_t open = (table->types.flags[frame->index] & BUSTER_TYPE_FLAG_FLEXIBLE) != 0 ? end - 1 : UINT32_MAX;
        if (frame->member < end)
        {
            const uint32_t member = frame->member;
            const TypeId type = member == open ? table->types.base[abi_resolved_index(table, table->members.type[member])] : table->members.type[member];
            const bool bit_field = (table->members.flags[member] & BUSTER_TYPE_MEMBER_BIT_FIELD) != 0;
            const uint32_t wide = bit_field ? 0 : abi_wide_record(table, type);
            frame->member += 1;
            const uint32_t seen = wide != 0 ? place[wide] : 0;
            if (wide != 0 && seen < finished && done[seen].record == wide)
            {
                abi_wide_fold(table, frame, member, done[seen].storage);
            }
            else if (wide != 0)
            {
                const uint32_t begin = table->tags.member_begin[table->types.index[wide]];
                stack[depth] = (AbiWideFrame){
                    .unit = {
                        .offset = 0,
                        .bytes = 0,
                        .end = begin,
                        .storage = 0,
                        .clipped = false,
                    },
                    .index = wide,
                    .member = begin,
                    .holder = member,
                    .largest = 0,
                    .packed = false,
                    .inexact = false,
                };
                depth += 1;
            }
            else if (!bit_field || table->members.bit_width[member] != 0)
            {
                uint64_t bytes = 0;
                // A struct's bit-field is stored in its access unit, which the bit-fields after the unit's first share.
                const bool in_unit = !in_union && bit_field;
                if (in_unit && member >= frame->unit.end)
                {
                    frame->unit = abi_bit_field_unit(abi, table, member, end, table->types.size[frame->index]);
                }
                const uint8_t storage = in_unit ? frame->unit.storage : abi_member_storage(abi, table, member, in_union, member == open, &bytes);
                const uint64_t start = in_unit ? frame->unit.offset : table->members.offset[member] >> 3;
                const uint8_t alignment = storage & BUSTER_ABI_STORAGE_ALIGNMENT;
                ready = ready && (abi->pass[type >> BUSTER_TYPE_INDEX_SHIFT] & BUSTER_ABI_PASS_CLASSIFIED) != 0;
                frame->largest = alignment > frame->largest ? alignment : frame->largest;
                frame->packed = frame->packed || (!in_union && (start & ((1ull << alignment) - 1)) != 0);
                frame->inexact = frame->inexact || (storage & BUSTER_ABI_STORAGE_INEXACT) != 0;
            }
        }
        else
        {
            const uint64_t size = table->types.size[frame->index];
            const uint8_t alignment = frame->packed || (size & ((1ull << frame->largest) - 1)) != 0 ? 0 : frame->largest;
            const uint8_t storage = (uint8_t)(alignment | (frame->inexact ? BUSTER_ABI_STORAGE_INEXACT : 0));
            place[frame->index] = finished;
            done[finished] = (AbiWideDone){
                .record = frame->index,
                .storage = storage,
            };
            finished += 1;
            depth -= 1;
            if (depth == 0)
            {
                result = storage;
            }
            else
            {
                abi_wide_fold(table, &stack[depth - 1], frame->holder, storage);
            }
        }
    }
    scratch_end(scratch);
    return result | (ready ? 0 : BUSTER_ABI_WIDE_UNREADY);
}

// A flexible array member's storage (abi_member_storage's `open`), an array of no elements of its element: the element's,
// or for a record larger than 16 bytes, whose storage the table doesn't keep, its walk's (abi_wide_alignment).
static uint8_t abi_open_storage(const AbiTable* abi, const TypeTable* table, uint32_t member, bool in_union, uint64_t* bytes)
{
    const uint32_t resolved = abi_resolved_index(table, table->members.type[member]);
    const uint32_t wide = abi_wide_record(table, table->types.base[resolved]);
    const uint8_t storage = abi_member_storage(abi, table, member, in_union, true, bytes);
    return wide != 0 ? (uint8_t)abi_wide_alignment(abi, table, wide) : storage;
}

// The member clang stores a union as (lowerUnion): the one whose storage (abi_member_storage) LLVM aligns most, then
// the largest, the first of equals, and no zero-width bit-field. UINT32_MAX if it has none.
static uint32_t abi_union_storage_member(const AbiTable* abi, const TypeTable* table, uint32_t index)
{
    const uint32_t tag = table->types.index[index];
    const uint32_t begin = table->tags.member_begin[tag];
    const uint32_t end = begin + table->tags.member_count[tag];
    // A flexible array member is the last.
    const uint32_t open = (table->types.flags[index] & BUSTER_TYPE_FLAG_FLEXIBLE) != 0 ? end - 1 : UINT32_MAX;
    uint32_t result = UINT32_MAX;
    uint8_t largest = 0;
    uint64_t largest_bytes = 0;
    for (uint32_t member = begin; member < end; member += 1)
    {
        const bool zero_width = (table->members.flags[member] & BUSTER_TYPE_MEMBER_BIT_FIELD) != 0 && table->members.bit_width[member] == 0;
        uint64_t bytes = 0;
        const uint8_t storage = member == open ? abi_open_storage(abi, table, member, true, &bytes) : abi_member_storage(abi, table, member, true, false, &bytes);
        const uint8_t alignment = storage & BUSTER_ABI_STORAGE_ALIGNMENT;
        const bool better = !zero_width && (result == UINT32_MAX || alignment > largest || (alignment == largest && bytes > largest_bytes));
        result = better ? member : result;
        largest = better ? alignment : largest;
        largest_bytes = better ? bytes : largest_bytes;
    }
    return result;
}

// clang's LLVM type for a type whose members' are in place (AbiTable.storage), from CGRecordLowering and LLVM's x86-64
// data layout: a 128-bit integer is an i128, aligned to 16, and so is a _BitInt of 65 to 128 bits in memory (a wider
// one: below); a struct's storage at offset 0 is its first member's there with a size (for a bit-field, its access
// unit: abi_bit_field_unit), and it is aligned to its members' and units' largest alignment
// unless one is off its own or the size isn't a multiple of it (determinePacked: a packed struct, aligned to 1); a
// union's storage is its most aligned and then largest member's, the first of equals (lowerUnion), packed if the size
// isn't a multiple of its alignment; an array's, a complex type's, an enum's and an _Atomic one's are their element's,
// underlying type's or value's (never EMPTY); any other type is aligned as in C. A record larger than 16 bytes gets
// none of it, INEXACT: only a type of 16 bytes or less passes by what this says, and holds such a record only as an
// array of no elements (a zero-length array, or a flexible array member: abi_open_storage), whose storage is the
// record's LLVM type's (clang keeps the array in its LLVM type, [0 x %struct.big]), walked when the array is finished
// (abi_wide_alignment); and it is never EMPTY, which takes a size of 0. So does a record with a flexible array member
// and a size, MEMORY, its members maybe not classified yet, which the walk takes as it takes a larger one; one of no size waits for them, since an _Atomic of it takes
// its alignment as its LLVM size (abi_copy_bytes). A type aligned past the 2^15 the storage holds is INEXACT too (LLVM
// aligns a vector as large as itself, so one of 64 KB or more), and so is a record holding an INEXACT type. A wide
// _BitInt is an integer aligned to 16 for a size divisible by 16, and otherwise an array of its bytes, aligned to 1
// (ConvertTypeForMem).
static uint8_t abi_storage(const AbiTable* abi, const TypeTable* table, uint32_t index)
{
    const uint8_t kind = table->types.kind[index];
    const uint8_t code = table->types.code[index];
    const uint64_t size = table->types.size[index];
    const bool record = kind == BUSTER_TYPE_KIND_STRUCT || kind == BUSTER_TYPE_KIND_UNION;
    const uint8_t alignment_log2 = table->types.alignment_log2[index];
    uint8_t result = alignment_log2 > BUSTER_ABI_STORAGE_ALIGNMENT ? BUSTER_ABI_STORAGE_INEXACT : alignment_log2;
    if (kind == BUSTER_TYPE_KIND_INTEGER && (code == BUSTER_TYPE_CODE_INT128 || code == BUSTER_TYPE_CODE_UINT128))
    {
        result = 4 | BUSTER_ABI_STORAGE_I128;
    }
    else if (kind == BUSTER_TYPE_KIND_BIT_INT)
    {
        result = size <= 8 ? (uint8_t)__builtin_ctzll(size) : (size & 15) != 0 ? 0 : (uint8_t)(4 | (size == 16 ? BUSTER_ABI_STORAGE_I128 : 0));
    }
    else if (kind == BUSTER_TYPE_KIND_ARRAY || kind == BUSTER_TYPE_KIND_INCOMPLETE_ARRAY || kind == BUSTER_TYPE_KIND_COMPLEX || kind == BUSTER_TYPE_KIND_ENUM ||
             kind == BUSTER_TYPE_KIND_ATOMIC)
    {
        result = (uint8_t)(abi->storage[table->types.base[index] >> BUSTER_TYPE_INDEX_SHIFT] & ~BUSTER_ABI_STORAGE_EMPTY);
        const uint32_t wide = kind == BUSTER_TYPE_KIND_ARRAY && size == 0 ? abi_wide_record(table, table->types.base[index]) : 0;
        if (wide != 0)
        {
            result = (uint8_t)abi_wide_alignment(abi, table, wide);
        }
    }
    else if (record && (size > BUSTER_ABI_REGISTER_BYTES || ((table->types.flags[index] & BUSTER_TYPE_FLAG_FLEXIBLE) != 0 && size != 0)))
    {
        result = BUSTER_ABI_STORAGE_INEXACT;
    }
    else if (record)
    {
        const bool in_union = kind == BUSTER_TYPE_KIND_UNION;
        const uint32_t tag = table->types.index[index];
        const uint32_t begin = table->tags.member_begin[tag];
        const uint32_t end = begin + table->tags.member_count[tag];
        // A flexible array member is the last (a record of no size has one here).
        const uint32_t open = (table->types.flags[index] & BUSTER_TYPE_FLAG_FLEXIBLE) != 0 ? end - 1 : UINT32_MAX;
        uint8_t largest = 0;
        uint8_t chosen = 0;
        bool found = false;
        bool packed = false;
        bool empty = true;
        uint8_t inexact = 0;
        AbiUnit unit = {
            .offset = 0,
            .bytes = 0,
            .end = begin,
            .storage = 0,
            .clipped = false,
        };
        const uint32_t stored = in_union ? abi_union_storage_member(abi, table, index) : UINT32_MAX;
        for (uint32_t member = begin; member < end; member += 1)
        {
            const bool bit_field = (table->members.flags[member] & BUSTER_TYPE_MEMBER_BIT_FIELD) != 0;
            const bool zero_width = bit_field && table->members.bit_width[member] == 0;
            uint64_t bytes = 0;
            uint8_t storage = member == open ? abi_open_storage(abi, table, member, in_union, &bytes) : abi_member_storage(abi, table, member, in_union, false, &bytes);
            const uint64_t offset = table->members.offset[member];
            uint64_t place = offset >> 3;
            // A struct's bit-field is stored in its access unit, which the bit-fields after the unit's first share.
            const bool in_unit = !in_union && bit_field && !zero_width;
            if (in_unit && member >= unit.end)
            {
                unit = abi_bit_field_unit(abi, table, member, end, size);
            }
            storage = in_unit ? unit.storage : storage;
            bytes = in_unit ? unit.bytes : bytes;
            place = in_unit ? unit.offset : place;
            empty = empty && (zero_width || (!bit_field && (storage & BUSTER_ABI_STORAGE_EMPTY) != 0));
            inexact |= storage & BUSTER_ABI_STORAGE_INEXACT;
            const uint8_t alignment = storage & BUSTER_ABI_STORAGE_ALIGNMENT;
            if (member == stored)
            {
                // A storage member of no size (a zero-length array LLVM aligns most) stores nothing at offset 0: the
                // padding after it is bytes.
                chosen = bytes != 0 ? storage : alignment;
                largest = alignment;
            }
            else if (!zero_width && !in_union)
            {
                packed = packed || (place & ((1ull << alignment) - 1)) != 0;
                largest = alignment > largest ? alignment : largest;
                const bool first = !found && offset == 0 && bytes != 0;
                chosen = first ? storage : chosen;
                found = found || first;
            }
        }
        packed = packed || (size & ((1ull << largest) - 1)) != 0;
        result = (uint8_t)((packed ? 0 : largest) | (chosen & BUSTER_ABI_STORAGE_I128) | (empty ? BUSTER_ABI_STORAGE_EMPTY : 0) | inexact);
    }
    return result;
}

// The data bytes [offset, offset + size) of a layout's 16 (AbiTable.layout).
static uint64_t abi_layout_bytes(uint64_t offset, uint64_t size)
{
    const uint64_t first = offset < 16 ? offset : 16;
    const uint64_t last = size < 16 - first ? first + size : 16;
    return (((1ull << (last - first)) - 1) << first) << BUSTER_ABI_LAYOUT_DATA_SHIFT;
}

// A member's or an element's layout `offset` bytes into its enclosing type's: its data, and its scalars when the offset
// is even (at an odd one, they are at offsets GetSSETypeAtOffset and GetINTEGERTypeAtOffset don't ask about).
static uint64_t abi_layout_at(uint64_t layout, uint64_t offset)
{
    uint64_t result = 0;
    if (offset < 16)
    {
        const uint64_t data = ((layout >> BUSTER_ABI_LAYOUT_DATA_SHIFT) << offset) & 0xffffu;
        const uint64_t leaves = (offset & 1) == 0 ? ((layout & 0xffffffffu) << (offset * 2)) & 0xffffffffu : 0;
        result = leaves | data << BUSTER_ABI_LAYOUT_DATA_SHIFT;
    }
    return result;
}

// The kind of an integer of `bytes` bytes as a scalar of a layout.
static uint64_t abi_integer_leaf(uint64_t bytes)
{
    return bytes == 1 ? BUSTER_ABI_LEAF_I8 : bytes == 2 ? BUSTER_ABI_LEAF_I16 : bytes == 4 ? BUSTER_ABI_LEAF_I32 : bytes == 8 ? BUSTER_ABI_LEAF_I64 : BUSTER_ABI_LEAF_OTHER;
}

// What an access unit puts in its struct's layout: its integer's kind at its offset (abi_unit_leaves), and the bytes it
// covers, in the data bits' place (abi_unit_covered). An array of bytes covers none, so that its bytes are i8s, as
// padding's are: GetINTEGERTypeAtOffset and getFPTypeAtOffset find an i8 at any of its offsets.
static uint64_t abi_unit_leaves(AbiUnit unit)
{
    return unit.clipped ? 0 : abi_layout_at(abi_integer_leaf(unit.bytes), unit.offset) & 0xffffffffu;
}

static uint64_t abi_unit_covered(AbiUnit unit)
{
    return unit.clipped ? 0 : abi_layout_bytes(unit.offset, unit.bytes);
}

// A bit-field's data bytes, at bit `offset`: over its type's size, `type_bytes`, as BitsContainNoUserData looks at a
// bit-field's type, not its width.
static uint64_t abi_bit_field_data(uint64_t offset, uint64_t type_bytes)
{
    const uint64_t first = offset >> 3;
    return abi_layout_bytes(first, ((offset + type_bytes * 8 - 1) >> 3) - first + 1);
}

// A type's layout (AbiTable.layout) once its members' are in place: a scalar's own kind at 0 (an integer or a _BitInt
// by its size: i8 to i64, its memory type; a __float128 FP128; a vector, an i128 and the like OTHER); an enum's, an _Atomic one's, a complex
// type's and an array's from their underlying type's, value's or elements'; a struct's from its members' at their
// offsets, a bit-field's from its access unit (abi_bit_field_unit: an integer at the unit's offset, or bytes) and its
// data over its type's size from its offset; a union's scalars its storage member's (abi_union_storage_member), as in
// its LLVM type, and its data every member's. A record with a flexible array member is MEMORY: nothing.
static uint64_t abi_layout(const AbiTable* abi, const TypeTable* table, uint32_t index)
{
    const uint8_t kind = table->types.kind[index];
    const uint8_t code = table->types.code[index];
    const uint64_t size = table->types.size[index];
    const uint32_t base = table->types.base[index] >> BUSTER_TYPE_INDEX_SHIFT;
    const bool record = kind == BUSTER_TYPE_KIND_STRUCT || kind == BUSTER_TYPE_KIND_UNION;
    uint64_t leaf = BUSTER_ABI_LEAF_OTHER;
    if (kind == BUSTER_TYPE_KIND_INTEGER || kind == BUSTER_TYPE_KIND_BIT_INT)
    {
        leaf = abi_integer_leaf(size);
    }
    else if (kind == BUSTER_TYPE_KIND_FLOATING)
    {
        leaf = code == BUSTER_TYPE_CODE_FLOAT16 || code == BUSTER_TYPE_CODE_HALF ? BUSTER_ABI_LEAF_HALF
               : code == BUSTER_TYPE_CODE_BF16                                   ? BUSTER_ABI_LEAF_BFLOAT
               : code == BUSTER_TYPE_CODE_FLOAT                                  ? BUSTER_ABI_LEAF_FLOAT
               : code == BUSTER_TYPE_CODE_DOUBLE                                 ? BUSTER_ABI_LEAF_DOUBLE
               : code == BUSTER_TYPE_CODE_FLOAT128                               ? BUSTER_ABI_LEAF_FP128
                                                                                 : BUSTER_ABI_LEAF_OTHER;
    }
    else if (kind == BUSTER_TYPE_KIND_POINTER || kind == BUSTER_TYPE_KIND_NULLPTR)
    {
        leaf = BUSTER_ABI_LEAF_I64;
    }
    uint64_t result = leaf | abi_layout_bytes(0, size);
    if (kind == BUSTER_TYPE_KIND_ENUM || kind == BUSTER_TYPE_KIND_ATOMIC)
    {
        result = abi->layout[base];
    }
    else if (kind == BUSTER_TYPE_KIND_COMPLEX)
    {
        result = abi->layout[base] | abi_layout_at(abi->layout[base], table->types.size[base]);
    }
    else if (kind == BUSTER_TYPE_KIND_ARRAY)
    {
        // An aligned typedef's size is its base's (the type table keeps none for it).
        const uint64_t element = table->types.size[abi_resolved_index(table, table->types.base[index])];
        const uint64_t count = table->types.extent[index];
        result = 0;
        for (uint64_t i = 0; element != 0 && i < count && i * element < 16; i += 1)
        {
            result |= abi_layout_at(abi->layout[base], i * element);
        }
    }
    else if (kind == BUSTER_TYPE_KIND_INCOMPLETE_ARRAY || kind == BUSTER_TYPE_KIND_VOID || kind == BUSTER_TYPE_KIND_FUNCTION ||
             (record && (table->types.flags[index] & BUSTER_TYPE_FLAG_FLEXIBLE) != 0))
    {
        result = 0;
    }
    else if (record)
    {
        const bool in_union = kind == BUSTER_TYPE_KIND_UNION;
        const uint32_t stored = in_union ? abi_union_storage_member(abi, table, index) : UINT32_MAX;
        const uint32_t tag = table->types.index[index];
        const uint32_t begin = table->tags.member_begin[tag];
        const uint32_t end = begin + table->tags.member_count[tag];
        uint64_t leaves = 0;
        uint64_t data = 0;
        // The bytes the LLVM type's fields cover: the rest is padding, arrays of i8 GetINTEGERTypeAtOffset finds.
        uint64_t covered = 0;
        AbiUnit unit = {
            .offset = 0,
            .bytes = 0,
            .end = begin,
            .storage = 0,
            .clipped = false,
        };
        for (uint32_t member = begin; member < end; member += 1)
        {
            const uint32_t type = abi_resolved_index(table, table->members.type[member]);
            const bool bit_field = (table->members.flags[member] & BUSTER_TYPE_MEMBER_BIT_FIELD) != 0;
            const uint64_t width = table->members.bit_width[member];
            const uint64_t offset = table->members.offset[member];
            const uint64_t type_bytes = table->types.size[type];
            const bool stores = !in_union || member == stored;
            if (bit_field && width != 0 && in_union)
            {
                // An integer of its width rounded to bytes at 0 (lowerUnion), if it is the storage member.
                const uint64_t bits = ((width < type_bytes * 8 ? width : type_bytes * 8) + 7) & ~(uint64_t)7;
                const uint64_t storage_bytes = bits <= 8 ? 1 : bits <= 16 ? 2 : bits <= 32 ? 4 : bits <= 64 ? 8 : 16;
                leaves |= stores ? abi_integer_leaf(storage_bytes) : 0;
                covered |= stores ? abi_layout_bytes(0, storage_bytes) : 0;
                data |= abi_bit_field_data(offset, type_bytes);
            }
            else if (bit_field && width != 0)
            {
                // Its access unit, which the bit-fields after the unit's first share.
                if (member >= unit.end)
                {
                    unit = abi_bit_field_unit(abi, table, member, end, size);
                }
                leaves |= abi_unit_leaves(unit);
                covered |= abi_unit_covered(unit);
                data |= abi_bit_field_data(offset, type_bytes);
            }
            else if (!bit_field)
            {
                const uint64_t placed = abi_layout_at(abi->layout[type], offset >> 3);
                leaves |= stores ? placed & 0xffffffffu : 0;
                covered |= stores ? abi_layout_bytes(offset >> 3, table->types.size[type]) : 0;
                data |= placed & ~(uint64_t)0xffffffffu;
            }
        }
        // An i8 at each even offset of the padding within the type's first 16 bytes.
        const uint64_t holes = ~(covered >> BUSTER_ABI_LAYOUT_DATA_SHIFT) & ((1ull << (size < 16 ? size : 16)) - 1);
        for (uint64_t offset = 0; offset < 16; offset += 2)
        {
            leaves |= (holes >> offset & 1) != 0 ? BUSTER_ABI_LEAF_I8 << (offset * 2) : 0;
        }
        result = leaves | data;
    }
    return result;
}

// The scalar a layout has at byte `offset` (even, or none).
static uint32_t abi_leaf(uint64_t layout, uint64_t offset)
{
    return offset < 16 && (offset & 1) == 0 ? (uint32_t)(layout >> (offset * 2)) & 15u : BUSTER_ABI_LEAF_NONE;
}

static bool abi_leaf_is_floating(uint32_t leaf)
{
    return leaf >= BUSTER_ABI_LEAF_HALF && leaf <= BUSTER_ABI_LEAF_DOUBLE;
}

// clang's type for an SSE eightbyte at `base` of a type of `size` bytes (GetSSETypeAtOffset): a double unless a float
// or a 16-bit one starts it; a float or a 16-bit one alone (a 16-bit one looks for a second at 2, then at 4); two
// floats, <2 x float>; two 16-bit ones, <2 x T> or, with another at 4, <4 x T>; a 16-bit one and a float, <4 x half>.
// Returns the log2 of its alignment, and whether it is narrow: a bfloat, <2 x half> or <2 x bfloat>, which
// GetX86_64ByValArgumentPair widens to an i64 (a half or a float, to a double).
static uint32_t abi_sse_part(uint64_t layout, uint64_t base, uint64_t size, bool* narrow)
{
    const uint64_t source = size - base;
    const uint32_t first = abi_leaf(layout, base);
    const bool first_16 = first == BUSTER_ABI_LEAF_HALF || first == BUSTER_ABI_LEAF_BFLOAT;
    const uint64_t first_bytes = first_16 ? 2 : 4;
    const uint32_t next = source > first_bytes ? abi_leaf(layout, base + first_bytes) : BUSTER_ABI_LEAF_NONE;
    const uint32_t later = first_16 && source > 4 ? abi_leaf(layout, base + 4) : BUSTER_ABI_LEAF_NONE;
    const uint32_t second = abi_leaf_is_floating(next) ? next : abi_leaf_is_floating(later) ? later : BUSTER_ABI_LEAF_NONE;
    const bool second_16 = second == BUSTER_ABI_LEAF_HALF || second == BUSTER_ABI_LEAF_BFLOAT;
    const bool four = abi_leaf_is_floating(later);
    uint32_t result = 3;
    *narrow = false;
    if (!abi_leaf_is_floating(first) || first == BUSTER_ABI_LEAF_DOUBLE)
    {
    }
    else if (second == BUSTER_ABI_LEAF_NONE)
    {
        result = first_16 ? 1 : 2;
        *narrow = first == BUSTER_ABI_LEAF_BFLOAT;
    }
    else if (first_16 && second_16)
    {
        result = four ? 3 : 2;
        *narrow = !four;
    }
    return result;
}

// The log2 of the alignment of clang's type for the INTEGER eightbyte at 8 of a type of `size` bytes
// (GetINTEGERTypeAtOffset): the i64 or pointer that starts it; the i8, i16 or i32 that does when no data follows it in
// the eightbyte; otherwise an integer of the bytes left, at most 8 (LLVM aligns an i24 as an i32, an i40 to i56 as an
// i64).
static uint32_t abi_integer_part(uint64_t layout, uint64_t size, uint32_t offset)
{
    const uint32_t leaf = abi_leaf(layout, offset);
    const uint64_t data = (layout >> (BUSTER_ABI_LAYOUT_DATA_SHIFT + offset)) & 0xffu;
    const uint32_t bytes_log2 = leaf == BUSTER_ABI_LEAF_I8 ? 0 : leaf == BUSTER_ABI_LEAF_I16 ? 1 : 2;
    const bool alone = leaf >= BUSTER_ABI_LEAF_I8 && leaf <= BUSTER_ABI_LEAF_I32 && (data >> (1u << bytes_log2)) == 0;
    const uint64_t left = size - offset < 8 ? size - offset : 8;
    const uint32_t fallback = left <= 1 ? 0 : left == 2 ? 1 : left <= 4 ? 2 : 3;
    return leaf == BUSTER_ABI_LEAF_I64 ? 3 : alone ? bytes_log2 : fallback;
}

// Whether a type's low eightbyte, SSE by its class, goes in a general register (BUSTER_ABI_PASS_LOW_GENERAL): clang's
// type for it is narrow and its high part's isn't aligned to 8, so the pair would put the high part before 8; or it is
// an fp128 (a union stored as a __float128, SSE, SSE or SSE, INTEGER: getFPTypeAtOffset finds the fp128 at offset 0, 16
// bytes), so that the high part, a double or an i64, would start at 16, whatever its alignment, and
// GetX86_64ByValArgumentPair widens the low part to an i64 (its assertion that the part is an integer is off in release
// builds): `union { __float128 q; double d[2]; }` is {i64, double}.
static bool abi_low_general(const AbiTable* abi, const TypeTable* table, uint32_t index, uint8_t low, uint8_t high)
{
    const uint64_t layout = abi->layout[index];
    const uint64_t size = table->types.size[index];
    bool narrow = false;
    bool high_narrow = false;
    bool result = false;
    if (low == BUSTER_ABI_SSE && (high == BUSTER_ABI_INTEGER || high == BUSTER_ABI_SSE) && size > 8)
    {
        abi_sse_part(layout, 0, size, &narrow);
        const uint32_t high_alignment_log2 = high == BUSTER_ABI_INTEGER ? abi_integer_part(layout, size, 8) : abi_sse_part(layout, 8, size, &high_narrow);
        result = (narrow && high_alignment_log2 < 3) || abi_leaf(layout, 0) == BUSTER_ABI_LEAF_FP128;
    }
    return result;
}

// Whether clang's LLVM type for the type is an i128 at offset 0, which LLVM never splits (and which clang passes whole
// for an INTEGER low eightbyte, see abi_finish): __int128 and _BitInt(128) by themselves (a _BitInt of 65 to 127 bits
// alone passes as two i64), and aggregates whose LLVM storage at offset 0 is an i128 (abi_storage).
static bool abi_is_pair(const AbiTable* abi, const TypeTable* table, uint32_t index)
{
    const uint8_t kind = table->types.kind[index];
    const uint8_t code = table->types.code[index];
    bool result = (abi->storage[index] & BUSTER_ABI_STORAGE_I128) != 0;
    if (kind == BUSTER_TYPE_KIND_INTEGER)
    {
        result = code == BUSTER_TYPE_CODE_INT128 || code == BUSTER_TYPE_CODE_UINT128;
    }
    else if (kind == BUSTER_TYPE_KIND_BIT_INT)
    {
        result = table->types.extent[index] == 128;
    }
    return result;
}

// The type a scalar passed as its value is: an _Atomic one's value type (ALIGNED looked through), an enum's integer
// type.
static uint32_t abi_value_type(const TypeTable* table, uint32_t index)
{
    uint32_t value = index;
    if (table->types.kind[value] == BUSTER_TYPE_KIND_ATOMIC)
    {
        value = abi_resolved_index(table, table->types.base[value]);
    }
    if (table->types.kind[value] == BUSTER_TYPE_KIND_ENUM)
    {
        value = table->types.base[value] >> BUSTER_TYPE_INDEX_SHIFT;
    }
    return value;
}

// Whether a vector's element is bool as written (clang's isExtVectorBoolType): the builtin bool, which clang stores as
// a bit of an integer, and not an enum of bool, whose vector LLVM has as <N x i1>.
static bool abi_is_bool_vector(const TypeTable* table, uint32_t vector)
{
    const uint32_t element = abi_resolved_index(table, table->types.base[vector]);
    return table->types.kind[element] == BUSTER_TYPE_KIND_INTEGER && table->types.code[element] == BUSTER_TYPE_CODE_BOOL;
}

// A vector's element as LLVM has it: an enum's integer type.
static uint32_t abi_vector_element(const TypeTable* table, uint32_t vector)
{
    uint32_t element = abi_resolved_index(table, table->types.base[vector]);
    if (table->types.kind[element] == BUSTER_TYPE_KIND_ENUM)
    {
        element = table->types.base[element] >> BUSTER_TYPE_INDEX_SHIFT;
    }
    return element;
}

// The kind of value LLVM gets for a scalar passed as its value: the value type of an _Atomic one. LLVM scalarizes a
// vector of one element: its value goes where the element's would (<1 x i16> in a general register), but for one of 16
// bytes, whose halves it splits as it never does an i128 (<1 x i128>, <1 x _BitInt(128)>). clang stores a vector of
// bools as an integer of its bits, at least 8 (ConvertTypeForMem), and passes an _Atomic one as that: a general register
// up to 64 bits, two halves past them (an i65 to an i127 isn't an i128), and an i128 for 128 bits. One that isn't _Atomic
// is a vector, <N x i1> (abi_result reaches it as one MEMORY by its size), and so is any of an enum of bool
// (abi_is_bool_vector).
static uint32_t abi_value_class(const TypeTable* table, uint32_t index)
{
    const uint32_t value = abi_value_type(table, index);
    const bool vector = table->types.kind[value] == BUSTER_TYPE_KIND_VECTOR || table->types.kind[value] == BUSTER_TYPE_KIND_EXT_VECTOR;
    const uint32_t element = vector ? abi_vector_element(table, value) : value;
    const uint8_t kind = table->types.kind[element];
    const uint64_t count = table->types.extent[value];
    const bool atomic = table->types.kind[index] == BUSTER_TYPE_KIND_ATOMIC;
    const bool bits = atomic && vector && abi_is_bool_vector(table, value);
    const bool single = vector && count == 1 && !bits;
    const bool wide_integer = (kind == BUSTER_TYPE_KIND_INTEGER || kind == BUSTER_TYPE_KIND_BIT_INT) && table->types.size[element] == 16;
    uint32_t result = BUSTER_ABI_VALUE_GENERAL;
    if (bits)
    {
        result = count == 128 ? BUSTER_ABI_VALUE_PAIR : count > 64 ? BUSTER_ABI_VALUE_HALVES : BUSTER_ABI_VALUE_GENERAL;
    }
    else if (vector && !single)
    {
        result = BUSTER_ABI_VALUE_VECTOR;
    }
    else if (kind == BUSTER_TYPE_KIND_FLOATING)
    {
        result = table->types.code[element] == BUSTER_TYPE_CODE_LONG_DOUBLE ? BUSTER_ABI_VALUE_X87 : BUSTER_ABI_VALUE_VECTOR;
    }
    else if (wide_integer)
    {
        result = single ? BUSTER_ABI_VALUE_HALVES : BUSTER_ABI_VALUE_PAIR;
    }
    return result;
}

// Whether LLVM passes such a value in more parts than a location holds, as no class says (UNSUPPORTED): a vector wider
// than 16 bytes and than the target's vector registers, which it splits across several of them; one of two or more
// elements of 16 bytes or more (i128s or wider integers, x86_fp80s, fp128s), which no vector register type of LLVM's
// holds; one of less than 16 bytes whose length isn't a power of two, but of 16-bit floating elements (an xmm register,
// X86's v8f16): LLVM has no vector type of the next power of two (<4 x i8>, <8 x i8>, <4 x i16>), and passes each
// element as a value of its own (getVectorTypeBreakdown); one of two or more _BitInts narrower than a byte, packed in
// memory and promoted to wider elements in a register (<8 x i4> as <8 x i16>), which no copy of its bytes gives; and an
// integer of more than 128 bits, a vector of one _BitInt of more or of more than 128 bools.
// A vector of an enum of bool retains <N x i1> storage and follows its own splitting rule.
__attribute__((cold, noinline)) static bool abi_value_splits(const AbiTable* abi, const TypeTable* table, uint32_t index)
{
    const uint32_t value = abi_value_type(table, index);
    const bool vector = table->types.kind[value] == BUSTER_TYPE_KIND_VECTOR || table->types.kind[value] == BUSTER_TYPE_KIND_EXT_VECTOR;
    bool result = false;
    if (vector)
    {
        const uint32_t element = abi_vector_element(table, value);
        const uint8_t kind = table->types.kind[element];
        const uint8_t code = table->types.code[element];
        const uint64_t element_size = table->types.size[element];
        const uint64_t size = table->types.size[value];
        const uint64_t count = table->types.extent[value];
        const bool bits = abi_is_bool_vector(table, value);
        const bool enum_bits = !bits && kind == BUSTER_TYPE_KIND_INTEGER && code == BUSTER_TYPE_CODE_BOOL;
        const bool narrow = kind == BUSTER_TYPE_KIND_BIT_INT && table->types.extent[element] < 8;
        const bool half = kind == BUSTER_TYPE_KIND_FLOATING && (code == BUSTER_TYPE_CODE_FLOAT16 || code == BUSTER_TYPE_CODE_BF16 || code == BUSTER_TYPE_CODE_HALF);
        const bool power = (count & (count - 1)) == 0;
        if (bits)
        {
            result = count > 128;
        }
        else if (count == 1)
        {
            result = element_size > 16;
        }
        else if (enum_bits)
        {
            result = !power || size > BUSTER_ABI_REGISTER_BYTES * 2 || size > abi->vector_bytes;
        }
        else
        {
            result = narrow || element_size >= 16 || (size > abi->vector_bytes && size > BUSTER_ABI_REGISTER_BYTES) || (!power && size < BUSTER_ABI_REGISTER_BYTES && !half);
        }
    }
    return result;
}

// The natural alignment (log2) of a scalar's value as LLVM lays it on the stack: an enum's integer type's (not its
// aligned attribute's), an _Atomic scalar's own.
static uint32_t abi_value_alignment_log2(const TypeTable* table, uint32_t index)
{
    uint32_t value = index;
    if (table->types.kind[value] == BUSTER_TYPE_KIND_ENUM)
    {
        value = table->types.base[value] >> BUSTER_TYPE_INDEX_SHIFT;
    }
    uint32_t result = table->types.alignment_log2[value];
    if (table->types.kind[value] == BUSTER_TYPE_KIND_ATOMIC)
    {
        const uint32_t vector = abi_value_type(table, value);
        const uint8_t kind = table->types.kind[vector];
        if ((kind == BUSTER_TYPE_KIND_VECTOR || kind == BUSTER_TYPE_KIND_EXT_VECTOR) && table->types.size[vector] < 16)
        {
            const uint32_t element = abi_vector_element(table, vector);
            const uint8_t code = table->types.code[element];
            const bool half = table->types.kind[element] == BUSTER_TYPE_KIND_FLOATING &&
                              (code == BUSTER_TYPE_CODE_FLOAT16 || code == BUSTER_TYPE_CODE_BF16 || code == BUSTER_TYPE_CODE_HALF);
            const bool widened = !abi_is_bool_vector(table, vector) && (table->types.extent[vector] > 1 || half);
            // Calling-convention legalization widens genuine short vectors to 128 bits, including a single half.
            result = widened ? 4 : result;
        }
    }
    return result;
}

// Whether clang treats the type as an aggregate: by value as a copy (byval) when it goes in memory as an argument, and
// through a hidden pointer as a result: records, arrays, complex types, _Atomic ones of those, and _BitInts (which
// clang passes in memory as aggregates).
static bool abi_is_aggregate(const TypeTable* table, uint32_t index)
{
    uint8_t kind = table->types.kind[index];
    if (kind == BUSTER_TYPE_KIND_ATOMIC)
    {
        kind = table->types.kind[abi_resolved_index(table, table->types.base[index])];
    }
    return kind == BUSTER_TYPE_KIND_STRUCT || kind == BUSTER_TYPE_KIND_UNION || kind == BUSTER_TYPE_KIND_ARRAY || kind == BUSTER_TYPE_KIND_COMPLEX ||
           kind == BUSTER_TYPE_KIND_BIT_INT;
}

// A vector LLVM has no register type for (clang's IsIllegalVectorType): 8 bytes or less, wider than the target's
// vector registers, or a wide one of __int128s. As an argument in memory it is passed as an aggregate (byval); as a
// result, it is returned as its value.
static bool abi_is_illegal_vector(const AbiTable* abi, const TypeTable* table, uint32_t index)
{
    const uint8_t kind = table->types.kind[index];
    const uint64_t size = table->types.size[index];
    bool result = false;
    if (kind == BUSTER_TYPE_KIND_VECTOR || kind == BUSTER_TYPE_KIND_EXT_VECTOR)
    {
        const uint32_t element = table->types.base[index] >> BUSTER_TYPE_INDEX_SHIFT;
        const bool int128_element = table->types.kind[element] == BUSTER_TYPE_KIND_INTEGER && table->types.size[element] == 16;
        result = size <= 8 || size > abi->vector_bytes || int128_element;
    }
    return result;
}

// Whether clang extends the value (Extend): bool, the character and short types, enums of them, and _BitInts narrower
// than int; how, by their signedness (plain char is signed on x86-64, unless the table says otherwise:
// TypeTable.char_unsigned, -funsigned-char).
static uint32_t abi_extension(const TypeTable* table, uint32_t index)
{
    uint32_t value = index;
    if (table->types.kind[value] == BUSTER_TYPE_KIND_ENUM)
    {
        value = table->types.base[value] >> BUSTER_TYPE_INDEX_SHIFT;
    }
    const uint8_t kind = table->types.kind[value];
    const uint8_t code = table->types.code[value];
    uint32_t result = 0;
    if (kind == BUSTER_TYPE_KIND_INTEGER && table->types.size[value] < 4)
    {
        const bool is_unsigned = code == BUSTER_TYPE_CODE_BOOL || code == BUSTER_TYPE_CODE_UCHAR || code == BUSTER_TYPE_CODE_USHORT ||
                                 (code == BUSTER_TYPE_CODE_CHAR && table->char_unsigned);
        result = is_unsigned ? BUSTER_ABI_PASS_ZERO : BUSTER_ABI_PASS_SIGN;
    }
    else if (kind == BUSTER_TYPE_KIND_BIT_INT && table->types.extent[value] < 32)
    {
        result = (table->types.flags[value] & BUSTER_TYPE_FLAG_UNSIGNED) != 0 ? BUSTER_ABI_PASS_ZERO : BUSTER_ABI_PASS_SIGN;
    }
    return result;
}

// A MEMORY scalar result, as LLVM returns its value: in a general register (rax), two (rax, rdx), x87's st0, or vector
// registers, as many of the target's widest as the value needs (LLVM splits a wider one), each holding part_bytes of
// it. A vector that would need more than four, or of __int128s, LLVM returns through a hidden pointer, as clang's
// MEMORY results.
static void abi_value_result(const AbiTable* abi, const TypeTable* table, uint32_t index, uint32_t value, AbiReturn* result)
{
    const uint64_t size = table->types.size[index];
    result->kind = BUSTER_ABI_RESULT_REGISTERS;
    if (value == BUSTER_ABI_VALUE_GENERAL)
    {
        result->registers[0] = BUSTER_ABI_RAX;
        result->part_bytes = (uint8_t)size;
    }
    else if (value == BUSTER_ABI_VALUE_PAIR || value == BUSTER_ABI_VALUE_HALVES)
    {
        result->registers[0] = BUSTER_ABI_RAX;
        result->registers[1] = BUSTER_ABI_RDX;
        result->part_bytes = 8;
    }
    else if (value == BUSTER_ABI_VALUE_X87)
    {
        result->registers[0] = BUSTER_ABI_REGISTER_X87;
        result->part_bytes = 16;
    }
    else
    {
        const uint32_t vector = table->types.kind[index] == BUSTER_TYPE_KIND_ATOMIC ? abi_resolved_index(table, table->types.base[index]) : index;
        const uint32_t element = table->types.base[vector] >> BUSTER_TYPE_INDEX_SHIFT;
        const bool is_vector = table->types.kind[vector] == BUSTER_TYPE_KIND_VECTOR || table->types.kind[vector] == BUSTER_TYPE_KIND_EXT_VECTOR;
        const bool int128_element = is_vector && table->types.kind[element] == BUSTER_TYPE_KIND_INTEGER && table->types.size[element] == 16;
        const uint64_t part = size <= abi->vector_bytes ? size : abi->vector_bytes;
        const uint64_t parts = (size + part - 1) / part;
        if (parts > BUSTER_ABI_RESULT_PARTS || (int128_element && size > BUSTER_ABI_REGISTER_BYTES))
        {
            // LLVM's hidden pointer, which clang, returning a value, doesn't count among the general registers.
            result->kind = BUSTER_ABI_RESULT_MEMORY;
            result->flags |= BUSTER_ABI_FLAG_DEMOTED;
        }
        else
        {
            for (uint64_t i = 0; i < parts; i += 1)
            {
                result->registers[i] = (uint8_t)(BUSTER_ABI_REGISTER_VECTOR | i);
            }
            result->part_bytes = (uint8_t)part;
        }
    }
}

// A type's result: clang's classifyReturnType, with LLVM's registers for what it returns as a value.
static AbiReturn abi_result(const AbiTable* abi, const TypeTable* table, uint32_t index, uint32_t pass)
{
    const AbiClasses classes = abi->rows[(uint64_t)index * BUSTER_ABI_ROW_BYTES];
    const uint8_t low = BUSTER_ABI_LOW(classes);
    const uint8_t high = BUSTER_ABI_HIGH(classes);
    const uint64_t size = table->types.size[index];
    AbiReturn result = {
        .kind = BUSTER_ABI_RESULT_IGNORE,
        .flags = (uint8_t)((pass & BUSTER_ABI_PASS_SIGN) != 0 ? BUSTER_ABI_FLAG_SIGN : (pass & BUSTER_ABI_PASS_ZERO) != 0 ? BUSTER_ABI_FLAG_ZERO : 0),
        .part_bytes = 0,
        .registers = {
            BUSTER_ABI_REGISTER_NONE,
            BUSTER_ABI_REGISTER_NONE,
            BUSTER_ABI_REGISTER_NONE,
            BUSTER_ABI_REGISTER_NONE,
        },
        .padding = 0,
    };
    if ((pass & BUSTER_ABI_PASS_IGNORE) != 0)
    {
    }
    else if (low == BUSTER_ABI_MEMORY && abi_is_aggregate(table, index))
    {
        result.kind = BUSTER_ABI_RESULT_MEMORY;
    }
    else if (low == BUSTER_ABI_MEMORY)
    {
        // A scalar clang returns as its value: nullptr_t, _Atomic scalars, vectors MEMORY by their size.
        abi_value_result(abi, table, index, abi_value_class(table, index), &result);
    }
    else if (low == BUSTER_ABI_X87)
    {
        result.kind = BUSTER_ABI_RESULT_REGISTERS;
        result.registers[0] = BUSTER_ABI_REGISTER_X87;
        result.part_bytes = 16;
    }
    else if (low == BUSTER_ABI_COMPLEX_X87)
    {
        result.kind = BUSTER_ABI_RESULT_REGISTERS;
        result.registers[0] = BUSTER_ABI_REGISTER_X87;
        result.registers[1] = BUSTER_ABI_REGISTER_X87 | 1;
        result.part_bytes = 16;
    }
    else if (high == BUSTER_ABI_SSEUP)
    {
        result.kind = BUSTER_ABI_RESULT_REGISTERS;
        result.registers[0] = BUSTER_ABI_REGISTER_VECTOR;
        // Its payload: a record of a size no vector register has returns GetByteVectorType's <size / 8 x double>, the
        // bytes past them lost (#2113).
        result.part_bytes = (uint8_t)abi_vector_payload_bytes(size);
    }
    else
    {
        uint32_t integers = 0;
        uint32_t vectors = 0;
        uint32_t part = 0;
        result.kind = BUSTER_ABI_RESULT_REGISTERS;
        result.part_bytes = 8;
        if (low == BUSTER_ABI_NO_CLASS)
        {
            result.flags |= BUSTER_ABI_FLAG_HIGH;
        }
        const uint8_t classes_in_order[2] = {
            (pass & BUSTER_ABI_PASS_LOW_GENERAL) != 0 ? BUSTER_ABI_INTEGER : low,
            (pass & BUSTER_ABI_PASS_PAIR) != 0 ? BUSTER_ABI_INTEGER : high,
        };
        for (uint32_t i = 0; i < 2; i += 1)
        {
            if (classes_in_order[i] == BUSTER_ABI_INTEGER)
            {
                result.registers[part] = abi_integer_results[integers];
                integers += 1;
                part += 1;
            }
            else if (classes_in_order[i] == BUSTER_ABI_SSE || classes_in_order[i] == BUSTER_ABI_X87UP)
            {
                result.registers[part] = (uint8_t)(BUSTER_ABI_REGISTER_VECTOR | vectors);
                vectors += 1;
                part += 1;
            }
        }
    }
    return result;
}

// Whether a type of no size is MEMORY at offset 16 of an enclosing aggregate (see abi_member_row_at): an array whose
// elements, as written, are aligned past 16 bytes, or which has elements that are such, or a record with a member whose
// canonical type is aligned past 16 bytes (its offset, 16, then isn't a multiple of it) or is such.
static bool abi_end_memory(const AbiTable* abi, const TypeTable* table, uint32_t index)
{
    const uint8_t kind = table->types.kind[index];
    bool result = false;
    if (kind == BUSTER_TYPE_KIND_ARRAY)
    {
        const uint32_t element = table->types.base[index] >> BUSTER_TYPE_INDEX_SHIFT;
        // The alignment is checked whatever the length; the elements' classes only if there are any.
        result = table->types.alignment_log2[element] > 4 || (table->types.extent[index] != 0 && (abi->pass[element] & BUSTER_ABI_PASS_END_MEMORY) != 0);
    }
    else if (kind == BUSTER_TYPE_KIND_STRUCT || kind == BUSTER_TYPE_KIND_UNION)
    {
        const uint32_t tag = table->types.index[index];
        const uint32_t begin = table->tags.member_begin[tag];
        const uint32_t end = begin + table->tags.member_count[tag];
        for (uint32_t member = begin; member < end; member += 1)
        {
            const bool unnamed_bit_field = (table->members.flags[member] & BUSTER_TYPE_MEMBER_BIT_FIELD) != 0 && table->members.name[member] == 0;
            const uint32_t type = table->members.type[member] >> BUSTER_TYPE_INDEX_SHIFT;
            result = result || (!unnamed_bit_field && (abi->alignment_log2[type] > 4 || (abi->pass[type] & BUSTER_ABI_PASS_END_MEMORY) != 0));
        }
    }
    return result;
}

// The bytes of clang's LLVM type for a type, which a byval copy of it takes: its C size but where clang's type is larger
// (LARGER), and UINT64_MAX where the module can't give them (UNSUPPORTED).
//   - An _Atomic of a type T of no size is {T, [1 x i8]} (CodeGenTypes; getTypeInfo gives the _Atomic a byte), as
//     large as LLVM aligns T: 16 bytes for an _Atomic(struct { __int128 x[0]; }) of 1. Where T's storage is INEXACT
//     (abi_storage), the module can't give them.
//   - A struct is its members at their C offsets with their LLVM types, and a capstone at its size (CGRecordLowering).
//     Where a member's type runs past the next member's offset, insertPadding records a negative padding at its end,
//     which the sort puts after the capstone and pop_back drops in the capstone's place, so the capstone stays a field.
//     A struct ending in such an _Atomic that runs past its end is LLVM's packed struct of them and an i8 (only a packed
//     one can: in another, the _Atomic's offset and the size are multiples of its LLVM alignment, its LLVM size): the
//     _Atomic's offset, its LLVM size and 1. A member after an overrun clang moves, with those after it, so that its
//     accesses and offsetof disagree (a clang bug): no layout to follow. Nor does the module keep the size of a member
//     that is such a struct (its slot bounds it, which is enough where the next member leaves room for it), an array of
//     them or an _Atomic of one.
//   - A union is never larger: lowerUnion cuts its storage to its size.
// While the table has classified no LARGER type (abi->larger), no struct or array holds one. abi_finish_rare calls this
// for an _Atomic type, and for the records and arrays of a table with a type they must look at (abi->rare).
__attribute__((cold, noinline)) static uint64_t abi_copy_bytes(const AbiTable* abi, const TypeTable* table, uint32_t index)
{
    const uint8_t kind = table->types.kind[index];
    const uint64_t size = table->types.size[index];
    const uint32_t base = table->types.base[index] >> BUSTER_TYPE_INDEX_SHIFT;
    const bool holds = kind == BUSTER_TYPE_KIND_ATOMIC || (kind == BUSTER_TYPE_KIND_ARRAY && table->types.extent[index] != 0);
    uint64_t result = size;
    if (kind == BUSTER_TYPE_KIND_ATOMIC && table->types.size[abi_resolved_index(table, table->types.base[index])] == 0)
    {
        result = (abi->storage[base] & BUSTER_ABI_STORAGE_INEXACT) != 0 ? UINT64_MAX : 1ull << (abi->storage[base] & BUSTER_ABI_STORAGE_ALIGNMENT);
    }
    else if (holds && (abi->pass[base] & BUSTER_ABI_PASS_LARGER) != 0)
    {
        result = UINT64_MAX;
    }
    else if (kind == BUSTER_TYPE_KIND_STRUCT && abi->larger != 0)
    {
        const uint32_t tag = table->types.index[index];
        const uint32_t begin = table->tags.member_begin[tag];
        const uint32_t end = begin + table->tags.member_count[tag];
        // How far the last LARGER member's LLVM type reaches: exactly for an _Atomic, within its slot for a struct.
        uint64_t reach = 0;
        bool exact = true;
        bool known = true;
        for (uint32_t member = begin; member < end; member += 1)
        {
            const bool stored = (table->members.flags[member] & BUSTER_TYPE_MEMBER_BIT_FIELD) == 0 || table->members.bit_width[member] != 0;
            const uint32_t type = table->members.type[member] >> BUSTER_TYPE_INDEX_SHIFT;
            const uint32_t resolved = abi_resolved_index(table, table->members.type[member]);
            const uint64_t start = table->members.offset[member] >> 3;
            const bool larger = stored && (abi->pass[type] & BUSTER_ABI_PASS_LARGER) != 0;
            const bool atomic = table->types.kind[resolved] == BUSTER_TYPE_KIND_ATOMIC;
            const uint64_t bytes = atomic ? 1ull << (abi->storage[table->types.base[resolved] >> BUSTER_TYPE_INDEX_SHIFT] & BUSTER_ABI_STORAGE_ALIGNMENT) : abi->stack_bytes[type];
            known = known && (!stored || start >= reach) && (!larger || (abi->pass[type] & BUSTER_ABI_PASS_UNSUPPORTED) == 0);
            reach = larger ? start + bytes : reach;
            exact = larger ? atomic : exact;
        }
        result = !known || (reach > size && !exact) ? UINT64_MAX : reach > size ? reach + 1 : size;
    }
    return result;
}

// What abi_finish_passing leaves to its rare path (abi_finish_rare): a type's stack slot and its pass bits.
typedef struct AbiRare AbiRare;
struct AbiRare
{
    uint64_t slot;
    uint32_t pass;
};

// A result that LLVM returns through a hidden pointer, which clang, returning a value, doesn't count (DEMOTED).
static AbiReturn abi_demoted_result(void)
{
    const AbiReturn result = {
        .kind = BUSTER_ABI_RESULT_MEMORY,
        .flags = BUSTER_ABI_FLAG_DEMOTED,
        .part_bytes = 0,
        .registers = {
            BUSTER_ABI_REGISTER_NONE,
            BUSTER_ABI_REGISTER_NONE,
            BUSTER_ABI_REGISTER_NONE,
            BUSTER_ABI_REGISTER_NONE,
        },
        .padding = 0,
    };
    return result;
}

// A result in up to three registers, each holding part_bytes of the value.
static AbiReturn abi_registers_result(uint8_t part_bytes, uint8_t first, uint8_t second, uint8_t third)
{
    const AbiReturn result = {
        .kind = BUSTER_ABI_RESULT_REGISTERS,
        .flags = 0,
        .part_bytes = part_bytes,
        .registers = {
            first,
            second,
            third,
            BUSTER_ABI_REGISTER_NONE,
        },
        .padding = 0,
    };
    return result;
}

// What LLVM makes of clang's IR type for a vector that isn't an _Atomic one, where its classes and its C type don't say
// (see "Where clang's LLVM types decide"). clang passes a vector that is SSE, SSEUP as its LLVM type, <N x T>
// (GetByteVectorType; <2N x i64> for i128s), one in memory as a byval copy of that type, and returns one in memory as
// its value (getIndirectReturnResult); LLVM breaks up what it has no vector register type for (getVectorTypeBreakdown):
//   - bools: <N x i1>, stored as an integer of N bits, at least 8 (ConvertTypeForMem), which gives them that integer's
//     storage and layout (an i8, i16, i32 or i64 leaf, an i128 at 128 bits, which makes a union holding one a PAIR) and
//     a copy its LLVM size (48 bytes for 257 bools, of 64: SMALLER); from 16 bytes up LLVM passes each element as a value
//     of its own, in a general register or an 8-byte slot (UNSUPPORTED: more parts than a location holds), and returns
//     them through a hidden pointer;
//   - _BitInts of fewer than 8 bits: <N x iK>, packed in memory and promoted to a byte each in a vector register, which
//     no copy of the C type's bytes gives (UNSUPPORTED); a copy takes the packed bytes, and the result is a hidden
//     pointer's;
//   - long doubles: <N x x86_fp80>, packed 10 bytes apart in memory; LLVM passes each as an f80, in a 16-byte stack slot,
//     where clang counted a vector register (UNSUPPORTED), and returns one in st0, two in st0 and st1 (part_bytes 10),
//     and more through a hidden pointer; a copy takes the packed bytes;
//   - __float128s: <N x fp128>, each in a vector register where clang counted one for all (UNSUPPORTED past one),
//     returned in xmm0 and xmm1 or through a hidden pointer;
//   - _BitInts of more than 128 bits: i64s in general registers (UNSUPPORTED), returned through a hidden pointer; and a
//     vector of i128s in memory returned through one, a _BitInt(128)'s as an __int128's (abi_value_result), and one of
//     _BitInt(128)s refused where clang passes it in a vector register (see below);
//   - a vector in memory whose length isn't a power of two: its elements one by one, returned in rax, rdx and rcx for
//     three 8-byte integers, xmm0, xmm1 and st0 for three doubles, and through a hidden pointer otherwise.
// Updates the vector's storage, layout and result, and gives its slot and pass bits; counts an UNSUPPORTED one in
// abi->rare, since a record of one member clang passes as it (abi_single_member).
__attribute__((cold, noinline)) static AbiRare abi_vector_llvm(AbiTable* abi, const TypeTable* table, uint32_t index, AbiRare rare)
{
    const uint32_t element = abi_vector_element(table, index);
    const uint8_t element_kind = table->types.kind[element];
    const uint8_t element_code = table->types.code[element];
    const uint64_t element_size = table->types.size[element];
    const uint64_t count = table->types.extent[index];
    const uint64_t size = table->types.size[index];
    const bool integer = element_kind == BUSTER_TYPE_KIND_INTEGER || element_kind == BUSTER_TYPE_KIND_BIT_INT;
    const bool floating = element_kind == BUSTER_TYPE_KIND_FLOATING;
    const bool boolean = element_kind == BUSTER_TYPE_KIND_INTEGER && element_code == BUSTER_TYPE_CODE_BOOL;
    const bool bits = boolean && abi_is_bool_vector(table, index);
    const bool narrow = (element_kind == BUSTER_TYPE_KIND_BIT_INT && table->types.extent[element] < 8) || (boolean && !bits);
    const bool x87 = floating && element_code == BUSTER_TYPE_CODE_LONG_DOUBLE;
    const bool quad = floating && element_code == BUSTER_TYPE_CODE_FLOAT128;
    const bool wide = integer && element_size > BUSTER_ABI_REGISTER_BYTES;
    const bool i128 = integer && element_size == BUSTER_ABI_REGISTER_BYTES;
    const bool normal = !bits && !narrow && !x87 && !quad && !wide && !i128;
    const bool in_vector = (rare.pass & BUSTER_ABI_PASS_VECTOR) != 0;
    const bool in_memory = abi->rows[(uint64_t)index * BUSTER_ABI_ROW_BYTES] == BUSTER_ABI_IN_MEMORY;
    AbiRare result = rare;
    // clang's type in memory: for bools an integer, aligned as LLVM aligns integers (to 16 past 64 bits); for long
    // doubles and narrow _BitInts their elements packed, aligned to their bytes rounded up to a power of two.
    const uint64_t integer_bits = count < 8 ? 8 : count;
    const uint64_t integer_log2 = integer_bits <= 8 ? 0 : integer_bits <= 16 ? 1 : integer_bits <= 32 ? 2 : integer_bits <= 64 ? 3 : 4;
    const uint64_t element_bits = boolean ? 1 : table->types.extent[element];
    const uint64_t packed_bytes = x87 ? count * 10 : (count * element_bits + 7) / 8;
    const uint64_t packed_log2 = packed_bytes <= 1 ? 0 : 64 - (uint64_t)__builtin_clzll(packed_bytes - 1);
    if (bits)
    {
        const uint64_t leaf = (integer_bits & 7) == 0 ? abi_integer_leaf(integer_bits / 8) : BUSTER_ABI_LEAF_OTHER;
        abi->storage[index] = (uint8_t)(integer_log2 | (integer_bits == 128 ? BUSTER_ABI_STORAGE_I128 : 0));
        abi->layout[index] = size <= BUSTER_ABI_REGISTER_BYTES ? leaf | abi_layout_bytes(0, size) : 0;
    }
    else if (x87 || narrow)
    {
        abi->storage[index] = packed_log2 > BUSTER_ABI_STORAGE_ALIGNMENT ? BUSTER_ABI_STORAGE_INEXACT : (uint8_t)packed_log2;
    }
    // A copy: the LLVM type's bytes, which may be fewer than the C type's (SMALLER: the rest is padding there).
    const uint64_t integer_bytes = (((integer_bits + 7) / 8) + (1ull << integer_log2) - 1) & ~((1ull << integer_log2) - 1);
    const uint64_t copy = bits ? integer_bytes : x87 || narrow ? 1ull << packed_log2 : size;
    if (copy < size)
    {
        result.slot = (copy + BUSTER_ABI_SLOT_BYTES - 1) & ~(uint64_t)(BUSTER_ABI_SLOT_BYTES - 1);
        result.pass |= BUSTER_ABI_PASS_SMALLER;
    }
    if (in_vector && (bits || narrow || x87 || wide || (quad && count > 1)))
    {
        result.pass |= BUSTER_ABI_PASS_UNSUPPORTED;
        abi->rare += 1;
    }
    // A vector of _BitInt(128)s isn't an illegal vector (that takes __int128s), so once clang's count has no vector
    // register for it clang passes it as its value, <N x i128>, whose i64s LLVM gives general registers: two halves
    // for one, four or eight values for more (UNSUPPORTED). clang passes a record of it as <2N x i64> or a copy.
    result.pass |= in_vector && i128 && element_kind == BUSTER_TYPE_KIND_BIT_INT ? BUSTER_ABI_PASS_UNSUPPORTED : 0;
    // The result, where LLVM breaks up the value clang returns.
    const bool odd = (count & (count - 1)) != 0;
    const bool held = in_vector || in_memory;
    // In a general register a 17- to 32-element boolean vector coerces to an integer LLVM legalizes to i32.
    result.pass |= bits && !held && integer_log2 == 2 ? BUSTER_ABI_PASS_LOW_I32 : 0;
    if ((bits && held) || (narrow && in_memory) || (wide && held) || (i128 && in_memory) || ((x87 || quad) && count > 2))
    {
        abi->results[index] = abi_demoted_result();
    }
    else if (x87 && count == 1)
    {
        abi->results[index] = abi_registers_result(16, BUSTER_ABI_REGISTER_X87, BUSTER_ABI_REGISTER_NONE, BUSTER_ABI_REGISTER_NONE);
    }
    else if (x87 && count == 2)
    {
        abi->results[index] = abi_registers_result(10, BUSTER_ABI_REGISTER_X87, BUSTER_ABI_REGISTER_X87 | 1, BUSTER_ABI_REGISTER_NONE);
    }
    else if (quad && count == 2)
    {
        abi->results[index] = abi_registers_result(16, BUSTER_ABI_REGISTER_VECTOR, BUSTER_ABI_REGISTER_VECTOR | 1, BUSTER_ABI_REGISTER_NONE);
    }
    else if (normal && in_memory && odd && element_size == 8 && count == 3 && integer)
    {
        abi->results[index] = abi_registers_result(8, BUSTER_ABI_RAX, BUSTER_ABI_RDX, BUSTER_ABI_RCX);
    }
    else if (normal && in_memory && odd && element_size == 8 && count == 3 && floating)
    {
        abi->results[index] = abi_registers_result(8, BUSTER_ABI_REGISTER_VECTOR, BUSTER_ABI_REGISTER_VECTOR | 1, BUSTER_ABI_REGISTER_X87);
    }
    else if (normal && in_memory && odd)
    {
        abi->results[index] = abi_demoted_result();
    }
    return result;
}

// The UNSUPPORTED member whose LLVM type clang passes a record or an array that is SSE, SSEUP as (GetByteVectorType's
// isSingleElementStruct), or 0: an array's one element, or a record's member as large as it beside empty ones
// (isEmptyField): unnamed bit-fields, and types of no class of 16 bytes or less (of no size, or holding nothing but such:
// an array of 20 chars beside a 32-byte vector is no class, but not empty). A vector of _BitInt(128)s isn't one: it is
// refused for the value clang passes once it has no vector register, where it passes a record of it as a copy.
static uint32_t abi_single_member(const AbiTable* abi, const TypeTable* table, uint32_t index)
{
    const uint8_t kind = table->types.kind[index];
    uint32_t single = 0;
    if (kind == BUSTER_TYPE_KIND_ARRAY)
    {
        single = table->types.extent[index] == 1 ? table->types.base[index] >> BUSTER_TYPE_INDEX_SHIFT : 0;
    }
    else if (kind == BUSTER_TYPE_KIND_STRUCT || kind == BUSTER_TYPE_KIND_UNION)
    {
        const uint32_t tag = table->types.index[index];
        const uint32_t begin = table->tags.member_begin[tag];
        const uint32_t end = begin + table->tags.member_count[tag];
        uint32_t found = 0;
        uint32_t members = 0;
        for (uint32_t member = begin; member < end; member += 1)
        {
            const bool unnamed_bit_field = (table->members.flags[member] & BUSTER_TYPE_MEMBER_BIT_FIELD) != 0 && table->members.name[member] == 0;
            const uint32_t type = table->members.type[member] >> BUSTER_TYPE_INDEX_SHIFT;
            const uint64_t member_size = table->types.size[abi_resolved_index(table, table->members.type[member])];
            const bool nothing = abi->rows[(uint64_t)type * BUSTER_ABI_ROW_BYTES] == BUSTER_ABI_NOTHING && member_size <= BUSTER_ABI_REGISTER_BYTES;
            const bool empty = unnamed_bit_field || nothing;
            found = empty ? found : member;
            members += empty ? 0 : 1;
        }
        const uint64_t found_size = members == 1 ? table->types.size[abi_resolved_index(table, table->members.type[found])] : 0;
        single = members == 1 && found_size == table->types.size[index] ? table->members.type[found] >> BUSTER_TYPE_INDEX_SHIFT : 0;
    }
    const uint32_t resolved = single != 0 ? abi_resolved_index(table, single << BUSTER_TYPE_INDEX_SHIFT) : 0;
    const bool vector = table->types.kind[resolved] == BUSTER_TYPE_KIND_VECTOR || table->types.kind[resolved] == BUSTER_TYPE_KIND_EXT_VECTOR;
    const uint32_t element = vector ? abi_vector_element(table, resolved) : 0;
    const bool bit_int128 = vector && table->types.kind[element] == BUSTER_TYPE_KIND_BIT_INT && table->types.size[element] == BUSTER_ABI_REGISTER_BYTES;
    return single != 0 && (abi->pass[single] & BUSTER_ABI_PASS_UNSUPPORTED) != 0 && !bit_int128 ? single : 0;
}

// The rest of abi_finish for the types that may pass otherwise than their C type says, out of line: an _Atomic type's
// copy (abi_copy_bytes), a vector's LLVM type (abi_vector_llvm), and, once the table has a type a record must look at,
// a record's or an array's copy, larger with a LARGER member, and one of a single UNSUPPORTED member, which clang passes
// and returns as that member (abi_single_member). `own_alignment_log2` is the type's own alignment, as abi_finish has it.
__attribute__((cold, noinline)) static AbiRare abi_finish_rare(AbiTable* abi, const TypeTable* table, uint32_t index, AbiRare rare, uint32_t own_alignment_log2)
{
    const uint8_t kind = table->types.kind[index];
    const uint64_t size = table->types.size[index];
    AbiRare result = rare;
    if (kind == BUSTER_TYPE_KIND_VECTOR || kind == BUSTER_TYPE_KIND_EXT_VECTOR)
    {
        result = abi_vector_llvm(abi, table, index, rare);
    }
    else
    {
        // A copy takes clang's LLVM type, which may be larger (abi_copy_bytes): only an _Atomic, or, once the table has a
        // LARGER type, an array or a struct. A copy larger than 8 bytes of a type of 8 or less, aligned to 8 or less, is an
        // integer of the type's size once clang's count has no general register (GROWN).
        const uint64_t copy = abi_copy_bytes(abi, table, index);
        if (copy != size)
        {
            const bool unknown = copy == UINT64_MAX;
            result.slot = unknown ? rare.slot : (copy + BUSTER_ABI_SLOT_BYTES - 1) & ~(uint64_t)(BUSTER_ABI_SLOT_BYTES - 1);
            result.pass |= BUSTER_ABI_PASS_LARGER | (unknown ? BUSTER_ABI_PASS_UNSUPPORTED : 0);
            result.pass |= !unknown && result.slot > BUSTER_ABI_SLOT_BYTES && size <= BUSTER_ABI_SLOT_BYTES && own_alignment_log2 <= BUSTER_ABI_SLOT_LOG2 ? BUSTER_ABI_PASS_GROWN : 0;
            abi->larger += 1;
            abi->rare += 1;
        }
        // A legalized 128-bit atomic vector has a 16-byte spill slot even when its memory object is smaller.
        const bool vector_value = (result.pass & BUSTER_ABI_PASS_UNCOUNTED) != 0 &&
                                  (result.pass & BUSTER_ABI_PASS_VALUE) == (BUSTER_ABI_VALUE_VECTOR << BUSTER_ABI_PASS_VALUE_SHIFT);
        const uint32_t spill_log2 = (result.pass & BUSTER_ABI_PASS_ALIGNMENT) >> BUSTER_ABI_PASS_ALIGNMENT_SHIFT;
        result.slot = vector_value && spill_log2 == 4 && result.slot < 16 ? 16 : result.slot;
        const uint32_t single = (rare.pass & BUSTER_ABI_PASS_VECTOR) != 0 ? abi_single_member(abi, table, index) : 0;
        if (single != 0)
        {
            result.pass |= BUSTER_ABI_PASS_UNSUPPORTED;
            abi->results[index] = abi->results[single];
        }
    }
    return result;
}

// A transparent union's first member's index where the union's stack slot differs from the member's (#1844,
// AbiTable.transparent), or 0: a union whose own attribute aligns or packs it otherwise, of a member that passes in its
// registers (a scalar or an aggregate of eightbytes, a pair's two general registers or a vector's), which clang's
// classification of the member puts in registers, or
// else gives the union's bytes their own byval slot; or of an
// aggregate member in memory, which clang passes as the member (getIndirectResult of it: byval at its alignment, the
// union's bytes, or as an integer of its size where it has 8 bytes or less, aligned to 8 or less, and clang no general
// register left). A member in memory may be LARGER (#3400: an _Atomic of a type of no size, or a record holding one,
// which is in memory for it): getIndirectResult reads the member's C size and alignment, never its copy's, and the slot
// is the union's, which is never LARGER (clang lays a union out in its own bytes), so a GROWN member is an integer of its
// size where clang has no general register left, as it is alone, and its copy's bytes are none of the union's. Every
// union of a GROWN member differs: its stack bytes are 8 where its member's are 16 or more, unless its own alignment of
// 16 or more sets them, which differs from the member's. An atomic scalar passes as its value without clang counting
// registers, and spills into that value's slot, never a byval copy of the union. A member of no size passes as it does
// alone: an empty struct's union is IGNORE, even one END_MEMORY would make MEMORY inside a record, and a flexible
// array's alone is the union's byval slot where clang has a general register left and an i0 of no slot (EMPTY) where it
// has none. Unsupported member representations keep their refusal (check_lower_transparent_passed).
static uint32_t abi_finish_transparent(const AbiTable* abi, const TypeTable* table, uint32_t index)
{
    uint32_t result = 0;
    if ((table->types.flags[index] & BUSTER_TYPE_FLAG_TRANSPARENT_UNION) != 0)
    {
        const uint32_t tag = table->types.index[index];
        const uint32_t member = table->tags.member_count[tag] != 0 ? table->members.type[table->tags.member_begin[tag]] >> BUSTER_TYPE_INDEX_SHIFT : 0;
        const uint32_t larger = BUSTER_ABI_PASS_LARGER | BUSTER_ABI_PASS_GROWN;
        const uint32_t pass = member != 0 && member < abi->capacity ? abi->pass[member] : 0;
        const bool in_memory = (pass & BUSTER_ABI_PASS_MEMORY) != 0;
        const bool value = (pass & BUSTER_ABI_PASS_VALUE) != 0 && (pass & larger) == 0;
        const bool placed = in_memory ? (pass & BUSTER_ABI_PASS_AGGREGATE) != 0 || value : (pass & larger) == 0;
        const bool simple = (pass & BUSTER_ABI_PASS_CLASSIFIED) != 0 && (pass & BUSTER_ABI_PASS_UNSUPPORTED) == 0 && placed;
        const bool differs = simple && (abi->stack_bytes[index] != abi->stack_bytes[member] || abi->alignment_log2[index] != abi->alignment_log2[member]);
        result = differs ? member : 0;
    }
    return result;
}

// The pass bits and the rest of a type whose row, storage and layout are in place, but for a vector LLVM packs, whose
// storage and layout abi_vector_llvm gives (abi_finish_rare): every record holding one is finished later.
static void abi_finish_passing(AbiTable* abi, const TypeTable* table, uint32_t index)
{
    const AbiClasses classes = abi->rows[(uint64_t)index * BUSTER_ABI_ROW_BYTES];
    const uint8_t low = BUSTER_ABI_LOW(classes);
    const uint8_t high = BUSTER_ABI_HIGH(classes);
    const uint8_t kind = table->types.kind[index];
    const uint64_t size = table->types.size[index];
    const bool aggregate = abi_is_aggregate(table, index);
    const bool illegal_vector = abi_is_illegal_vector(abi, table, index);
    uint32_t pass = BUSTER_ABI_PASS_CLASSIFIED;
    abi->alignment_log2[index] = abi_canonical_alignment_log2(abi, table, index);
    if (low == BUSTER_ABI_NO_CLASS && high == BUSTER_ABI_NO_CLASS)
    {
        pass |= BUSTER_ABI_PASS_IGNORE;
    }
    else if (low == BUSTER_ABI_MEMORY || low == BUSTER_ABI_X87 || low == BUSTER_ABI_COMPLEX_X87)
    {
        pass |= BUSTER_ABI_PASS_MEMORY;
        // A scalar clang passes as its value, uncounted (long double's x87 value always goes to the stack).
        const bool scalar_value = (kind == BUSTER_TYPE_KIND_NULLPTR || kind == BUSTER_TYPE_KIND_ATOMIC) && !aggregate;
        if (scalar_value)
        {
            const uint32_t value = abi_value_class(table, index);
            pass |= value == BUSTER_ABI_VALUE_X87 ? 0 : BUSTER_ABI_PASS_UNCOUNTED;
            pass |= value << BUSTER_ABI_PASS_VALUE_SHIFT;
            pass |= abi_value_splits(abi, table, index) ? BUSTER_ABI_PASS_UNSUPPORTED : 0;
        }
    }
    else
    {
        // An i128 at offset 0 makes clang's type for an INTEGER low eightbyte the whole i128, which clang then counts and
        // passes as two INTEGER eightbytes whatever the high one is (classifyArgumentType returns it before it reads the
        // high class): NO_CLASS or SSE too. Its type for an INTEGER high eightbyte is that i128 too, read from offset 8:
        // after an SSE low eightbyte, {i64, i128}, three general registers and none of the high eightbyte's bytes, and
        // alone an i128 in two general registers, which clang counts as one (UNSUPPORTED).
        const bool i128 = size == 16 && (low == BUSTER_ABI_INTEGER || high == BUSTER_ABI_INTEGER) && abi_is_pair(abi, table, index);
        const bool pair = i128 && low == BUSTER_ABI_INTEGER;
        pass |= low == BUSTER_ABI_INTEGER ? BUSTER_ABI_PASS_LOW_INTEGER : 0;
        pass |= low == BUSTER_ABI_SSE ? BUSTER_ABI_PASS_LOW_SSE : 0;
        pass |= high == BUSTER_ABI_INTEGER || pair ? BUSTER_ABI_PASS_HIGH_INTEGER : 0;
        pass |= (high == BUSTER_ABI_SSE || high == BUSTER_ABI_X87UP) && !pair ? BUSTER_ABI_PASS_HIGH_SSE : 0;
        pass |= high == BUSTER_ABI_SSEUP ? BUSTER_ABI_PASS_VECTOR : 0;
        // An aggregate SSE, SSEUP of a size no vector register has (a union of a 16-byte vector and a longer array,
        // packed or aligned below its size, of 17 to 63 bytes): clang's GetByteVectorType gives it <size / 8 x double>,
        // which LLVM passes in the register of the next power of two, with only those doubles' bytes (#2113,
        // abi_vector_payload_bytes): 17 to 23 bytes in an XMM register, even as an unnamed argument, and past them in a
        // YMM or a ZMM one, WIDE.
        pass |= high == BUSTER_ABI_SSEUP && abi_vector_payload_bytes(size) > BUSTER_ABI_REGISTER_BYTES ? BUSTER_ABI_PASS_WIDE : 0;
        pass |= pair ? BUSTER_ABI_PASS_PAIR : 0;
        pass |= i128 && !pair && high == BUSTER_ABI_INTEGER ? BUSTER_ABI_PASS_UNSUPPORTED : 0;
        pass |= low == BUSTER_ABI_INTEGER && high == BUSTER_ABI_NO_CLASS ? abi_extension(table, index) : 0;
        pass |= abi_low_general(abi, table, index, low, high) ? BUSTER_ABI_PASS_LOW_GENERAL : 0;
    }
    pass |= aggregate || illegal_vector ? BUSTER_ABI_PASS_AGGREGATE : 0;
    if ((aggregate || illegal_vector) && (pass & BUSTER_ABI_PASS_PAIR) == 0)
    {
        const uint64_t layout = abi->layout[index];
        bool narrow = false;
        const uint32_t high_alignment = high == BUSTER_ABI_INTEGER && size > 8 ? abi_integer_part(layout, size, 8) :
                                        high == BUSTER_ABI_SSE && size > 8 ? abi_sse_part(layout, 8, size, &narrow) : 3;
        // Clang widens the low coercion when an aggregate's second part would otherwise start before byte eight.
        pass |= low == BUSTER_ABI_INTEGER && high_alignment >= 3 && abi_integer_part(layout, size, 0) == 2 ? BUSTER_ABI_PASS_LOW_I32 : 0;
        pass |= high == BUSTER_ABI_INTEGER && high_alignment == 2 ? BUSTER_ABI_PASS_HIGH_I32 : 0;
    }
    else if (!aggregate && (pass & BUSTER_ABI_PASS_PAIR) == 0)
    {
        const uint32_t value = abi_value_type(table, index);
        pass |= abi_leaf(abi->layout[value], 0) == BUSTER_ABI_LEAF_I32 && table->types.size[value] == 4 ? BUSTER_ABI_PASS_LOW_I32 : 0;
    }
    // A type MEMORY at 0 is at 16 too (and a record with a flexible array member, whose members may not be classified
    // yet, is).
    pass |= size == 0 && classes != BUSTER_ABI_IN_MEMORY && abi_end_memory(abi, table, index) ? BUSTER_ABI_PASS_END_MEMORY : 0;
    pass |= size == 0 ? BUSTER_ABI_PASS_EMPTY : 0;
    // An aggregate's slot takes its own alignment (an _Atomic one's canonical type's); a scalar's, its value's natural
    // one.
    const uint32_t own_alignment_log2 = kind == BUSTER_TYPE_KIND_ATOMIC ? abi_atomic_alignment_log2(table, index) : table->types.alignment_log2[index];
    const uint32_t alignment_log2 = aggregate || illegal_vector ? own_alignment_log2 : abi_value_alignment_log2(table, index);
    pass |= (alignment_log2 > BUSTER_ABI_SLOT_LOG2 ? alignment_log2 : BUSTER_ABI_SLOT_LOG2) << BUSTER_ABI_PASS_ALIGNMENT_SHIFT;
    abi->results[index] = abi_result(abi, table, index, pass);
    // A stack slot is a multiple of 8 bytes, and never empty: LLVM gives a byval argument of no size (a struct of a
    // flexible array member alone) 8 bytes (but see EMPTY). Only an _Atomic type, a vector or, once the table has a type a
    // record must look at (abi->rare), an array or a record may pass otherwise than its C type says (abi_finish_rare).
    AbiRare rare = {
        .slot = size == 0 ? BUSTER_ABI_SLOT_BYTES : (size + BUSTER_ABI_SLOT_BYTES - 1) & ~(uint64_t)(BUSTER_ABI_SLOT_BYTES - 1),
        .pass = pass,
    };
    if (kind == BUSTER_TYPE_KIND_VECTOR || kind == BUSTER_TYPE_KIND_EXT_VECTOR || kind == BUSTER_TYPE_KIND_ATOMIC ||
        (abi->rare != 0 && (kind == BUSTER_TYPE_KIND_ARRAY || kind == BUSTER_TYPE_KIND_STRUCT || kind == BUSTER_TYPE_KIND_UNION)))
    {
        rare = abi_finish_rare(abi, table, index, rare, own_alignment_log2);
    }
    abi->storage[index] = (uint8_t)((abi->storage[index] & ~BUSTER_ABI_STORAGE_FALLBACK_I32) |
                                   ((aggregate || illegal_vector) && size >= 3 && size <= 4 ? BUSTER_ABI_STORAGE_FALLBACK_I32 : 0));
    abi->stack_bytes[index] = rare.slot > UINT32_MAX ? UINT32_MAX : (uint32_t)rare.slot;
    abi->pass[index] = rare.pass;
    abi->transparent[index] = kind == BUSTER_TYPE_KIND_UNION ? abi_finish_transparent(abi, table, index) : 0;
}

// What follows from a type's row and what it is (the fold's finishing step for the types it doesn't fold or whose
// members' parts it doesn't reduce): its storage and layout from its members', elements' or
// base's, then the rest.
static void abi_finish(AbiTable* abi, const TypeTable* table, uint32_t index)
{
    abi->storage[index] = abi_storage(abi, table, index);
    // Only a type of 16 bytes or less reads its layout, and its members' and elements' (a larger type is MEMORY or one
    // vector, and so is any type it is in; an array of no elements reads none).
    abi->layout[index] = table->types.size[index] <= BUSTER_ABI_REGISTER_BYTES ? abi_layout(abi, table, index) : 0;
    abi_finish_passing(abi, table, index);
}

// An ALIGNED type passes as its base: clang's canonical types have no typedefs. Its row, pass bits and the rest are its
// base's.
static void abi_copy(AbiTable* abi, const TypeTable* table, uint32_t index)
{
    const uint32_t base = table->types.base[index] >> BUSTER_TYPE_INDEX_SHIFT;
    memcpy(abi->rows + (uint64_t)index * BUSTER_ABI_ROW_BYTES, abi->rows + (uint64_t)base * BUSTER_ABI_ROW_BYTES, BUSTER_ABI_ROW_BYTES);
    abi->pass[index] = abi->pass[base];
    abi->stack_bytes[index] = abi->stack_bytes[base];
    abi->alignment_log2[index] = abi->alignment_log2[base];
    abi->storage[index] = abi->storage[base];
    abi->layout[index] = abi->layout[base];
    abi->results[index] = abi->results[base];
    abi->transparent[index] = abi->transparent[base];
}

// ---------------------------------------------------------------------------------------------------------------------
// The vector classification: records and arrays folded four at a time, one per 128-bit lane of a ZMM register (the
// lane's 16 bytes are the type's 16 offsets), a member of each per step.
//
// Each step of a group of four types builds each lane's entry for its member or element (its classes at each offset of
// the type: its own type's row shifted by its offset, MEMORY where it would be misaligned; a bit-field's from where it
// starts and ends, NOTHING for an unnamed one; clang's rules for a record or an array, 16 offsets at once) into its
// 128-bit lane of a ZMM register. The types of a window are sorted by how many entries they fold so that a group's
// lanes end together; a lane that ends earlier merges NOTHING, which changes nothing. For a type of 16 bytes or less,
// the only kind whose storage and layout passing reads, the lane's walk also reduces each member's or element's part,
// what it adds to the type's LLVM type (abi_member_part, abi_element_part: an OR, and for a union's storage member an
// unsigned max), as it makes the entries, and makes the type's storage and layout from them (abi_finish_parts). The
// kernel merges each step (two vpermb of the merge table), post-merges every lane, and stores the four rows. Records
// and arrays whose rows need no fold (larger than 64 bytes, with a flexible array member, wider than the target's
// vectors) get theirs directly. Nothing takes memory but the stack.

// A type the kernel folds: its index, how many entries it folds (members, or elements), the offsets it can't be at (a
// bit per offset: past offset 0 the enclosing aggregate would pass 16 bytes, and an array's misaligned ones), whether
// it is larger than 16 bytes (post-merge then wants SSE, SSEUP at offset 0), and whether the fold reduces its parts.
typedef struct AbiFold AbiFold;
struct AbiFold
{
    uint32_t index;
    uint32_t steps;
    uint16_t memory;
    bool big;
    bool parts;
};

#define BUSTER_ABI_FOLD_LANES 4
#define BUSTER_ABI_FOLD_EMPTY UINT32_MAX
// The counting sort's buckets: types folding more entries than this share the last one.
#define BUSTER_ABI_FOLD_BUCKETS 64
// The types abi_classify sorts and folds at a time, on its stack.
#define BUSTER_ABI_FOLD_WINDOW 256

// A member's or an element's part: what it adds to its type's LLVM type (AbiTable.storage and .layout), two words that
// the fold reduces along the type's members or elements and abi_finish_parts makes the type's storage and layout:
//   - layout: in a struct or an array, the scalars it puts at the even offsets (bits 0 to 31, as AbiTable.layout has
//     them: a member's type's where the member is, an element's where the element is, a bit-field's access unit's
//     integer at the unit's offset, which the unit's every bit-field puts), and in a struct the bytes its storage
//     covers (bits 48 to 63: the rest of the struct's first 16 bytes is padding, i8s, and so is a unit of bytes); in
//     any, its data bytes (bits 32 to 47). ORed.
//   - storage: in a struct, bit 32 plus the log2 of its storage's alignment (the highest is the struct's), PACKED if it
//     is off that alignment (determinePacked) and I128 if it is the first member at offset 0 with bytes and its storage
//     is an i128 (a bit-field's storage its access unit's, abi_bit_field_unit). ORed. In a union, the member as a
//     candidate for its storage member: its storage's alignment (bits 60 to 63) and bytes (55 to 59), the steps left
//     after it (33 to 54, so that the first of equals is the largest), KEY_I128 if its storage is an i128 of some
//     bytes, and its scalars (0 to 31): the largest, unsigned, is the member lowerUnion stores the union as
//     (abi_union_storage_member's).
//   - NONEMPTY and INEXACT, in a struct's storage word and in a union's layout word (whose bits past 47 a union doesn't
//     use): the member isn't one clang's layout counts empty, a zero-width bit-field or of an EMPTY record's type, and
//     its storage is INEXACT. ORed: a record without a NONEMPTY member is EMPTY, and one with an INEXACT member is
//     INEXACT.
// A zero-width bit-field adds nothing.
typedef struct AbiPart AbiPart;
struct AbiPart
{
    uint64_t layout;
    uint64_t storage;
};

#define BUSTER_ABI_PART_COVERED_SHIFT 48
#define BUSTER_ABI_PART_ALIGNMENT_SHIFT 32
#define BUSTER_ABI_PART_PACKED (1ull << 48)
#define BUSTER_ABI_PART_I128 (1ull << 49)
#define BUSTER_ABI_PART_NONEMPTY (1ull << 50)
#define BUSTER_ABI_PART_INEXACT (1ull << 51)
#define BUSTER_ABI_PART_KEY_ALIGNMENT_SHIFT 60
#define BUSTER_ABI_PART_KEY_BYTES_SHIFT 55
#define BUSTER_ABI_PART_KEY_STEPS_SHIFT 33
#define BUSTER_ABI_PART_KEY_I128 (1ull << 32)
// The steps a union's keys count down from: a union of more members is finished by abi_storage and abi_layout instead.
#define BUSTER_ABI_PART_STEPS 0x3fffffu
#define BUSTER_ABI_PART_LEAVES 0xffffffffull

// A struct's state along its members, which the fold keeps: the access unit its bit-fields are in
// (abi_bit_field_unit's, whose end is the struct's first member until there is one), from its size and members' end,
// and whether a member at offset 0 with bytes came (only the first's i128 counts).
typedef struct AbiPartState AbiPartState;
struct AbiPartState
{
    AbiUnit unit;
    uint64_t size;
    uint32_t end;
    bool found;
};

// A member's part, for a record of 16 bytes or less: abi_member_storage's, abi_union_storage_member's, abi_storage's
// and abi_layout's rules for this member alone, `step` its place among the record's members.
static AbiPart abi_member_part(const AbiTable* abi, const TypeTable* table, uint32_t member, uint32_t step, bool in_union, AbiPartState* state)
{
    const TypeId type = table->members.type[member];
    const uint32_t index = type >> BUSTER_TYPE_INDEX_SHIFT;
    const uint64_t type_bytes = table->types.size[abi_resolved_index(table, type)];
    const uint64_t offset = table->members.offset[member];
    const uint64_t width = table->members.bit_width[member];
    const bool bit_field = (table->members.flags[member] & BUSTER_TYPE_MEMBER_BIT_FIELD) != 0;
    const bool counts = !bit_field || width != 0;
    const uint64_t first = offset >> 3;
    const uint64_t type_bits = type_bytes * 8;
    // A union's bit-field is stored as an integer of its width, at most its type's bits, rounded up to bytes, at 0.
    const uint64_t bits = ((width < type_bits ? width : type_bits) + 7) & ~(uint64_t)7;
    const uint32_t integer_log2 = bits <= 8 ? 0 : bits <= 16 ? 1 : bits <= 32 ? 2 : bits <= 64 ? 3 : 4;
    // A struct's bit-field is stored in its access unit, which the bit-fields after the unit's first share.
    const bool in_unit = !in_union && bit_field && width != 0;
    if (in_unit && member >= state->unit.end)
    {
        state->unit = abi_bit_field_unit(abi, table, member, state->end, state->size);
    }
    const AbiUnit unit = state->unit;
    const uint64_t place = !bit_field ? first : in_union ? 0 : unit.offset;
    const uint64_t bytes = !bit_field ? type_bytes : in_union ? 1ull << integer_log2 : unit.bytes;
    const uint64_t layout = abi->layout[index];
    // A unit of bytes puts no scalar and covers none: its bytes are i8s, as padding's are (abi_unit_leaves).
    const bool clipped = in_unit && unit.clipped;
    const uint64_t source = !bit_field ? layout & BUSTER_ABI_PART_LEAVES : clipped ? 0 : abi_integer_leaf(bytes);
    const bool slotted = place < 16 && (place & 1) == 0;
    const uint64_t placed = slotted ? (source << (place * 2)) & BUSTER_ABI_PART_LEAVES : 0;
    const uint64_t data = bit_field ? abi_bit_field_data(offset, type_bytes) : abi_layout_at(layout, first) & ~BUSTER_ABI_PART_LEAVES;
    const uint64_t leaves = counts && !in_union ? placed : 0;
    const uint64_t covered = in_union || clipped ? 0 : abi_layout_bytes(place, bytes) << (BUSTER_ABI_PART_COVERED_SHIFT - BUSTER_ABI_LAYOUT_DATA_SHIFT);
    // Its storage, as abi_member_storage has it, and a struct's bit-field's its unit's.
    const uint8_t own = abi->storage[index];
    const uint8_t bit_field_storage = in_union ? (uint8_t)(integer_log2 | (bits == 128 ? BUSTER_ABI_STORAGE_I128 : 0)) : unit.storage;
    const uint8_t storage = bit_field ? bit_field_storage : own;
    const bool nonempty = counts && (bit_field || (own & BUSTER_ABI_STORAGE_EMPTY) == 0);
    const uint32_t alignment = storage & BUSTER_ABI_STORAGE_ALIGNMENT;
    const bool i128 = (storage & BUSTER_ABI_STORAGE_I128) != 0;
    const bool at_start = counts && offset == 0 && bytes != 0;
    const bool first_at_start = at_start && !state->found;
    state->found = state->found || at_start;
    const bool off = (!bit_field || in_unit) && (place & ((1ull << alignment) - 1)) != 0;
    const uint64_t struct_storage = 1ull << (BUSTER_ABI_PART_ALIGNMENT_SHIFT + alignment) | (off ? BUSTER_ABI_PART_PACKED : 0) |
                                    (first_at_start && i128 ? BUSTER_ABI_PART_I128 : 0);
    const uint64_t key = (uint64_t)alignment << BUSTER_ABI_PART_KEY_ALIGNMENT_SHIFT | (bytes < 31 ? bytes : 31) << BUSTER_ABI_PART_KEY_BYTES_SHIFT |
                         (uint64_t)(BUSTER_ABI_PART_STEPS - step) << BUSTER_ABI_PART_KEY_STEPS_SHIFT | (bytes != 0 && i128 ? BUSTER_ABI_PART_KEY_I128 : 0) | placed;
    // INEXACT from its type: a bit-field's integer, a union's or its unit's, is exact.
    const bool inexact = !bit_field && (own & BUSTER_ABI_STORAGE_INEXACT) != 0;
    const uint64_t flags = (nonempty ? BUSTER_ABI_PART_NONEMPTY : 0) | (inexact ? BUSTER_ABI_PART_INEXACT : 0);
    const AbiPart result = {
        .layout = (counts ? leaves | data | covered : 0) | (in_union ? flags : 0),
        .storage = !counts ? 0 : in_union ? key : struct_storage | flags,
    };
    return result;
}

// An element's part: its layout at its offset, as abi_layout takes it (an aligned typedef's element of its base's size).
static AbiPart abi_element_part(uint64_t layout, uint64_t element_size, uint64_t element)
{
    const AbiPart result = {
        .layout = element_size != 0 ? abi_layout_at(layout, element * element_size) : 0,
        .storage = 0,
    };
    return result;
}

// A folded type's storage and layout from its reduced parts: abi_storage's and abi_layout's for a type of 16 bytes or
// less. A struct is aligned to its members' largest alignment and a union to its storage member's, unless a member is
// off its own or the size isn't a multiple of it; a union's scalars, the bytes it covers and its i128 are its storage
// member's (its key's); a record without a NONEMPTY member is EMPTY, and one with an INEXACT member INEXACT; an i8 is at
// each even offset of the padding; and an array takes its element's storage.
static void abi_finish_parts(AbiTable* abi, const TypeTable* table, uint32_t index, uint64_t layout_part, uint64_t storage_part)
{
    const uint8_t kind = table->types.kind[index];
    const uint64_t size = table->types.size[index];
    const bool in_union = kind == BUSTER_TYPE_KIND_UNION;
    const uint32_t alignments = (uint32_t)(storage_part >> BUSTER_ABI_PART_ALIGNMENT_SHIFT) & 0xffffu;
    const uint32_t largest = in_union ? (uint32_t)(storage_part >> BUSTER_ABI_PART_KEY_ALIGNMENT_SHIFT) : 31 - (uint32_t)__builtin_clz(alignments | 1);
    const bool i128 = (storage_part & (in_union ? BUSTER_ABI_PART_KEY_I128 : BUSTER_ABI_PART_I128)) != 0;
    const bool packed = (!in_union && (storage_part & BUSTER_ABI_PART_PACKED) != 0) || (size & ((1ull << largest) - 1)) != 0;
    const uint64_t stored_bytes = storage_part >> BUSTER_ABI_PART_KEY_BYTES_SHIFT & 31;
    const uint64_t covered = in_union ? abi_layout_bytes(0, stored_bytes) >> BUSTER_ABI_LAYOUT_DATA_SHIFT : layout_part >> BUSTER_ABI_PART_COVERED_SHIFT;
    const uint64_t leaves = (in_union ? storage_part : layout_part) & BUSTER_ABI_PART_LEAVES;
    const uint64_t holes = ~covered & ((1ull << (size < 16 ? size : 16)) - 1);
    // Each even offset's bit of the holes to its scalar's nibble, as BUSTER_ABI_LEAF_I8.
    const uint64_t padding = _pdep_u32(_pext_u32((uint32_t)holes, 0x5555u), 0x11111111u);
    const uint64_t flags = in_union ? layout_part : storage_part;
    const bool empty = (flags & BUSTER_ABI_PART_NONEMPTY) == 0;
    const bool inexact = (flags & BUSTER_ABI_PART_INEXACT) != 0;
    uint8_t storage = (uint8_t)((packed ? 0 : largest) | (i128 ? BUSTER_ABI_STORAGE_I128 : 0) | (empty ? BUSTER_ABI_STORAGE_EMPTY : 0) |
                                (inexact ? BUSTER_ABI_STORAGE_INEXACT : 0));
    uint64_t layout = leaves | padding | (layout_part & (0xffffull << BUSTER_ABI_LAYOUT_DATA_SHIFT));
    if (kind == BUSTER_TYPE_KIND_ARRAY)
    {
        storage = abi_storage(abi, table, index);
        layout = layout_part & ~(0xffffull << BUSTER_ABI_PART_COVERED_SHIFT);
    }
    abi->storage[index] = storage;
    abi->layout[index] = layout;
}

static __m128i abi_lane_offsets(void)
{
    return _mm_setr_epi8(0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15);
}

// The offsets o (0 to 15) at which o + shift is a multiple of 2^alignment_log2, for shifts below 16: alignments of 32
// bytes and more leave only o + shift == 0.
static __mmask16 abi_aligned_lanes(uint64_t shift, uint32_t alignment_log2)
{
    const uint32_t mask = alignment_log2 >= 7 ? 127u : (1u << alignment_log2) - 1;
    return _mm_testn_epi8_mask(_mm_add_epi8(abi_lane_offsets(), _mm_set1_epi8((char)shift)), _mm_set1_epi8((char)mask));
}

// The offsets a type of `size` bytes can be at: 0, and those that leave the enclosing aggregate at most 16 bytes.
static __mmask16 abi_possible_lanes(uint64_t size)
{
    const uint64_t room = size < BUSTER_ABI_ROW_BYTES ? BUSTER_ABI_ROW_BYTES - size : 0;
    return (__mmask16)(_mm_cmple_epu8_mask(abi_lane_offsets(), _mm_set1_epi8((char)room)) | 1);
}

// A type's row as seen from `shift` bytes into an enclosing type: lane o holds the type's classes at offset o + shift,
// taken modulo 16. Only the lanes the enclosing type can be at count, where o + shift is below 16 for a member with a
// size; a member of no size can end the enclosing type, at 16, where it has its classes at 0 (its members' alignments,
// which decide them, divide 16 once the member's own does, which the enclosing type checks).
static __m128i abi_shifted_row(const AbiTable* abi, uint32_t index, uint64_t shift)
{
    const __m128i row = _mm_load_si128((const __m128i*)(abi->rows + (uint64_t)index * BUSTER_ABI_ROW_BYTES));
    const __m128i positions = _mm_and_si128(_mm_add_epi8(abi_lane_offsets(), _mm_set1_epi8((char)shift)), _mm_set1_epi8(BUSTER_ABI_ROW_BYTES - 1));
    return _mm_shuffle_epi8(row, positions);
}

// A record member's entry: abi_record_entry's rules for one member, at the 16 offsets.
static __m128i abi_member_entry(const AbiTable* abi, const TypeTable* table, uint64_t size, bool is_union, uint32_t member)
{
    const TypeId type = table->members.type[member];
    const uint32_t index = type >> BUSTER_TYPE_INDEX_SHIFT;
    const bool bit_field = (table->members.flags[member] & BUSTER_TYPE_MEMBER_BIT_FIELD) != 0;
    const uint64_t member_size = table->types.size[abi_resolved_index(table, type)];
    const uint64_t start = table->members.offset[member];
    __m128i result = _mm_set1_epi8((char)BUSTER_ABI_IN_MEMORY);
    if (size > BUSTER_ABI_REGISTER_BYTES && ((!is_union && size != member_size) || size > abi->vector_bytes))
    {
    }
    else if (bit_field)
    {
        // Offsets below low_end start the bit-field in the low eightbyte; from high_start on, it ends in the high one.
        const uint64_t last = start + table->members.bit_width[member] - 1;
        const uint64_t low_end = start >= 64 ? 0 : (64 - start + 7) / 8;
        const uint64_t high_start = last >= 64 ? 0 : (64 - last + 7) / 8;
        const __mmask16 low = _mm_cmplt_epu8_mask(abi_lane_offsets(), _mm_set1_epi8((char)low_end));
        const __mmask16 high = _mm_cmpge_epu8_mask(abi_lane_offsets(), _mm_set1_epi8((char)high_start));
        const __m128i low_classes = _mm_mask_blend_epi8(low, _mm_set1_epi8(BUSTER_ABI_NO_CLASS), _mm_set1_epi8(BUSTER_ABI_INTEGER));
        const __m128i high_classes = _mm_mask_blend_epi8(high, _mm_set1_epi8(BUSTER_ABI_NO_CLASS << 4), _mm_set1_epi8(BUSTER_ABI_INTEGER << 4));
        result = _mm_or_si128(low_classes, high_classes);
    }
    else
    {
        // At offset 16 - shift, a member of no size ends the enclosing aggregate: see abi_member_row_at.
        const uint64_t shift = start / 8;
        const bool end_misaligned = member_size == 0 && shift != 0 && (abi->pass[index] & BUSTER_ABI_PASS_END_MEMORY) != 0;
        const __mmask16 misaligned_end = end_misaligned ? (__mmask16)(1u << (BUSTER_ABI_ROW_BYTES - shift)) : 0;
        result = _mm_mask_blend_epi8(abi_aligned_lanes(shift, abi->alignment_log2[index]) & (__mmask16)~misaligned_end, result, abi_shifted_row(abi, index, shift));
    }
    return result;
}

// A folded type's walk along its steps, a step at a time in its lane of the group: where its entries come from (a
// record's members from `first`, or an array's element, its layout and size) and, for a type whose parts the fold
// reduces, the parts so far and a struct's state along its members. An unused lane takes no steps.
typedef struct AbiFoldLane AbiFoldLane;
struct AbiFoldLane
{
    AbiPartState state;
    uint64_t layout_part;
    uint64_t storage_part;
    uint64_t element_layout;
    uint64_t element_size;
    uint32_t index;
    uint32_t steps;
    uint32_t first;
    uint32_t element;
    bool array;
    bool is_union;
    bool parts;
};

static AbiFoldLane abi_fold_lane(const AbiTable* abi, const TypeTable* table, const AbiFold* fold)
{
    const uint32_t index = fold->index;
    const uint8_t kind = table->types.kind[index];
    const bool array = kind == BUSTER_TYPE_KIND_ARRAY;
    const uint32_t tag = table->types.index[index];
    const uint32_t first = array ? 0 : table->tags.member_begin[tag];
    const uint32_t element = array ? table->types.base[index] >> BUSTER_TYPE_INDEX_SHIFT : 0;
    const AbiFoldLane result = {
        .state = {
            .unit = {
                .offset = 0,
                .bytes = 0,
                .end = first,
                .storage = 0,
                .clipped = false,
            },
            .size = table->types.size[index],
            .end = first + fold->steps,
            .found = false,
        },
        .layout_part = 0,
        .storage_part = 0,
        .element_layout = array ? abi->layout[element] : 0,
        .element_size = array ? table->types.size[abi_resolved_index(table, table->types.base[index])] : 0,
        .index = index,
        .steps = fold->steps,
        .first = first,
        .element = element,
        .array = array,
        .is_union = kind == BUSTER_TYPE_KIND_UNION,
        .parts = fold->parts,
    };
    return result;
}

static AbiFoldLane abi_fold_lane_empty(void)
{
    AbiFoldLane result;
    memset(&result, 0, sizeof(result));
    result.index = BUSTER_ABI_FOLD_EMPTY;
    return result;
}

// A lane's entry at `step` (its classes at each offset of the type: an element's row shifted by where it is, or a
// member's entry, NOTHING for an unnamed bit-field and past the lane's steps), reducing its part as it goes.
static __m128i abi_fold_entry(const AbiTable* abi, const TypeTable* table, AbiFoldLane* lane, uint32_t step)
{
    __m128i result = _mm_set1_epi8((char)BUSTER_ABI_NOTHING);
    if (step < lane->steps && lane->array)
    {
        result = abi_shifted_row(abi, lane->element, step * lane->element_size);
        lane->layout_part |= lane->parts ? abi_element_part(lane->element_layout, lane->element_size, step).layout : 0;
    }
    else if (step < lane->steps)
    {
        const uint32_t member = lane->first + step;
        const bool unnamed_bit_field = (table->members.flags[member] & BUSTER_TYPE_MEMBER_BIT_FIELD) != 0 && table->members.name[member] == 0;
        const __m128i entry = abi_member_entry(abi, table, lane->state.size, lane->is_union, member);
        result = _mm_mask_mov_epi8(entry, unnamed_bit_field ? (__mmask16)0xffff : 0, result);
        if (lane->parts)
        {
            const AbiPart part = abi_member_part(abi, table, member, step, lane->is_union, &lane->state);
            lane->layout_part |= part.layout;
            lane->storage_part = !lane->is_union ? lane->storage_part | part.storage : part.storage > lane->storage_part ? part.storage : lane->storage_part;
        }
    }
    return result;
}

// clang's merge in every byte: the merge table indexed by the accumulated class in bits 3 to 5 and the field's in bits 0
// to 2 (vpermb reads an index's low 6 bits only, so what lies above them doesn't matter), for each half.
static __m512i abi_merge_vector(__m512i merge, __m512i accumulated, __m512i field)
{
    const __m512i accumulated_bits = _mm512_set1_epi8(0x38);
    // 0xe4: the third operand's bits choose the first's, the rest the second's.
    const __m512i low_index = _mm512_ternarylogic_epi32(_mm512_slli_epi16(accumulated, 3), field, accumulated_bits, 0xe4);
    const __m512i high_index = _mm512_ternarylogic_epi32(_mm512_srli_epi16(accumulated, 1), _mm512_srli_epi16(field, 4), accumulated_bits, 0xe4);
    const __m512i low = _mm512_permutexvar_epi8(low_index, merge);
    const __m512i high = _mm512_permutexvar_epi8(high_index, merge);
    return _mm512_or_si512(low, _mm512_slli_epi16(high, 4));
}

// abi_post_merge in every byte, `big` (bytes of offset 0 of types larger than 16 bytes) wanting SSE, SSEUP, and
// `memory` forcing MEMORY.
static __m512i abi_post_merge_vector(__m512i classes, __mmask64 big, __mmask64 memory)
{
    const __m512i low = _mm512_and_si512(classes, _mm512_set1_epi8(7));
    const __m512i high = _mm512_and_si512(_mm512_srli_epi16(classes, 4), _mm512_set1_epi8(7));
    const __mmask64 low_sse = _mm512_cmpeq_epi8_mask(low, _mm512_set1_epi8(BUSTER_ABI_SSE));
    const __mmask64 high_sseup = _mm512_cmpeq_epi8_mask(high, _mm512_set1_epi8(BUSTER_ABI_SSEUP));
    const __mmask64 lone_x87up = _mm512_cmpeq_epi8_mask(high, _mm512_set1_epi8(BUSTER_ABI_X87UP)) & ~_mm512_cmpeq_epi8_mask(low, _mm512_set1_epi8(BUSTER_ABI_X87));
    const __mmask64 in_memory = _mm512_cmpeq_epi8_mask(low, _mm512_set1_epi8(BUSTER_ABI_MEMORY)) | _mm512_cmpeq_epi8_mask(high, _mm512_set1_epi8(BUSTER_ABI_MEMORY)) |
                                lone_x87up | (big & ~(low_sse & high_sseup)) | memory;
    const __m512i lone_sseup = _mm512_mask_mov_epi8(classes, high_sseup & ~low_sse, _mm512_or_si512(low, _mm512_set1_epi8(BUSTER_ABI_SSE << 4)));
    return _mm512_mask_mov_epi8(lone_sseup, in_memory, _mm512_set1_epi8((char)BUSTER_ABI_IN_MEMORY));
}

// Folds a group of `used` types (up to four, from `folds`): each step's four entries, built in their lanes of a ZMM
// register, merged into the accumulated classes; then the rows post-merged and stored, and each type finished.
static void abi_fold_group(AbiTable* abi, const TypeTable* table, __m512i merge, const AbiFold* folds, uint32_t used)
{
    AbiFoldLane lanes[BUSTER_ABI_FOLD_LANES];
    uint32_t steps = 0;
    uint64_t memory = 0;
    uint64_t big = 0;
    for (uint32_t lane = 0; lane < BUSTER_ABI_FOLD_LANES; lane += 1)
    {
        lanes[lane] = lane < used ? abi_fold_lane(abi, table, &folds[lane]) : abi_fold_lane_empty();
        steps = lanes[lane].steps > steps ? lanes[lane].steps : steps;
        memory |= lane < used ? (uint64_t)folds[lane].memory << (lane * BUSTER_ABI_ROW_BYTES) : 0;
        big |= lane < used ? (uint64_t)folds[lane].big << (lane * BUSTER_ABI_ROW_BYTES) : 0;
    }
    __m512i accumulated = _mm512_set1_epi8((char)BUSTER_ABI_NOTHING);
    for (uint32_t step = 0; step < steps; step += 1)
    {
        __m512i block = _mm512_castsi128_si512(abi_fold_entry(abi, table, &lanes[0], step));
        block = _mm512_inserti32x4(block, abi_fold_entry(abi, table, &lanes[1], step), 1);
        block = _mm512_inserti32x4(block, abi_fold_entry(abi, table, &lanes[2], step), 2);
        block = _mm512_inserti32x4(block, abi_fold_entry(abi, table, &lanes[3], step), 3);
        accumulated = abi_merge_vector(merge, accumulated, block);
    }
    _Alignas(64) uint8_t rows[BUSTER_ABI_FOLD_LANES * BUSTER_ABI_ROW_BYTES];
    _mm512_store_si512((void*)rows, abi_post_merge_vector(accumulated, big, memory));
    for (uint32_t lane = 0; lane < used; lane += 1)
    {
        const AbiFoldLane* done = &lanes[lane];
        memcpy(abi->rows + (uint64_t)done->index * BUSTER_ABI_ROW_BYTES, rows + lane * BUSTER_ABI_ROW_BYTES, BUSTER_ABI_ROW_BYTES);
        if (done->parts)
        {
            abi_finish_parts(abi, table, done->index, done->layout_part, done->storage_part);
            abi_finish_passing(abi, table, done->index);
        }
        else
        {
            abi_finish(abi, table, done->index);
        }
    }
}

// Folds a window of types: sorted by their steps (a counting sort), so that a group's lanes end together, and folded
// four at a time.
static void abi_fold_window(AbiTable* abi, const TypeTable* table, const AbiFold* folds, uint32_t count)
{
    AbiFold sorted[BUSTER_ABI_FOLD_WINDOW];
    // The prefix sums only up to the last bucket in use.
    uint32_t starts[BUSTER_ABI_FOLD_BUCKETS + 1] = { 0 };
    uint32_t used = 0;
    for (uint32_t f = 0; f < count; f += 1)
    {
        const uint32_t bucket = folds[f].steps < BUSTER_ABI_FOLD_BUCKETS ? folds[f].steps : BUSTER_ABI_FOLD_BUCKETS - 1;
        starts[bucket + 1] += 1;
        used = bucket + 1 > used ? bucket + 1 : used;
    }
    for (uint32_t b = 0; b < used; b += 1)
    {
        starts[b + 1] += starts[b];
    }
    for (uint32_t f = 0; f < count; f += 1)
    {
        const uint32_t bucket = folds[f].steps < BUSTER_ABI_FOLD_BUCKETS ? folds[f].steps : BUSTER_ABI_FOLD_BUCKETS - 1;
        sorted[starts[bucket]] = folds[f];
        starts[bucket] += 1;
    }
    const __m512i merge = _mm512_load_si512((const void*)abi->merge);
    for (uint32_t first = 0; first < count; first += BUSTER_ABI_FOLD_LANES)
    {
        const uint32_t left = count - first;
        abi_fold_group(abi, table, merge, sorted + first, left < BUSTER_ABI_FOLD_LANES ? left : BUSTER_ABI_FOLD_LANES);
    }
}

static void abi_store_row(AbiTable* abi, uint32_t index, __m128i row)
{
    _mm_store_si128((__m128i*)(abi->rows + (uint64_t)index * BUSTER_ABI_ROW_BYTES), row);
}

// Classifies a level of types, whose members, elements and bases are classified (see abi_classify_all): an ALIGNED
// one copied from its base, a simple one from what it is, a record or an array whose row needs no fold directly, and
// the rest folded, a window of them at a time. It needs no memory but its stack.
static void abi_classify(AbiTable* abi, const TypeTable* table, const TypeId* types, uint32_t count)
{
    AbiFold folds[BUSTER_ABI_FOLD_WINDOW];
    uint32_t fold_count = 0;
    for (uint32_t i = 0; i < count; i += 1)
    {
        const uint32_t index = types[i] >> BUSTER_TYPE_INDEX_SHIFT;
        const uint8_t kind = table->types.kind[index];
        const uint64_t size = table->types.size[index];
        if (kind == BUSTER_TYPE_KIND_ALIGNED || kind == BUSTER_TYPE_KIND_QUALIFIED)
        {
            abi_copy(abi, table, index);
        }
        else if (kind == BUSTER_TYPE_KIND_STRUCT || kind == BUSTER_TYPE_KIND_UNION)
        {
            const bool flexible = (table->types.flags[index] & BUSTER_TYPE_FLAG_FLEXIBLE) != 0;
            if (flexible)
            {
                abi_store_row(abi, index, _mm_set1_epi8((char)BUSTER_ABI_IN_MEMORY));
                abi_finish(abi, table, index);
            }
            else if (size > BUSTER_ABI_MAX_CLASSIFIED_BYTES || (size > BUSTER_ABI_REGISTER_BYTES && size > abi->vector_bytes))
            {
                abi_store_row(abi, index, _mm_set1_epi8((char)BUSTER_ABI_IN_MEMORY));
                abi_finish(abi, table, index);
            }
            else
            {
                // A member a step, an unnamed bit-field's entry NOTHING; the parts of a record of 16 bytes or less (but a
                // union of more members than its keys count, which abi_finish takes).
                const uint32_t steps = table->tags.member_count[table->types.index[index]];
                const bool parts = size <= BUSTER_ABI_REGISTER_BYTES && (kind == BUSTER_TYPE_KIND_STRUCT || steps <= BUSTER_ABI_PART_STEPS);
                folds[fold_count] = (AbiFold){
                    .index = index,
                    .steps = steps,
                    .memory = (uint16_t)~abi_possible_lanes(size),
                    .big = size > BUSTER_ABI_REGISTER_BYTES,
                    .parts = parts,
                };
                fold_count += 1;
            }
        }
        else if (kind == BUSTER_TYPE_KIND_ARRAY)
        {
            const TypeId element = table->types.base[index];
            const uint64_t element_size = table->types.size[abi_resolved_index(table, element)];
            const __mmask16 aligned = abi_aligned_lanes(0, abi_alignment_bytes_log2(table, element));
            if (size > BUSTER_ABI_MAX_CLASSIFIED_BYTES)
            {
                abi_store_row(abi, index, _mm_set1_epi8((char)BUSTER_ABI_IN_MEMORY));
                abi_finish(abi, table, index);
            }
            else if (size > BUSTER_ABI_REGISTER_BYTES && (size != element_size || size > abi->vector_bytes))
            {
                abi_store_row(abi, index, _mm_mask_mov_epi8(_mm_set1_epi8((char)BUSTER_ABI_IN_MEMORY), 1, _mm_set1_epi8((char)BUSTER_ABI_NOTHING)));
                abi_finish(abi, table, index);
            }
            else if (element_size == 0 && table->types.extent[index] != 0)
            {
                // Elements of no size, all at the array's offset: merging them gives one's classes (an empty record's
                // NOTHING, or MEMORY for one with a flexible array member), already post-merged.
                const __m128i element_row = _mm_load_si128((const __m128i*)(abi->rows + (uint64_t)(element >> BUSTER_TYPE_INDEX_SHIFT) * BUSTER_ABI_ROW_BYTES));
                abi_store_row(abi, index, _mm_mask_mov_epi8(_mm_set1_epi8((char)BUSTER_ABI_IN_MEMORY), aligned, element_row));
                abi_finish(abi, table, index);
            }
            else
            {
                const bool parts = size <= BUSTER_ABI_REGISTER_BYTES;
                folds[fold_count] = (AbiFold){
                    .index = index,
                    .steps = (uint32_t)table->types.extent[index],
                    .memory = (uint16_t)~(abi_possible_lanes(size) & aligned),
                    .big = size > BUSTER_ABI_REGISTER_BYTES,
                    .parts = parts,
                };
                fold_count += 1;
            }
        }
        else
        {
            abi_store_row(abi, index, abi_simple_row(abi_simple(abi, table, index)));
            abi_finish(abi, table, index);
        }
        if (fold_count == BUSTER_ABI_FOLD_WINDOW)
        {
            abi_fold_window(abi, table, folds, fold_count);
            fold_count = 0;
        }
    }
    abi_fold_window(abi, table, folds, fold_count);
}

// ---------------------------------------------------------------------------------------------------------------------
// The drivers

#include "buster/compiler/calling_convention_builtins.c"

static uint64_t abi_capacity_bytes(uint32_t types)
{
    const uint64_t count = types;
    return count * BUSTER_ABI_ROW_BYTES + count * sizeof(uint32_t) * 3 + count * 2 + count * sizeof(uint64_t) + count * sizeof(AbiReturn) + 8 * 64;
}

static bool abi_initialize_types(AbiTable* abi, Arena* arena, const TypeTable* table, uint32_t vector_bytes, uint32_t types)
{
    const uint64_t length = arena->length;
    const uint32_t capacity = types;
    abi->rows = arena_push(arena, (uint64_t)capacity * BUSTER_ABI_ROW_BYTES, 64);
    abi->pass = abi->rows != 0 ? arena_push(arena, (uint64_t)capacity * sizeof(uint32_t), 64) : 0;
    abi->stack_bytes = abi->pass != 0 ? arena_push(arena, (uint64_t)capacity * sizeof(uint32_t), 64) : 0;
    abi->alignment_log2 = abi->stack_bytes != 0 ? arena_push(arena, capacity, 64) : 0;
    abi->storage = abi->alignment_log2 != 0 ? arena_push(arena, capacity, 64) : 0;
    abi->layout = abi->storage != 0 ? arena_push(arena, (uint64_t)capacity * sizeof(uint64_t), 64) : 0;
    abi->results = abi->layout != 0 ? arena_push(arena, (uint64_t)capacity * sizeof(AbiReturn), 64) : 0;
    abi->transparent = abi->results != 0 ? arena_push(arena, (uint64_t)capacity * sizeof(uint32_t), 64) : 0;
    abi->capacity = capacity;
    abi->vector_bytes = vector_bytes;
    abi->larger = 0;
    abi->rare = 0;
    const bool result = abi->transparent != 0 && (vector_bytes == 16 || vector_bytes == 32 || vector_bytes == 64) && types >= table->types.count &&
                        types <= BUSTER_TYPE_MAX_INDEX + 1u;
    if (result)
    {
        // TypeTable's builtin prefix is immutable, apart from plain-char mode. Reuse its complete ABI facts;
        // derived rows still belong to this table and are classified through the existing dependency scheduler.
        // A bounded caller may expose only a prefix, or reserve more rows than the current logical type count.
        const uint32_t builtins = table->types.count < BUSTER_TYPE_BUILTIN_COUNT ? table->types.count : BUSTER_TYPE_BUILTIN_COUNT;
        memcpy(abi->rows, abi_builtin_rows.rows, (uint64_t)builtins * BUSTER_ABI_ROW_BYTES);
        memcpy(abi->pass, abi_builtin_rows.pass, (uint64_t)builtins * sizeof(*abi->pass));
        memcpy(abi->stack_bytes, abi_builtin_rows.stack_bytes, (uint64_t)builtins * sizeof(*abi->stack_bytes));
        memcpy(abi->alignment_log2, abi_builtin_rows.alignment_log2, builtins);
        memcpy(abi->storage, abi_builtin_rows.storage, builtins);
        memcpy(abi->layout, abi_builtin_rows.layout, (uint64_t)builtins * sizeof(*abi->layout));
        memcpy(abi->results, abi_builtin_rows.results, (uint64_t)builtins * sizeof(*abi->results));
        memcpy(abi->merge, abi_builtin_rows.merge, sizeof(abi->merge));
        memset(abi->pass + builtins, 0, (uint64_t)(capacity - builtins) * sizeof(*abi->pass));
        memset(abi->transparent, 0, (uint64_t)capacity * sizeof(*abi->transparent));
        memset(abi->storage + builtins, 0, capacity - builtins);
        memset(abi->layout + builtins, 0, (uint64_t)(capacity - builtins) * sizeof(*abi->layout));
        const uint32_t character = BUSTER_TYPE_CHAR >> BUSTER_TYPE_INDEX_SHIFT;
        if (table->char_unsigned && character < builtins)
        {
            abi->pass[character] = (abi->pass[character] & ~(BUSTER_ABI_PASS_SIGN | BUSTER_ABI_PASS_ZERO)) | BUSTER_ABI_PASS_ZERO;
            abi->results[character].flags = (uint8_t)((abi->results[character].flags & ~(BUSTER_ABI_FLAG_SIGN | BUSTER_ABI_FLAG_ZERO)) | BUSTER_ABI_FLAG_ZERO);
        }
    }
    else
    {
        arena_pop_to(arena, length);
    }
    return result;
}

static bool abi_initialize(AbiTable* abi, Arena* arena, const TypeTable* table, uint32_t vector_bytes)
{
    return abi_initialize_types(abi, arena, table, vector_bytes, table->types.capacity);
}

// The kind of a type that can be classified (a complete object type, or void), ALIGNED looked through; NONE for another.
static uint8_t abi_classifiable_kind(const TypeTable* table, uint32_t index)
{
    const uint32_t resolved = abi_resolved_index(table, (TypeId)index << BUSTER_TYPE_INDEX_SHIFT);
    const uint8_t kind = table->types.kind[resolved];
    const bool object = kind != BUSTER_TYPE_KIND_NONE && kind != BUSTER_TYPE_KIND_FUNCTION && kind != BUSTER_TYPE_KIND_INCOMPLETE_ARRAY &&
                        kind != BUSTER_TYPE_KIND_VARIABLE_ARRAY;
    return object && (kind == BUSTER_TYPE_KIND_VOID || (table->types.flags[resolved] & BUSTER_TYPE_FLAG_COMPLETE) != 0) ? kind : BUSTER_TYPE_KIND_NONE;
}

// Whether a type can be classified.
static bool abi_classifiable(const TypeTable* table, uint32_t index)
{
    return abi_classifiable_kind(table, index) != BUSTER_TYPE_KIND_NONE;
}

static bool abi_is_classified(const AbiTable* abi, TypeId type)
{
    return (abi->pass[type >> BUSTER_TYPE_INDEX_SHIFT] & BUSTER_ABI_PASS_CLASSIFIED) != 0;
}

// Whether every type abi_wide_alignment reads for an array of no elements of `element` is classified: none but for a
// record larger than 16 bytes (abi_wide_record). Cold, as only such arrays get here.
__attribute__((cold, noinline)) static bool abi_wide_classified(const AbiTable* abi, const TypeTable* table, TypeId element)
{
    const uint32_t wide = abi_wide_record(table, element);
    return wide == 0 || (abi_wide_alignment(abi, table, wide) & BUSTER_ABI_WIDE_UNREADY) == 0;
}

// Whether a record's members are classified, but for a flexible array member, which is no complete type and is never
// classified, its element (the flexible array member is the last); and for a flexible record of no size, which takes
// its flexible array member's storage (abi_open_storage), what abi_wide_alignment reads for it.
__attribute__((cold, noinline)) static bool abi_members_classified(const AbiTable* abi, const TypeTable* table, uint32_t index)
{
    const bool flexible = (table->types.flags[index] & BUSTER_TYPE_FLAG_FLEXIBLE) != 0;
    const uint32_t tag = table->types.index[index];
    const uint32_t begin = table->tags.member_begin[tag];
    const uint32_t fixed = begin + table->tags.member_count[tag] - (flexible ? 1 : 0);
    bool result = true;
    for (uint32_t member = begin; result && member < fixed; member += 1)
    {
        result = abi_is_classified(abi, table->members.type[member]);
    }
    if (result && flexible)
    {
        const TypeId element = table->types.base[abi_resolved_index(table, table->members.type[fixed])];
        result = abi_is_classified(abi, element) && (table->types.size[index] != 0 || abi_wide_classified(abi, table, element));
    }
    return result;
}

// Whether what a type is finished from is classified: an ALIGNED type's base, an array's element, an _Atomic type's
// value, whose storage and layout it takes, a record's members; and for an array of no elements of a record larger than
// 16 bytes (a zero-length array, or a flexible array member), every type whose storage abi_wide_alignment reads. A
// record whose row doesn't depend on its members (larger than 64 bytes, or with a flexible array member) waits for them
// only when `all`, for a LARGER member, which makes its copy LARGER (abi_copy_bytes): only a table with an _Atomic of a
// type of no size, the root of every LARGER type, has one (abi_classify_levels), and waiting would add a level for
// every nesting of records; but a flexible one of no size always waits, as an _Atomic of it takes its alignment as its
// size. A transparent union always waits for its first member's passing facts, even when its own row is already
// known to be MEMORY. Each is complete when the type is, so no type waits forever. The rare cases are out of line, which keeps this
// small enough for clang to inline into abi_classify_scan.
static bool abi_dependencies_classified(const AbiTable* abi, const TypeTable* table, uint32_t index, bool all)
{
    const uint8_t kind = table->types.kind[index];
    const bool record = kind == BUSTER_TYPE_KIND_STRUCT || kind == BUSTER_TYPE_KIND_UNION;
    bool result = true;
    if (kind == BUSTER_TYPE_KIND_ALIGNED || kind == BUSTER_TYPE_KIND_QUALIFIED || kind == BUSTER_TYPE_KIND_ARRAY || kind == BUSTER_TYPE_KIND_ATOMIC)
    {
        const TypeId base = table->types.base[index];
        result = abi_is_classified(abi, base) && (kind != BUSTER_TYPE_KIND_ARRAY || table->types.size[index] != 0 || abi_wide_classified(abi, table, base));
    }
    else if (record && table->types.size[index] <= BUSTER_ABI_MAX_CLASSIFIED_BYTES && (table->types.flags[index] & BUSTER_TYPE_FLAG_FLEXIBLE) == 0)
    {
        const uint32_t tag = table->types.index[index];
        const uint32_t begin = table->tags.member_begin[tag];
        const uint32_t end = begin + table->tags.member_count[tag];
        for (uint32_t member = begin; result && member < end; member += 1)
        {
            result = abi_is_classified(abi, table->members.type[member]);
        }
    }
    else if (record && (all || ((table->types.flags[index] & BUSTER_TYPE_FLAG_FLEXIBLE) != 0 && table->types.size[index] == 0)))
    {
        result = abi_members_classified(abi, table, index);
    }
    else if (kind == BUSTER_TYPE_KIND_UNION && (table->types.flags[index] & BUSTER_TYPE_FLAG_TRANSPARENT_UNION) != 0)
    {
        const uint32_t tag = table->types.index[index];
        result = table->tags.member_count[tag] == 0 || abi_is_classified(abi, table->members.type[table->tags.member_begin[tag]]);
    }
    return result;
}

// Whether a type is an _Atomic of a type of no size, which every LARGER type holds (abi_copy_bytes).
static bool abi_is_larger_root(const TypeTable* table, uint32_t index)
{
    return table->types.kind[index] == BUSTER_TYPE_KIND_ATOMIC && table->types.size[abi_resolved_index(table, table->types.base[index])] == 0;
}

// Bound both the common scan prefix and probing of zero-array wrapper chains. A longer wrapper chain conservatively
// selects the topological path; readiness must not repeatedly walk a shared wide-record graph in the scan prefix.
#define BUSTER_ABI_SCAN_LEVELS 16

static bool abi_schedule_wide(const TypeTable* table, TypeId type)
{
    uint32_t index = type >> BUSTER_TYPE_INDEX_SHIFT;
    uint32_t probes = 0;
    uint8_t kind = table->types.kind[index];
    bool wrapper = kind == BUSTER_TYPE_KIND_ARRAY || kind == BUSTER_TYPE_KIND_ALIGNED || kind == BUSTER_TYPE_KIND_QUALIFIED || kind == BUSTER_TYPE_KIND_ATOMIC;
    while (wrapper && probes < BUSTER_ABI_SCAN_LEVELS)
    {
        index = table->types.base[index] >> BUSTER_TYPE_INDEX_SHIFT;
        probes += 1;
        kind = table->types.kind[index];
        wrapper = kind == BUSTER_TYPE_KIND_ARRAY || kind == BUSTER_TYPE_KIND_ALIGNED || kind == BUSTER_TYPE_KIND_QUALIFIED || kind == BUSTER_TYPE_KIND_ATOMIC;
    }
    return wrapper || abi_is_wide(table, index);
}

// The types abi_classify_levels' scan hands abi_classify at a time, on its stack.
#define BUSTER_ABI_SCAN_WINDOW 1024

// The types of the 16 indices from `base` that aren't classified, below `count` and but for the null type, a bit each:
// a compare of 16 pass words.
static __mmask16 abi_unclassified(const AbiTable* abi, uint32_t base, uint32_t count)
{
    const uint32_t left = count - base;
    const __mmask16 inside = left >= 16 ? (__mmask16)0xffff : (__mmask16)((1u << left) - 1);
    const __m512i pass = _mm512_maskz_loadu_epi32(inside, abi->pass + base);
    const __mmask16 open = _mm512_mask_testn_epi32_mask(inside, pass, _mm512_set1_epi32((int)BUSTER_ABI_PASS_CLASSIFIED));
    return (__mmask16)(open & (base == 0 ? 0xfffe : 0xffff));
}

// What the scan's census found among the types left: whether one is a LARGER root (every record then waits for its
// members, abi_dependencies_classified's `all`) and whether one is an array of no elements whose elements' storage
// abi_wide_alignment reads, which only the levels order (abi_schedule_wide).
typedef struct AbiCensus AbiCensus;
struct AbiCensus
{
    bool all;
    bool wide;
};

static AbiCensus abi_census(const AbiTable* abi, const TypeTable* table, uint32_t count)
{
    AbiCensus result = {
        .all = abi->larger != 0,
        .wide = false,
    };
    for (uint32_t base = 0; base < count; base += 16)
    {
        for (__mmask16 open = abi_unclassified(abi, base, count); open != 0; open &= (__mmask16)(open - 1))
        {
            const uint32_t index = base + (uint32_t)__builtin_ctz(open);
            const uint8_t kind = abi_classifiable_kind(table, index);
            result.all = result.all || (kind == BUSTER_TYPE_KIND_ATOMIC && abi_is_larger_root(table, index));
            if (kind != BUSTER_TYPE_KIND_NONE && !result.wide && table->types.size[index] == 0)
            {
                const uint8_t original = table->types.kind[index];
                if (original == BUSTER_TYPE_KIND_ARRAY)
                {
                    result.wide = abi_schedule_wide(table, table->types.base[index]);
                }
                else if ((original == BUSTER_TYPE_KIND_STRUCT || original == BUSTER_TYPE_KIND_UNION) && (table->types.flags[index] & BUSTER_TYPE_FLAG_FLEXIBLE) != 0)
                {
                    const uint32_t tag = table->types.index[index];
                    const uint32_t last = table->tags.member_begin[tag] + table->tags.member_count[tag] - 1;
                    const uint32_t array = abi_resolved_index(table, table->members.type[last]);
                    result.wide = abi_schedule_wide(table, table->types.base[array]);
                }
            }
        }
    }
    return result;
}

// A scan's outcome: the types it classified, and those it left waiting.
typedef struct AbiScanned AbiScanned;
struct AbiScanned
{
    uint32_t classified;
    uint32_t waiting;
};

// One scan of the table: each classifiable type left whose dependencies are classified goes to a window of ready types,
// which abi_classify takes when it fills and at the end. A type a window classified is classified for the types the
// scan reaches after it, so that a table in order (dependencies first) takes a scan or two.
static AbiScanned abi_classify_scan(AbiTable* abi, const TypeTable* table, uint32_t count, bool all)
{
    TypeId ready[BUSTER_ABI_SCAN_WINDOW];
    uint32_t ready_count = 0;
    AbiScanned result = {
        .classified = 0,
        .waiting = 0,
    };
    for (uint32_t base = 0; base < count; base += 16)
    {
        for (__mmask16 open = abi_unclassified(abi, base, count); open != 0; open &= (__mmask16)(open - 1))
        {
            const uint32_t index = base + (uint32_t)__builtin_ctz(open);
            // What it reads first, which a type that can't be classified (incomplete, or a function) has classified or
            // has none of: whether it can be classified only for a type that is ready, so that a type left waiting costs
            // a scan one check (a type that can't be classified and reads one that can't either waits for nothing).
            const bool read = abi_dependencies_classified(abi, table, index, all);
            const bool now = read && abi_classifiable(table, index);
            ready[ready_count] = (TypeId)index << BUSTER_TYPE_INDEX_SHIFT;
            ready_count += now ? 1 : 0;
            result.waiting += read ? 0 : 1;
            if (ready_count == BUSTER_ABI_SCAN_WINDOW)
            {
                abi_classify(abi, table, ready, ready_count);
                result.classified += ready_count;
                ready_count = 0;
            }
        }
    }
    abi_classify(abi, table, ready, ready_count);
    result.classified += ready_count;
    return result;
}

// Topological levels for the types left after the scans, from scratch's columns (12 bytes a type). Unlike ABI pass bits,
// these levels include every by-value dependency, even for wide records classified early. Thus a pending zero-length
// array cannot read storage through an already-classified wide record before that record's descendants have finished.
// The graph is walked once on an explicit stack, then the types left are counting-sorted into vector frontiers, in the
// stack's column. A level of 0 is unseen, the high bit is a live DFS frame with its longest child level, and
// UINT32_MAX is blocked. Type indices have 29 bits, so a valid longest path cannot reach the high bit. Returns the
// types classified, or UINT32_MAX, having classified none, if scratch can't hold the columns.
static uint32_t abi_classify_pending(AbiTable* abi, const TypeTable* table, uint32_t count)
{
    const uint32_t live = 1u << 31;
    Scratch scratch = scratch_begin(0);
    uint32_t* levels = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint32_t, count);
    uint32_t* cursors = levels != 0 ? BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint32_t, (uint64_t)count + 1) : 0;
    uint32_t* stack = cursors != 0 ? BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint32_t, count) : 0;
    uint32_t result = UINT32_MAX;
    if (stack != 0)
    {
        memset(levels, 0, (uint64_t)count * sizeof(uint32_t));
        uint32_t largest = 0;
        for (uint32_t base = 0; base < count; base += 16)
        {
            for (__mmask16 open = abi_unclassified(abi, base, count); open != 0; open &= (__mmask16)(open - 1))
            {
                const uint32_t root = base + (uint32_t)__builtin_ctz(open);
                uint32_t depth = 0;
                if (levels[root] == 0 && abi_classifiable(table, root))
                {
                    stack[depth] = root;
                    depth += 1;
                }
                while (depth != 0)
                {
                    const uint32_t index = stack[depth - 1];
                    const uint8_t kind = table->types.kind[index];
                    const bool record = kind == BUSTER_TYPE_KIND_STRUCT || kind == BUSTER_TYPE_KIND_UNION;
                    if (levels[index] == 0)
                    {
                        levels[index] = live;
                        cursors[index] = record ? table->tags.member_begin[table->types.index[index]] : 0;
                    }
                    uint32_t dependency = UINT32_MAX;
                    if (kind == BUSTER_TYPE_KIND_ALIGNED || kind == BUSTER_TYPE_KIND_QUALIFIED || kind == BUSTER_TYPE_KIND_ARRAY || kind == BUSTER_TYPE_KIND_ATOMIC)
                    {
                        dependency = cursors[index] == 0 ? table->types.base[index] >> BUSTER_TYPE_INDEX_SHIFT : UINT32_MAX;
                    }
                    else if (record)
                    {
                        const uint32_t tag = table->types.index[index];
                        const uint32_t end = table->tags.member_begin[tag] + table->tags.member_count[tag];
                        if (cursors[index] < end)
                        {
                            TypeId type = table->members.type[cursors[index]];
                            if (cursors[index] == end - 1 && (table->types.flags[index] & BUSTER_TYPE_FLAG_FLEXIBLE) != 0)
                            {
                                type = table->types.base[abi_resolved_index(table, type)];
                            }
                            dependency = type >> BUSTER_TYPE_INDEX_SHIFT;
                        }
                    }
                    if (dependency == UINT32_MAX)
                    {
                        levels[index] = (levels[index] & ~live) + 1;
                        largest = levels[index] > largest ? levels[index] : largest;
                        depth -= 1;
                    }
                    else if (dependency >= count || !abi_classifiable(table, dependency) || (levels[dependency] & live) != 0)
                    {
                        levels[index] = UINT32_MAX;
                        depth -= 1;
                    }
                    else if (levels[dependency] == 0)
                    {
                        stack[depth] = dependency;
                        depth += 1;
                    }
                    else
                    {
                        const uint32_t longest = levels[index] & ~live;
                        levels[index] = live | (levels[dependency] > longest ? levels[dependency] : longest);
                        cursors[index] += 1;
                    }
                }
            }
        }
        // Reuse cursors for bucket ends and the stack for the frontiers after the graph walk. Only the unclassified types
        // are emitted; existing ABI rows participated in readiness without being rewritten or counted a second time.
        memset(cursors, 0, ((uint64_t)largest + 1) * sizeof(uint32_t));
        for (uint32_t base = 0; base < count; base += 16)
        {
            for (__mmask16 open = abi_unclassified(abi, base, count); open != 0; open &= (__mmask16)(open - 1))
            {
                const uint32_t index = base + (uint32_t)__builtin_ctz(open);
                const uint32_t level = levels[index];
                cursors[level] += level != 0 && level != UINT32_MAX ? 1 : 0;
            }
        }
        uint32_t offset = 0;
        for (uint32_t level = 1; level <= largest; level += 1)
        {
            const uint32_t size = cursors[level];
            cursors[level] = offset;
            offset += size;
        }
        TypeId* ready = stack;
        for (uint32_t base = 0; base < count; base += 16)
        {
            for (__mmask16 open = abi_unclassified(abi, base, count); open != 0; open &= (__mmask16)(open - 1))
            {
                const uint32_t index = base + (uint32_t)__builtin_ctz(open);
                const uint32_t level = levels[index];
                if (level != 0 && level != UINT32_MAX)
                {
                    ready[cursors[level]] = (TypeId)index << BUSTER_TYPE_INDEX_SHIFT;
                    cursors[level] += 1;
                }
            }
        }
        result = 0;
        for (uint32_t level = 1; level <= largest; level += 1)
        {
            const uint32_t end = cursors[level];
            if (end != result)
            {
                abi_classify(abi, table, ready + result, end - result);
                result = end;
            }
        }
    }
    scratch_end(scratch);
    return result;
}

// Every type left, in scans of the table (abi_classify_scan) while they make progress. Common shallow tables take a few;
// after BUSTER_ABI_SCAN_LEVELS of them, or at once for a table whose arrays of no elements read a wide record's storage
// (AbiCensus.wide), the levels take the rest (abi_classify_pending), at most 16 visits per type or member plus one graph
// walk, so that deep chains can't make scheduling quadratic. Scratch that can't hold the levels' columns leaves the
// rest to the scans, a scan per level. Nothing else takes memory but the stack.
static uint32_t abi_classify_levels(AbiTable* abi, const TypeTable* table)
{
    const uint32_t count = table->types.count < abi->capacity ? table->types.count : abi->capacity;
    const AbiCensus census = abi_census(abi, table, count);
    AbiScanned scanned = {
        .classified = 0,
        .waiting = 1,
    };
    uint32_t classified = 0;
    uint32_t scans = 0;
    bool progress = true;
    bool tried = false;
    bool levels = false;
    while (scanned.waiting != 0 && progress && !levels)
    {
        if (!tried && (census.wide || scans == BUSTER_ABI_SCAN_LEVELS))
        {
            tried = true;
            const uint32_t pending = abi_classify_pending(abi, table, count);
            levels = pending != UINT32_MAX;
            classified += levels ? pending : 0;
        }
        if (!levels)
        {
            scanned = abi_classify_scan(abi, table, count, census.all);
            classified += scanned.classified;
            progress = scanned.classified != 0;
            scans += 1;
        }
    }
    return classified;
}

static uint32_t abi_classify_all(AbiTable* abi, const TypeTable* table)
{
    return abi_classify_levels(abi, table);
}

static AbiClasses abi_classes(const AbiTable* abi, TypeId type, bool named)
{
    const uint32_t index = type >> BUSTER_TYPE_INDEX_SHIFT;
    AbiClasses result = abi->rows[(uint64_t)index * BUSTER_ABI_ROW_BYTES];
    if (!named && (abi->pass[index] & BUSTER_ABI_PASS_WIDE) != 0)
    {
        result = BUSTER_ABI_IN_MEMORY;
    }
    return result;
}

// ---------------------------------------------------------------------------------------------------------------------
// Assignment

// A stack slot of `bytes` aligned to 2^alignment_log2 after the area's `stack` bytes: its offset, the area's end past
// it, and the area's alignment the largest (abi_lanes_place takes 16 at once; the interpreter, one).
static __attribute__((unused)) uint32_t abi_stack_place(uint64_t* stack, uint8_t* area_alignment_log2, uint64_t bytes, uint32_t alignment_log2)
{
    const uint64_t alignment = 1ull << alignment_log2;
    const uint64_t offset = (*stack + alignment - 1) & ~(alignment - 1);
    *stack = offset + bytes;
    *area_alignment_log2 = alignment_log2 > *area_alignment_log2 ? (uint8_t)alignment_log2 : *area_alignment_log2;
    return (uint32_t)offset;
}

// The vector path's marks, which its setup writes per call: at the call's first argument START, HIDDEN if its result
// goes in memory (the hidden pointer takes rdi before it) and DEMOTED if that result is one LLVM demotes, VARIADIC if
// the callee is variadic, and LONG if the call has more arguments than the sums of its registers can count (see
// BUSTER_ABI_COUNTED_ARGUMENTS); UNNAMED at its first unnamed argument. Past the last argument, a START ends it.
#define BUSTER_ABI_LANE_START 0x01
#define BUSTER_ABI_LANE_UNNAMED 0x04
#define BUSTER_ABI_LANE_HIDDEN 0x08
#define BUSTER_ABI_LANE_VARIADIC 0x10
#define BUSTER_ABI_LANE_DEMOTED 0x20
#define BUSTER_ABI_LANE_LONG 0x40

// The most arguments a call may have for the vector path to assign it: each class's prefix sum of registers has 16 bits
// of a lane, and an argument needs at most two registers of a class, the hidden pointer one more (2 * 32,767 + 1 =
// 65,535). A longer call goes to the per-call kernel: past it, the general registers' sum would carry into the vector ones'.
#define BUSTER_ABI_COUNTED_ARGUMENTS 32767u
#define BUSTER_ABI_LANES 16
// The bit of a call's ORed slot alignments (every one 8 or more) that says the per-call kernel must assign the call.
#define BUSTER_ABI_LANE_DEFERRED 0x01

// A segmented scan's windows: steps[k] holds the lanes that add the lane 2^k below them (no segment starts between),
// and continuing the lanes before the vector's first start, which continue the vector before's last segment.
typedef struct AbiScan AbiScan;
struct AbiScan
{
    __mmask16 steps[4];
    __mmask16 continuing;
};

static AbiScan abi_scan(__mmask16 starts)
{
    AbiScan result;
    __mmask16 closed = starts;
    result.steps[0] = (__mmask16)~closed;
    closed = closed | _kshiftli_mask16(closed, 1);
    result.steps[1] = (__mmask16)~closed;
    closed = closed | _kshiftli_mask16(closed, 2);
    result.steps[2] = (__mmask16)~closed;
    closed = closed | _kshiftli_mask16(closed, 4);
    result.steps[3] = (__mmask16)~closed;
    closed = closed | _kshiftli_mask16(closed, 8);
    result.continuing = (__mmask16)~closed;
    return result;
}

// Inclusive sums of each segment's lanes, the continuing ones from `carry` (the vector before's last lane's).
static __m512i abi_scan_add(__m512i values, AbiScan scan, __m512i carry)
{
    const __m512i zero = _mm512_setzero_si512();
    __m512i result = _mm512_mask_add_epi32(values, scan.steps[0], values, _mm512_alignr_epi32(values, zero, 15));
    result = _mm512_mask_add_epi32(result, scan.steps[1], result, _mm512_alignr_epi32(result, zero, 14));
    result = _mm512_mask_add_epi32(result, scan.steps[2], result, _mm512_alignr_epi32(result, zero, 12));
    result = _mm512_mask_add_epi32(result, scan.steps[3], result, _mm512_alignr_epi32(result, zero, 8));
    return _mm512_mask_add_epi32(result, scan.continuing, result, carry);
}

static __m512i abi_scan_or(__m512i values, AbiScan scan, __m512i carry)
{
    const __m512i zero = _mm512_setzero_si512();
    __m512i result = _mm512_mask_or_epi32(values, scan.steps[0], values, _mm512_alignr_epi32(values, zero, 15));
    result = _mm512_mask_or_epi32(result, scan.steps[1], result, _mm512_alignr_epi32(result, zero, 14));
    result = _mm512_mask_or_epi32(result, scan.steps[2], result, _mm512_alignr_epi32(result, zero, 12));
    result = _mm512_mask_or_epi32(result, scan.steps[3], result, _mm512_alignr_epi32(result, zero, 8));
    return _mm512_mask_or_epi32(result, scan.continuing, result, carry);
}

// The per-call kernel takes a call's arguments 16 at a time, one per 32-bit lane (#3375). An argument's location
// depends on the arguments before it only through four register counts, clang's and LLVM's of each class (the stack
// slots before it set its offset alone, and nothing decides by them), and on those only through a few thresholds. Each
// lane's counts are a byte each of one 32-bit word, its counts word: the general and the vector registers LLVM has
// used (bytes 0 and 1: units of BUSTER_ABI_LANES_ONE and BUSTER_ABI_LANES_LLVM_VECTOR), and those clang has
// counted as used (bytes 2 and 3: six or eight less the ones it counts as free).
#define BUSTER_ABI_LANES_LLVM_VECTOR (1u << 8)
#define BUSTER_ABI_LANES_CLANG_INTEGER (1u << 16)
#define BUSTER_ABI_LANES_ONE 1u

// What the kernel's rules read of 16 arguments that doesn't depend on the counts before them, worked out once per 16
// arguments: the lanes each rule may take (the counts decide which do) and what clang counts for an argument it gives
// registers (`need`, its classes' registers in bytes 2 and 3).
typedef struct AbiLanesArguments AbiLanesArguments;
struct AbiLanesArguments
{
    __m512i need_integers;
    __m512i need_vectors;
    __m512i need;
    __mmask16 counted;
    __mmask16 in_memory;
    __mmask16 value_general;
    __mmask16 value_pair;
    __mmask16 value_vector;
    __mmask16 value_halves;
    __mmask16 late_vector;
    __mmask16 late_general;
    __mmask16 late_pair;
    __mmask16 integer;
    __mmask16 integer_register;
    __mmask16 wholes;
    __mmask16 whole_vector;
    __mmask16 pair;
    __mmask16 low_general;
    __mmask16 low_vector;
    __mmask16 packed_low;
    __mmask16 packed_high;
    __mmask16 packed_fallback;
    __mmask16 high_general;
    __mmask16 high_vector;
};

// Which rule takes each lane, given the counts before it (`counts`, a counts word per lane), and what the lane adds to
// them (`delta`).
typedef struct AbiLanesDecision AbiLanesDecision;
struct AbiLanesDecision
{
    __m512i delta;
    __mmask16 value_general;
    __mmask16 value_pair;
    __mmask16 value_vector;
    __mmask16 value_low;
    __mmask16 value_high;
    __mmask16 late_vector;
    __mmask16 late_general;
    __mmask16 memory;
    __mmask16 integer;
    __mmask16 in_register;
    __mmask16 whole;
    __mmask16 in_vector;
    __mmask16 in_pair;
    __mmask16 halves;
    __mmask16 low_in_general;
    __mmask16 low_in_vector;
    __mmask16 high_in_general;
    __mmask16 high_in_vector;
};

// clang's and LLVM's assignment of an argument, each of their rules a mask over the lanes, from the counts before each
// lane. clang decides from its count of free registers whether an argument's eightbytes go to registers; LLVM then gives
// each value it gets the next register of its kind or, once there is none, a stack slot of its own. The two counts
// differ where clang counts otherwise than LLVM assigns: LLVM uses registers clang doesn't count for an UNCOUNTED
// argument, a DEMOTED result's hidden pointer and a LOW_GENERAL low eightbyte (counted as SSE), so that an eightbyte
// clang meant for a register can land on the stack (SPLIT); and clang counts registers LLVM doesn't use for a named
// WIDE vector of a variadic call and a PAIR on the stack, which LLVM then gives to the values clang sends to memory
// after them.
static AbiLanesDecision abi_lanes_decide(const AbiLanesArguments* arguments, __m512i counts)
{
    const __m512i byte = _mm512_set1_epi32(0xff);
    const __m512i integers = _mm512_and_si512(counts, byte);
    const __m512i vectors = _mm512_and_si512(_mm512_srli_epi32(counts, 8), byte);
    const __m512i clang_integers = _mm512_and_si512(_mm512_srli_epi32(counts, 16), byte);
    const __m512i clang_vectors = _mm512_srli_epi32(counts, 24);
    // LLVM's registers left (a general one, two; a vector one, two) and clang's (too few for the argument; no general one).
    const __mmask16 integers_free = _mm512_cmplt_epu32_mask(integers, _mm512_set1_epi32(BUSTER_ABI_INTEGER_ARGUMENTS));
    const __mmask16 pair_free = _mm512_cmplt_epu32_mask(integers, _mm512_set1_epi32(BUSTER_ABI_INTEGER_ARGUMENTS - 1));
    const __mmask16 vectors_free = _mm512_cmplt_epu32_mask(vectors, _mm512_set1_epi32(BUSTER_ABI_VECTOR_ARGUMENTS));
    const __mmask16 two_vectors_free = _mm512_cmplt_epu32_mask(vectors, _mm512_set1_epi32(BUSTER_ABI_VECTOR_ARGUMENTS - 1));
    const __mmask16 clang_short_integers = _mm512_cmpgt_epu32_mask(_mm512_add_epi32(clang_integers, arguments->need_integers), _mm512_set1_epi32(BUSTER_ABI_INTEGER_ARGUMENTS));
    const __mmask16 clang_short_vectors = _mm512_cmpgt_epu32_mask(_mm512_add_epi32(clang_vectors, arguments->need_vectors), _mm512_set1_epi32(BUSTER_ABI_VECTOR_ARGUMENTS));
    const __mmask16 clang_none = _mm512_cmpge_epu32_mask(clang_integers, _mm512_set1_epi32(BUSTER_ABI_INTEGER_ARGUMENTS));
    const __mmask16 ocl_free = _mm512_cmplt_epu32_mask(integers, _mm512_set1_epi32(4));
    const __mmask16 general_free = integers_free & ((__mmask16)~arguments->packed_low | ocl_free);
    AbiLanesDecision result;
    // UNCOUNTED in memory: the value LLVM gets, in the registers it has (HALVES: each half a general register while one
    // is left).
    result.value_general = arguments->value_general & general_free;
    result.value_pair = arguments->value_pair & pair_free;
    result.value_vector = arguments->value_vector & vectors_free;
    result.value_low = arguments->value_halves & integers_free;
    result.value_high = arguments->value_halves & pair_free;
    // A scalar or a vector clang finds no vector register for, after named WIDE vectors of a variadic call that clang
    // counted and LLVM put on the stack: clang leaves it to LLVM as a value, which gives it the register it has. The same
    // for a general register, after a PAIR that clang counted two for and LLVM put on the stack.
    result.late_vector = arguments->late_vector & clang_short_vectors & vectors_free;
    result.late_general = arguments->late_general & clang_none & general_free;
    // Clang's getIndirectResult keeps a scalar __int128 direct even when its frontend count has no pair. OpenCL's
    // earlier packed i32 slots can leave two physical registers for it. A by-value aggregate still takes its slot.
    const __mmask16 late_pair = arguments->late_pair & clang_short_integers;
    const __mmask16 rest = arguments->counted & (__mmask16)~(result.late_vector | result.late_general | late_pair);
    // In memory, or with too few registers as clang counts them; else what clang counts registers for: one value (a
    // vector register, or two general ones) or an eightbyte at a time.
    result.memory = rest & (arguments->in_memory | clang_short_integers | clang_short_vectors);
    const __mmask16 taken = rest & (__mmask16)~result.memory;
    result.whole = (taken | late_pair) & arguments->wholes;
    result.halves = taken & (__mmask16)~arguments->wholes;
    // With no general register free as clang counts them, an integer (getIndirectResult) in the general register LLVM
    // has left.
    result.integer = result.memory & clang_none & arguments->integer;
    result.in_register = result.integer & arguments->integer_register & integers_free & ((__mmask16)~arguments->packed_fallback | ocl_free);
    // One value, in its vector register or its two general ones if LLVM has them.
    result.in_vector = result.whole & arguments->whole_vector & vectors_free;
    result.in_pair = result.whole & (__mmask16)~result.in_vector & arguments->pair & pair_free;
    // An eightbyte at a time: the low one, then the high one in the next register LLVM has of its class.
    result.low_in_general = result.halves & arguments->low_general & general_free;
    result.low_in_vector = result.halves & arguments->low_vector & vectors_free;
    const __mmask16 high_gp = (result.low_in_general & pair_free) | ((__mmask16)~result.low_in_general & integers_free);
    const __mmask16 ocl_pair_free = _mm512_cmplt_epu32_mask(integers, _mm512_set1_epi32(3));
    const __mmask16 ocl_high_free = (result.low_in_general & ocl_pair_free) | ((__mmask16)~result.low_in_general & ocl_free);
    result.high_in_general = result.halves & arguments->high_general & high_gp & ((__mmask16)~arguments->packed_high | ocl_high_free);
    result.high_in_vector = result.halves & arguments->high_vector & ((arguments->low_vector & two_vectors_free) | ((__mmask16)~arguments->low_vector & vectors_free));
    // What each lane adds to the counts: a general register LLVM uses, a second one, a vector one, a second one, and
    // clang's count of what it gave registers.
    const __mmask16 first_integer = result.value_general | result.value_pair | result.value_low | result.late_general | result.in_register | result.in_pair | result.low_in_general;
    const __mmask16 second_integer = result.value_pair | result.value_high | result.in_pair | result.high_in_general;
    const __mmask16 first_vector = result.value_vector | result.late_vector | result.in_vector | result.low_in_vector;
    __m512i delta = _mm512_maskz_mov_epi32(taken, arguments->need);
    delta = _mm512_mask_add_epi32(delta, first_integer, delta, _mm512_set1_epi32(BUSTER_ABI_LANES_ONE));
    delta = _mm512_mask_add_epi32(delta, second_integer, delta, _mm512_set1_epi32(BUSTER_ABI_LANES_ONE));
    delta = _mm512_mask_add_epi32(delta, first_vector, delta, _mm512_set1_epi32(BUSTER_ABI_LANES_LLVM_VECTOR));
    result.delta = _mm512_mask_add_epi32(delta, result.high_in_vector, delta, _mm512_set1_epi32(BUSTER_ABI_LANES_LLVM_VECTOR));
    return result;
}

// Inclusive sums of 16 lanes, from `carry`.
static __m512i abi_lanes_sum(__m512i values, __m512i carry)
{
    const __m512i zero = _mm512_setzero_si512();
    __m512i result = _mm512_add_epi32(values, _mm512_alignr_epi32(values, zero, 15));
    result = _mm512_add_epi32(result, _mm512_alignr_epi32(result, zero, 14));
    result = _mm512_add_epi32(result, _mm512_alignr_epi32(result, zero, 12));
    result = _mm512_add_epi32(result, _mm512_alignr_epi32(result, zero, 8));
    return _mm512_add_epi32(result, carry);
}

// Inclusive sums of 8 64-bit lanes, from `carry`.
static __m512i abi_lanes_sum64(__m512i values, __m512i carry)
{
    const __m512i zero = _mm512_setzero_si512();
    __m512i result = _mm512_add_epi64(values, _mm512_alignr_epi64(values, zero, 7));
    result = _mm512_add_epi64(result, _mm512_alignr_epi64(result, zero, 6));
    result = _mm512_add_epi64(result, _mm512_alignr_epi64(result, zero, 4));
    return _mm512_add_epi64(result, carry);
}

// Each lane of `placed` takes a stack slot of `bytes` aligned to 2^log2, in lane order, as abi_stack_place takes one:
// its offset (the low 8 lanes' in `low`, the high ones' in `high`), the area's end past them (`*stack`) and its
// alignment the largest (`*area`). The offsets are the slots' sums, from `*stack`, until a lane's isn't aligned: the
// lanes from the first such one move up by its padding, and so on (64-bit lanes: an alignment may be 2^32 or more, and
// the offsets as many bytes).
static void abi_lanes_place(__mmask16 placed, __m512i bytes, __m512i log2, uint64_t* stack, uint32_t* area, __m512i* low, __m512i* high)
{
    const __m512i one = _mm512_set1_epi64(1);
    const __m512i placed_bytes = _mm512_maskz_mov_epi32(placed, bytes);
    const __m512i low_bytes = _mm512_cvtepu32_epi64(_mm512_castsi512_si256(placed_bytes));
    const __m512i high_bytes = _mm512_cvtepu32_epi64(_mm512_extracti64x4_epi64(placed_bytes, 1));
    const __m512i low_below = _mm512_sub_epi64(_mm512_sllv_epi64(one, _mm512_cvtepu32_epi64(_mm512_castsi512_si256(log2))), one);
    const __m512i high_below = _mm512_sub_epi64(_mm512_sllv_epi64(one, _mm512_cvtepu32_epi64(_mm512_extracti64x4_epi64(log2, 1))), one);
    const __mmask8 low_placed = (__mmask8)placed;
    const __mmask8 high_placed = (__mmask8)(placed >> 8);
    const __m512i low_inclusive = abi_lanes_sum64(low_bytes, _mm512_set1_epi64((long long)*stack));
    __m512i low_offsets = _mm512_sub_epi64(low_inclusive, low_bytes);
    __m512i high_offsets = _mm512_sub_epi64(abi_lanes_sum64(high_bytes, _mm512_permutexvar_epi64(_mm512_set1_epi64(7), low_inclusive)), high_bytes);
    __mmask16 misaligned = (__mmask16)(_mm512_mask_test_epi64_mask(low_placed, low_offsets, low_below) | (uint32_t)_mm512_mask_test_epi64_mask(high_placed, high_offsets, high_below) << 8);
    while (misaligned != 0)
    {
        const uint32_t lane = (uint32_t)__builtin_ctz(misaligned);
        const __m512i low_padding = _mm512_and_si512(_mm512_sub_epi64(_mm512_setzero_si512(), low_offsets), low_below);
        const __m512i high_padding = _mm512_and_si512(_mm512_sub_epi64(_mm512_setzero_si512(), high_offsets), high_below);
        const __m512i padding = _mm512_permutex2var_epi64(low_padding, _mm512_set1_epi64(lane), high_padding);
        const uint32_t from = 0xffffu << lane;
        low_offsets = _mm512_mask_add_epi64(low_offsets, (__mmask8)from, low_offsets, padding);
        high_offsets = _mm512_mask_add_epi64(high_offsets, (__mmask8)(from >> 8), high_offsets, padding);
        misaligned = (__mmask16)(_mm512_mask_test_epi64_mask(low_placed, low_offsets, low_below) | (uint32_t)_mm512_mask_test_epi64_mask(high_placed, high_offsets, high_below) << 8);
    }
    *stack = (uint64_t)_mm_cvtsi128_si64(_mm512_castsi512_si128(_mm512_permutexvar_epi64(_mm512_set1_epi64(7), _mm512_add_epi64(high_offsets, high_bytes))));
    const uint32_t largest = _mm512_mask_reduce_max_epu32(placed, log2);
    *area = largest > *area ? largest : *area;
    *low = _mm512_maskz_mov_epi64(low_placed, low_offsets);
    *high = _mm512_maskz_mov_epi64(high_placed, high_offsets);
}

// A flattened OpenCL argument can put both parts on the stack, one in a 4-byte slot. Interleave those slots
// with the other arguments' single slots, then project each part's offset back into its argument's lane.
static void abi_lanes_place_ocl(__mmask16 placed, __mmask16 second, __m512i bytes, __m512i log2, __m512i bytes_second, __m512i log2_second,
                                uint64_t* stack, uint32_t* area, __m512i* low, __m512i* high, __m512i* gap)
{
    const __m512i first_indices = _mm512_setr_epi32(0, 16, 1, 17, 2, 18, 3, 19, 4, 20, 5, 21, 6, 22, 7, 23);
    const __m512i second_indices = _mm512_add_epi32(first_indices, _mm512_set1_epi32(8));
    const __m512i first_parts = _mm512_setr_epi64(0, 2, 4, 6, 8, 10, 12, 14);
    const __m512i second_parts = _mm512_add_epi64(first_parts, _mm512_set1_epi64(1));
    const uint32_t active = _pdep_u32(placed, 0x55555555u) | _pdep_u32(second, 0xaaaaaaaau);
    __m512i offsets[4];
    abi_lanes_place((__mmask16)active, _mm512_permutex2var_epi32(bytes, first_indices, bytes_second),
                    _mm512_permutex2var_epi32(log2, first_indices, log2_second), stack, area, offsets, offsets + 1);
    abi_lanes_place((__mmask16)(active >> 16), _mm512_permutex2var_epi32(bytes, second_indices, bytes_second),
                    _mm512_permutex2var_epi32(log2, second_indices, log2_second), stack, area, offsets + 2, offsets + 3);
    *low = _mm512_permutex2var_epi64(offsets[0], first_parts, offsets[1]);
    *high = _mm512_permutex2var_epi64(offsets[2], first_parts, offsets[3]);
    const __m512i gap_low = _mm512_sub_epi64(_mm512_permutex2var_epi64(offsets[0], second_parts, offsets[1]), *low);
    const __m512i gap_high = _mm512_sub_epi64(_mm512_permutex2var_epi64(offsets[2], second_parts, offsets[3]), *high);
    *gap = _mm512_inserti64x4(_mm512_castsi256_si512(_mm512_cvtepi64_epi32(gap_low)), _mm512_cvtepi64_epi32(gap_high), 1);
}

// A call the prefix sums can't assign (`call`, its first argument at `first`), its arguments 16 at a time: each lane's
// counts are the sums of what the lanes before it add, which abi_lanes_decide works out from those counts, so the
// rules decide again from the sums of their last decisions until those are the same. A lane's counts are right once
// every lane's before it are, so this takes at most 17 rounds and almost always 1 to 3, the decisions of the lanes after
// a rule that changes the counts all changing in the same round. Then each lane's registers come from its counts, and
// its stack slot, if any, from the sums of the slots before it (abi_lanes_place).
static void abi_assign_lanes(const AbiTable* abi, AbiSignatures signatures, uint32_t call, uint64_t first, AbiLocation* locations, AbiCall* calls)
{
    const uint32_t count = signatures.counts[call];
    const uint32_t named = signatures.named[call] < count ? signatures.named[call] : count;
    const bool variadic = (signatures.variadic[call] & BUSTER_ABI_SIGNATURE_VARIADIC) != 0;
    const bool ocl = (signatures.variadic[call] & BUSTER_ABI_SIGNATURE_INTEL_OCL) != 0;
    const AbiReturn result = abi->results[signatures.results[call] >> BUSTER_TYPE_INDEX_SHIFT];
    const bool hidden = result.kind == BUSTER_ABI_RESULT_MEMORY;
    const bool demoted = hidden && (result.flags & BUSTER_ABI_FLAG_DEMOTED) != 0;
    // The hidden pointer takes rdi, which clang counts unless LLVM demoted the result.
    uint32_t counts = (hidden ? BUSTER_ABI_LANES_ONE : 0) | (hidden && !demoted ? BUSTER_ABI_LANES_CLANG_INTEGER : 0);
    uint64_t stack = 0;
    uint32_t area = BUSTER_ABI_STACK_ALIGNMENT_LOG2;
    uint8_t call_flags = 0;
    const __m512i zero = _mm512_setzero_si512();
    const __m512i one = _mm512_set1_epi32(1);
    const __m512i lanes = _mm512_setr_epi32(0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15);
    const __m512i general = _mm512_setr_epi32(BUSTER_ABI_RDI, BUSTER_ABI_RSI, BUSTER_ABI_RDX, BUSTER_ABI_RCX, BUSTER_ABI_R8, BUSTER_ABI_R9, BUSTER_ABI_REGISTER_NONE,
                                              BUSTER_ABI_REGISTER_NONE, BUSTER_ABI_REGISTER_NONE, BUSTER_ABI_REGISTER_NONE, BUSTER_ABI_REGISTER_NONE, BUSTER_ABI_REGISTER_NONE,
                                              BUSTER_ABI_REGISTER_NONE, BUSTER_ABI_REGISTER_NONE, BUSTER_ABI_REGISTER_NONE, BUSTER_ABI_REGISTER_NONE);
    const __m512i none = _mm512_set1_epi32(BUSTER_ABI_REGISTER_NONE);
    const __m512i vector_register = _mm512_set1_epi32(BUSTER_ABI_REGISTER_VECTOR);
    const __m512i slot_bytes = _mm512_set1_epi32(BUSTER_ABI_SLOT_BYTES);
    const __m512i slot_log2 = _mm512_set1_epi32(BUSTER_ABI_SLOT_LOG2);
    const __m512i interleave_low = _mm512_setr_epi32(0, 16, 1, 17, 2, 18, 3, 19, 4, 20, 5, 21, 6, 22, 7, 23);
    const __m512i interleave_high = _mm512_setr_epi32(8, 24, 9, 25, 10, 26, 11, 27, 12, 28, 13, 29, 14, 30, 15, 31);
#define BUSTER_ABI_LANES_TEST(value, bits) _mm512_test_epi32_mask((value), _mm512_set1_epi32((int)(bits)))
    for (uint32_t base = 0; base < count; base += BUSTER_ABI_LANES)
    {
        const uint32_t remaining = count - base;
        const __mmask16 valid = remaining >= BUSTER_ABI_LANES ? (__mmask16)0xffff : (__mmask16)((1u << remaining) - 1);
        // A transparent union of a slot of its own (AbiTable.transparent) passes as its first member, but for its byval
        // slot where clang has no register for it. The three gathers don't wait for one another: each lane's own type's
        // columns, then the member's for the lanes that have one (rare), with the union's own alignment (a byte of its
        // column: the 32 bits from it, the rest of the column's room past it).
        const __m512i own = _mm512_srli_epi32(_mm512_maskz_loadu_epi32(valid, signatures.arguments + first + base), BUSTER_TYPE_INDEX_SHIFT);
        const __m512i member = _mm512_mask_i32gather_epi32(zero, valid, own, abi->transparent, 4);
        __m512i pass = _mm512_mask_i32gather_epi32(zero, valid, own, abi->pass, 4);
        __m512i bytes = _mm512_mask_i32gather_epi32(zero, valid, own, abi->stack_bytes, 4);
        const __mmask16 transparent = _mm512_test_epi32_mask(member, member);
        const __m512i index = _mm512_mask_mov_epi32(own, transparent, member);
        // The union's own bytes: 0 but in a transparent union's lanes, so that the rules comparing them hold there alone.
        const __m512i own_bytes = _mm512_maskz_mov_epi32(transparent, bytes);
        __m512i own_alignment = zero;
        if (transparent != 0)
        {
            pass = _mm512_mask_i32gather_epi32(pass, transparent, member, abi->pass, 4);
            bytes = _mm512_mask_i32gather_epi32(bytes, transparent, member, abi->stack_bytes, 4);
            own_alignment = _mm512_and_si512(_mm512_mask_i32gather_epi32(zero, transparent, own, (const void*)abi->alignment_log2, 1), _mm512_set1_epi32(0xff));
        }
        const __m512i alignment_log2 = _mm512_srli_epi32(_mm512_and_si512(pass, _mm512_set1_epi32((int)BUSTER_ABI_PASS_ALIGNMENT)), BUSTER_ABI_PASS_ALIGNMENT_SHIFT);
        const __mmask16 unnamed = _mm512_cmpge_epu32_mask(_mm512_add_epi32(lanes, _mm512_set1_epi32((int)base)), _mm512_set1_epi32((int)named));
        const __mmask16 wide = BUSTER_ABI_LANES_TEST(pass, BUSTER_ABI_PASS_WIDE);
        const __mmask16 wide_variadic = variadic ? wide : 0;
        const __mmask16 aggregate = BUSTER_ABI_LANES_TEST(pass, BUSTER_ABI_PASS_AGGREGATE);
        const __mmask16 pair = BUSTER_ABI_LANES_TEST(pass, BUSTER_ABI_PASS_PAIR);
        const __mmask16 vector = BUSTER_ABI_LANES_TEST(pass, BUSTER_ABI_PASS_VECTOR);
        const __mmask16 in_memory = BUSTER_ABI_LANES_TEST(pass, BUSTER_ABI_PASS_MEMORY) | (wide & unnamed);
        const __mmask16 passed = valid & (__mmask16)~BUSTER_ABI_LANES_TEST(pass, BUSTER_ABI_PASS_IGNORE);
        const __mmask16 uncounted = passed & in_memory & BUSTER_ABI_LANES_TEST(pass, BUSTER_ABI_PASS_UNCOUNTED);
        const __mmask16 counted = passed & (__mmask16)~uncounted;
        const __m512i value = _mm512_srli_epi32(_mm512_and_si512(pass, _mm512_set1_epi32((int)BUSTER_ABI_PASS_VALUE)), BUSTER_ABI_PASS_VALUE_SHIFT);
        const __mmask16 value_member = transparent & in_memory & (__mmask16)~aggregate & _mm512_cmpneq_epi32_mask(value, zero);
        const __mmask16 small = _mm512_cmple_epu32_mask(bytes, _mm512_set1_epi32(BUSTER_ABI_REGISTER_BYTES));
        const __m512i need_integers = _mm512_add_epi32(_mm512_and_si512(pass, one), _mm512_and_si512(_mm512_srli_epi32(pass, 2), one));
        const __m512i need_vectors = _mm512_add_epi32(_mm512_and_si512(_mm512_srli_epi32(pass, 1), one), _mm512_and_si512(_mm512_srli_epi32(pass, 3), one));
        const __mmask16 no_integers = _mm512_cmpeq_epi32_mask(need_integers, zero);
        const __mmask16 no_vectors = _mm512_cmpeq_epi32_mask(need_vectors, zero);
        // A transparent union of a slot of its own is the union to getIndirectResult where clang has no register for its
        // member (its own bytes and alignment), and the member where the member is in memory (the member's size and
        // alignment, the union's bytes).
        const __mmask16 own_union = transparent & (__mmask16)~in_memory;
        const __m512i place_log2 = _mm512_mask_mov_epi32(alignment_log2, own_union, _mm512_max_epu32(own_alignment, slot_log2));
        const __m512i indirect_bytes = _mm512_mask_mov_epi32(bytes, own_union, own_bytes);
        const __mmask16 word = (transparent | aggregate) & _mm512_cmpeq_epi32_mask(indirect_bytes, slot_bytes) & _mm512_cmpeq_epi32_mask(place_log2, slot_log2);
        AbiLanesArguments arguments;
        arguments.need_integers = need_integers;
        arguments.need_vectors = need_vectors;
        arguments.need = _mm512_or_si512(_mm512_slli_epi32(need_integers, 16), _mm512_slli_epi32(need_vectors, 24));
        arguments.counted = counted;
        arguments.in_memory = in_memory;
        arguments.value_general = uncounted & _mm512_cmpeq_epi32_mask(value, _mm512_set1_epi32(BUSTER_ABI_VALUE_GENERAL));
        arguments.value_pair = uncounted & _mm512_cmpeq_epi32_mask(value, _mm512_set1_epi32(BUSTER_ABI_VALUE_PAIR));
        arguments.value_vector = uncounted & _mm512_cmpeq_epi32_mask(value, _mm512_set1_epi32(BUSTER_ABI_VALUE_VECTOR)) & (variadic ? small : (__mmask16)0xffff);
        arguments.value_halves = uncounted & _mm512_cmpeq_epi32_mask(value, _mm512_set1_epi32(BUSTER_ABI_VALUE_HALVES));
        arguments.late_vector = counted & (__mmask16)~in_memory & (__mmask16)~aggregate & no_integers & (__mmask16)~wide_variadic;
        arguments.late_general = counted & (__mmask16)~in_memory & (__mmask16)~(aggregate | pair) & no_vectors & _mm512_cmpeq_epi32_mask(need_integers, one);
        arguments.late_pair = ocl ? counted & pair & (__mmask16)~(aggregate | in_memory) : 0;
        // With no general register free, clang passes an aggregate of 8 bytes or less, aligned to 8 or less, as an
        // integer of its size, MEMORY or not (a GROWN one's copy takes more, a transparent union's GROWN member's too,
        // #3400); one of no size is an i0, which takes none (EMPTY).
        arguments.integer = BUSTER_ABI_LANES_TEST(pass, BUSTER_ABI_PASS_GROWN) | word;
        arguments.integer_register = (__mmask16)~BUSTER_ABI_LANES_TEST(pass, BUSTER_ABI_PASS_EMPTY);
        arguments.wholes = vector | pair;
        arguments.whole_vector = vector & (__mmask16)~wide_variadic;
        arguments.pair = pair;
        arguments.low_general = BUSTER_ABI_LANES_TEST(pass, BUSTER_ABI_PASS_LOW_INTEGER | BUSTER_ABI_PASS_LOW_GENERAL);
        arguments.low_vector = (__mmask16)~arguments.low_general & BUSTER_ABI_LANES_TEST(pass, BUSTER_ABI_PASS_LOW_SSE);
        arguments.packed_low = ocl ? BUSTER_ABI_LANES_TEST(pass, BUSTER_ABI_PASS_LOW_I32) : 0;
        arguments.packed_high = ocl ? BUSTER_ABI_LANES_TEST(pass, BUSTER_ABI_PASS_HIGH_I32) : 0;
        arguments.packed_fallback = 0;
        if (ocl)
        {
            const __m512i storage = _mm512_mask_i32gather_epi32(zero, valid, index, (const void*)abi->storage, 1);
            arguments.packed_fallback = BUSTER_ABI_LANES_TEST(storage, BUSTER_ABI_STORAGE_FALLBACK_I32);
        }
        arguments.high_general = BUSTER_ABI_LANES_TEST(pass, BUSTER_ABI_PASS_HIGH_INTEGER);
        arguments.high_vector = (__mmask16)~arguments.high_general & BUSTER_ABI_LANES_TEST(pass, BUSTER_ABI_PASS_HIGH_SSE);
        // The rules decide from the sums of their last decisions until those are the same, starting from what the
        // prefix sums would take: every argument not in memory its registers, an UNCOUNTED one its value's.
        const __m512i carry = _mm512_set1_epi32((int)counts);
        const __m512i registers_need = _mm512_or_si512(_mm512_or_si512(arguments.need, need_integers), _mm512_slli_epi32(need_vectors, 8));
        __m512i delta = _mm512_maskz_mov_epi32(counted & (__mmask16)~in_memory, registers_need);
        delta = _mm512_mask_add_epi32(delta, arguments.value_general | arguments.value_pair | arguments.value_halves, delta, one);
        delta = _mm512_mask_add_epi32(delta, arguments.value_pair | arguments.value_halves, delta, one);
        delta = _mm512_mask_add_epi32(delta, arguments.value_vector, delta, _mm512_set1_epi32(BUSTER_ABI_LANES_LLVM_VECTOR));
        __m512i before;
        AbiLanesDecision decision;
        __mmask16 changed;
        do
        {
            before = _mm512_sub_epi32(abi_lanes_sum(delta, carry), delta);
            decision = abi_lanes_decide(&arguments, before);
            changed = _mm512_cmpneq_epi32_mask(decision.delta, delta);
            delta = decision.delta;
        } while (changed != 0);
        counts = (uint32_t)_mm_cvtsi128_si32(_mm512_castsi512_si128(_mm512_permutexvar_epi32(_mm512_set1_epi32(BUSTER_ABI_LANES - 1), _mm512_add_epi32(before, delta))));
        // The registers: LLVM's next general ones and vector ones at each lane.
        const __m512i integers = _mm512_and_si512(before, _mm512_set1_epi32(0xff));
        const __m512i vectors = _mm512_and_si512(_mm512_srli_epi32(before, 8), _mm512_set1_epi32(0xff));
        const __m512i first_general = _mm512_permutexvar_epi32(integers, general);
        const __m512i second_general = _mm512_permutexvar_epi32(_mm512_add_epi32(integers, one), general);
        const __m512i first_vector = _mm512_or_si512(vectors, vector_register);
        const __m512i second_vector = _mm512_or_si512(_mm512_add_epi32(vectors, one), vector_register);
        // An eightbyte at a time: its low one (unless it is padding), then its high one.
        const __mmask16 halves = decision.halves;
        const __mmask16 low = halves & (arguments.low_general | arguments.low_vector);
        const __mmask16 high = halves & (arguments.high_general | arguments.high_vector);
        const __mmask16 low_out = low & (__mmask16)~(decision.low_in_general | decision.low_in_vector);
        const __mmask16 high_in = decision.high_in_general | decision.high_in_vector;
        const __mmask16 high_out = high & (__mmask16)~high_in;
        const __mmask16 stacked = low_out | high_out;
        const __mmask16 all_stacked = (low_out | (__mmask16)~low) & (high_out | (__mmask16)~high);
        __m512i first_register = none;
        __m512i second_register = none;
        first_register = _mm512_mask_mov_epi32(first_register,
                                               decision.value_general | decision.value_pair | decision.value_low | decision.late_general | decision.in_register | decision.in_pair |
                                                   decision.low_in_general | (decision.high_in_general & (__mmask16)~low),
                                               first_general);
        first_register = _mm512_mask_mov_epi32(first_register,
                                               decision.value_vector | decision.late_vector | decision.in_vector | decision.low_in_vector | (decision.high_in_vector & (__mmask16)~low),
                                               first_vector);
        // The high eightbyte after a low one, in the register after the low one's if that took one of its class.
        second_register = _mm512_mask_mov_epi32(second_register, decision.value_pair | decision.value_high | decision.in_pair | (decision.high_in_general & low & decision.low_in_general),
                                                second_general);
        second_register = _mm512_mask_mov_epi32(second_register, decision.high_in_general & low & (__mmask16)~decision.low_in_general, first_general);
        second_register = _mm512_mask_mov_epi32(second_register, decision.high_in_vector & low & decision.low_in_vector, second_vector);
        second_register = _mm512_mask_mov_epi32(second_register, decision.high_in_vector & low & (__mmask16)~decision.low_in_vector, first_vector);
        // The stack slots: the lanes LLVM puts there, each one slot (an UNCOUNTED value's HALVES and an eightbyte at a
        // time's two take 8 bytes each, one after the other).
        const __mmask16 value_stack = uncounted & (__mmask16)~(decision.value_general | decision.value_pair | decision.value_vector | arguments.value_halves);
        const __mmask16 value_out = arguments.value_halves & (__mmask16)~decision.value_high;
        const __mmask16 vanishes = decision.integer & (__mmask16)~arguments.integer_register;
        const __mmask16 memory_stacked = decision.memory & (__mmask16)~(vanishes | decision.in_register);
        const __mmask16 whole_registers = decision.in_vector | decision.in_pair;
        const __mmask16 pair_stack = decision.whole & (__mmask16)~whole_registers & pair;
        const __mmask16 vector_stack = decision.whole & (__mmask16)~(whole_registers | pair_stack);
        // A vector LLVM puts on the stack as its value: a slot of its register's width, aligned to it, which holds its
        // payload alone (a record's <size / 8 x double>, its result's part_bytes), PAYLOAD where the C type's bytes run
        // past it.
        __m512i payload = bytes;
        // A transparent union's register value also needs the member's exact payload: its own object may be larger.
        const __mmask16 read_payload = vector_stack | (transparent & (vector | uncounted));
        if (read_payload != 0)
        {
            const __m512i entries = _mm512_slli_epi32(index, 1);
            const __m512i returned = _mm512_mask_i32gather_epi32(zero, read_payload, entries, (const void*)abi->results, 4);
            const __m512i returned_high = _mm512_mask_i32gather_epi32(zero, read_payload, entries, (const void*)((const uint8_t*)abi->results + 4), 4);
            const __m512i part_bytes = _mm512_and_si512(_mm512_srli_epi32(returned, 16), _mm512_set1_epi32(0xff));
            const __mmask16 held = _mm512_cmpeq_epi32_mask(_mm512_and_si512(returned, _mm512_set1_epi32((int)0xff0000ffu)), _mm512_set1_epi32((int)(BUSTER_ABI_RESULT_REGISTERS | (uint32_t)BUSTER_ABI_REGISTER_VECTOR << 24))) &
                                   _mm512_cmpeq_epi32_mask(_mm512_and_si512(returned_high, _mm512_set1_epi32(0xff)), _mm512_set1_epi32(BUSTER_ABI_REGISTER_NONE)) &
                                   _mm512_cmpge_epu32_mask(part_bytes, _mm512_set1_epi32(BUSTER_ABI_REGISTER_BYTES));
            payload = _mm512_mask_mov_epi32(bytes, held, part_bytes);
        }
        const __mmask16 within_16 = _mm512_cmple_epu32_mask(payload, _mm512_set1_epi32(BUSTER_ABI_REGISTER_BYTES));
        const __mmask16 within_32 = _mm512_cmple_epu32_mask(payload, _mm512_set1_epi32(2 * BUSTER_ABI_REGISTER_BYTES));
        const __m512i width_log2 = _mm512_mask_mov_epi32(_mm512_mask_mov_epi32(_mm512_set1_epi32(6), within_32, _mm512_set1_epi32(5)), within_16, _mm512_set1_epi32(4));
        const __m512i width = _mm512_sllv_epi32(one, width_log2);
        // Each slot's bytes and alignment, by the rule that placed it.
        const __m512i memory_bytes = _mm512_mask_mov_epi32(_mm512_mask_mov_epi32(bytes, transparent & (__mmask16)~value_member, own_bytes), decision.integer, slot_bytes);
        __m512i slot = _mm512_mask_mov_epi32(bytes, value_out, _mm512_mask_mov_epi32(slot_bytes, (__mmask16)~decision.value_low, _mm512_set1_epi32(2 * BUSTER_ABI_SLOT_BYTES)));
        slot = _mm512_mask_mov_epi32(slot, memory_stacked, memory_bytes);
        slot = _mm512_mask_mov_epi32(slot, vector_stack, width);
        slot = _mm512_mask_mov_epi32(slot, halves, _mm512_add_epi32(_mm512_maskz_mov_epi32(low_out, slot_bytes), _mm512_maskz_mov_epi32(high_out, slot_bytes)));
        __m512i log2 = _mm512_mask_mov_epi32(alignment_log2, value_out | halves, slot_log2);
        log2 = _mm512_mask_mov_epi32(log2, memory_stacked, place_log2);
        // A PAIR LLVM puts on the stack as an i128, aligned to 16 whatever the record's alignment.
        log2 = _mm512_mask_mov_epi32(log2, pair_stack, _mm512_max_epu32(alignment_log2, _mm512_set1_epi32(4)));
        log2 = _mm512_mask_mov_epi32(log2, vector_stack, width_log2);
        const __mmask16 packed_low = (arguments.packed_low & (value_stack | low_out | (memory_stacked & arguments.late_general))) |
                                      (arguments.packed_fallback & memory_stacked & decision.integer);
        const __mmask16 packed_high = arguments.packed_high & halves & high_out;
        const __mmask16 packed = (packed_low & (__mmask16)~high_out) | (packed_high & (__mmask16)~low_out);
        if (ocl)
        {
            // Clang's byval pointer meets the OpenCL rule before System V's byval stack-copy rule. A pointer assigned
            // to an early register supplies no by-value object for the callee. A packed argument also disagrees with
            // the register and stack offsets a C variadic function's va_start and va_arg use.
            const __mmask16 early = _mm512_cmplt_epu32_mask(integers, _mm512_set1_epi32(4));
            const __mmask16 byval = memory_stacked & aggregate & (__mmask16)~decision.integer;
            call_flags |= (early & byval) != 0 ? BUSTER_ABI_OCL_BYVAL_REGISTER : 0;
            call_flags |= variadic && (packed_low | packed_high) != 0 ? BUSTER_ABI_OCL_VARIADIC_I32 : 0;
        }
        slot = _mm512_mask_mov_epi32(slot, packed, _mm512_set1_epi32(4));
        log2 = _mm512_mask_mov_epi32(log2, packed, _mm512_set1_epi32(2));
        const __mmask16 placed = value_stack | value_out | memory_stacked | pair_stack | vector_stack | (halves & stacked);
        __m512i low_offsets;
        __m512i high_offsets;
        const __mmask16 separate = (packed_low | packed_high) & low_out & high_out;
        if (separate != 0)
        {
            const __m512i four = _mm512_set1_epi32(4);
            const __m512i two = _mm512_set1_epi32(2);
            const __m512i first_slot = _mm512_mask_blend_epi32(packed_low, slot_bytes, four);
            const __m512i first_log2 = _mm512_mask_blend_epi32(packed_low, slot_log2, two);
            const __m512i second_slot = _mm512_mask_blend_epi32(packed_high, slot_bytes, four);
            const __m512i second_log2 = _mm512_mask_blend_epi32(packed_high, slot_log2, two);
            __m512i gap;
            abi_lanes_place_ocl(placed, separate, _mm512_mask_mov_epi32(slot, separate, first_slot),
                                _mm512_mask_mov_epi32(log2, separate, first_log2), second_slot, second_log2,
                                &stack, &area, &low_offsets, &high_offsets, &gap);
            first_register = _mm512_mask_mov_epi32(first_register, separate, gap);
        }
        else
        {
            abi_lanes_place(placed, slot, log2, &stack, &area, &low_offsets, &high_offsets);
        }
        // The kinds.
        const __m512i registers_kind = _mm512_set1_epi32(BUSTER_ABI_LOCATION_REGISTERS);
        const __m512i stack_kind = _mm512_set1_epi32(BUSTER_ABI_LOCATION_STACK);
        const __m512i split_kind = _mm512_set1_epi32(BUSTER_ABI_LOCATION_SPLIT);
        const __mmask16 split = (decision.value_low & (__mmask16)~decision.value_high) | (halves & stacked & (__mmask16)~all_stacked);
        const __mmask16 on_stack = placed & (__mmask16)~split;
        const __mmask16 in_registers = passed & (__mmask16)~(placed | vanishes);
        __m512i kind = _mm512_maskz_mov_epi32(in_registers, registers_kind);
        kind = _mm512_mask_mov_epi32(kind, on_stack, stack_kind);
        kind = _mm512_mask_mov_epi32(kind, split, split_kind);
        kind = _mm512_mask_mov_epi32(kind, separate, _mm512_set1_epi32(BUSTER_ABI_LOCATION_STACK_PARTS));
        // The flags: the extension, then LOW (an integer of 8 bytes, the low eightbyte alone of a transparent union larger
        // than it, or the low eightbyte alone in its slot, of a value larger than it), PAYLOAD, HIGH and FIRST (a
        // transparent union past 16 bytes in its member's registers, eightbytes' slots or value's slot: those of its
        // first 16 bytes).
        const __m512i value_bytes = _mm512_mask_mov_epi32(bytes, transparent, own_bytes);
        const __mmask16 integer_low = decision.integer & (__mmask16)~decision.in_register & _mm512_cmpgt_epu32_mask(own_bytes, slot_bytes);
        const __mmask16 halves_low = halves & (__mmask16)~high & stacked & _mm512_cmpgt_epu32_mask(value_bytes, slot_bytes);
        const __mmask16 own_slot = decision.memory & (__mmask16)~(decision.integer | value_member);
        const __mmask16 single_value = vector | (value_member & (_mm512_cmpeq_epi32_mask(value, _mm512_set1_epi32(BUSTER_ABI_VALUE_GENERAL)) |
                                                               _mm512_cmpeq_epi32_mask(value, _mm512_set1_epi32(BUSTER_ABI_VALUE_VECTOR)) |
                                                               _mm512_cmpeq_epi32_mask(value, _mm512_set1_epi32(BUSTER_ABI_VALUE_X87))));
        const __mmask16 first_bytes = (in_registers | placed) & (__mmask16)~own_slot &
                                      ((__mmask16)~single_value | _mm512_cmple_epu32_mask(payload, _mm512_set1_epi32(BUSTER_ABI_REGISTER_BYTES))) &
                                      _mm512_cmpgt_epu32_mask(own_bytes, _mm512_set1_epi32(BUSTER_ABI_REGISTER_BYTES));
        __m512i flags = _mm512_and_si512(_mm512_srli_epi32(pass, 10), _mm512_set1_epi32(BUSTER_ABI_FLAG_SIGN | BUSTER_ABI_FLAG_ZERO));
        flags = _mm512_mask_or_epi32(flags, integer_low | halves_low, flags, _mm512_set1_epi32(BUSTER_ABI_FLAG_LOW));
        flags = _mm512_mask_or_epi32(flags, packed, flags, _mm512_set1_epi32(BUSTER_ABI_FLAG_PACKED_I32));
        flags = _mm512_mask_or_epi32(flags, vector_stack & _mm512_cmplt_epu32_mask(payload, bytes), flags, _mm512_set1_epi32(BUSTER_ABI_FLAG_PAYLOAD));
        flags = _mm512_mask_or_epi32(flags, halves & (__mmask16)~low, flags, _mm512_set1_epi32(BUSTER_ABI_FLAG_HIGH));
        flags = _mm512_mask_or_epi32(flags, first_bytes, flags, _mm512_set1_epi32(BUSTER_ABI_FLAG_FIRST));
        // One scalar or vector value, in a register or LLVM's own slot, carries its exact prefix. This includes atomic
        // scalars whose MEMORY class clang leaves to LLVM, and wide vectors in named variadic calls. Ordinary byval
        // slots still copy the union whole. Pairs and split halves keep FIRST and their eightbyte flags.
        const __mmask16 prefix = transparent & single_value & (in_registers | placed) & (__mmask16)~(own_slot | packed) &
                                 _mm512_cmpgt_epu32_mask(own_bytes, payload);
        flags = _mm512_mask_mov_epi32(flags, prefix, _mm512_or_si512(payload, _mm512_set1_epi32(BUSTER_ABI_FLAG_PREFIX)));
        flags = _mm512_mask_mov_epi32(flags, separate, _mm512_mask_blend_epi32(packed_high, _mm512_set1_epi32(BUSTER_ABI_FLAG_LOW),
                                                                            _mm512_set1_epi32(BUSTER_ABI_FLAG_HIGH)));
        // The locations: the offset, then the registers, kind and flags, a byte each.
        const __m512i fields = _mm512_or_si512(_mm512_or_si512(first_register, _mm512_slli_epi32(second_register, 8)), _mm512_or_si512(_mm512_slli_epi32(kind, 16), _mm512_slli_epi32(flags, 24)));
        const __m512i offsets = _mm512_inserti64x4(_mm512_castsi256_si512(_mm512_cvtepi64_epi32(low_offsets)), _mm512_cvtepi64_epi32(high_offsets), 1);
        _mm512_mask_storeu_epi64(locations + first + base, (__mmask8)valid, _mm512_permutex2var_epi32(offsets, interleave_low, fields));
        _mm512_mask_storeu_epi64(locations + first + base + 8, (__mmask8)(valid >> 8), _mm512_permutex2var_epi32(offsets, interleave_high, fields));
    }
#undef BUSTER_ABI_LANES_TEST
    AbiCall* totals = calls + call;
    totals->stack_bytes = (uint32_t)stack;
    totals->stack_alignment_log2 = (uint8_t)area;
    totals->integer_registers = (uint8_t)(counts & 0xff);
    totals->vector_registers = (uint8_t)(counts >> 8 & 0xff);
    totals->flags = call_flags;
}

// The arguments abi_assign marks at a time, on its stack, and the calls it leaves to abi_assign_lanes at a time.
#define BUSTER_ABI_ASSIGN_WINDOW 1024
#define BUSTER_ABI_ASSIGN_DEFERRED 64
// The byte past a window's marks and the START after them, which no lane's loads reach.
#define BUSTER_ABI_ASSIGN_SPARE (BUSTER_ABI_ASSIGN_WINDOW + BUSTER_ABI_LANES + 1)

// The deferred calls, one at a time.
static void abi_assign_deferred(const AbiTable* abi, AbiSignatures signatures, const uint32_t* deferred, const uint64_t* firsts, uint32_t count, AbiLocation* locations,
                                AbiCall* calls)
{
    for (uint32_t d = 0; d < count; d += 1)
    {
        abi_assign_lanes(abi, signatures, deferred[d], firsts[d], locations, calls);
    }
}

// The vector path: every call's arguments in order, 16 at a time whatever call they belong to. Within each call's
// segment, prefix sums of the registers each argument needs (general ones in a lane's low half, vector ones in its
// high half, the hidden pointer's at the call's first lane) give each argument its first register of each class, and
// prefix sums of the slot sizes of those on the stack their offsets. That is exactly the assignment unless:
//   - an argument doesn't fit while a register it needs is still free (a two-eightbyte one with one free, or one of
//     both classes with one class full), which the sums count as used though it stays free for the arguments after;
//   - a stack argument's alignment doesn't divide the offset the sums give it, so the per-call rules would pad before it, or is
//     more than 32 bits hold;
//   - an argument is UNCOUNTED, whose registers clang doesn't count but LLVM does, or a named WIDE one of a variadic
//     call, the reverse;
//   - a stack argument is EMPTY or GROWN, whose slot depends on clang's count, or one is LOW_GENERAL, whose low
//     eightbyte clang counts as SSE and LLVM puts in a general register, or the result is one LLVM demotes to a hidden
//     pointer, which clang doesn't count (DEMOTED);
//   - the call has more than BUSTER_ABI_COUNTED_ARGUMENTS arguments, whose sums 16 bits a class can't hold;
// and the calls with one of those (rare in compiled code) go to the per-call kernel, abi_assign_lanes, which assigns such
// a call's arguments 16 at a time.
// No loop goes over a call's arguments: the setup marks each call's first argument and its first unnamed one, and the
// lanes take their call's marks with a segmented OR scan; a call ends where the next argument starts one, and there the
// scans' inclusive values are its totals, which a last pass over the calls reads.
static void abi_assign(const AbiTable* abi, AbiSignatures signatures, AbiLocation* locations, AbiCall* calls)
{
    uint64_t total = 0;
    for (uint32_t c = 0; c < signatures.count; c += 1)
    {
        total += signatures.counts[c];
    }
    // A window's marks (and past its last argument a START where a call starts there), and at each call's last argument
    // in it the call's register counts, stack bytes and ORed alignments; and the calls left to abi_assign_lanes.
    _Alignas(64) uint8_t marks[BUSTER_ABI_ASSIGN_SPARE + 1];
    _Alignas(64) uint32_t end_registers[BUSTER_ABI_ASSIGN_WINDOW + BUSTER_ABI_LANES];
    _Alignas(64) uint32_t end_stack[BUSTER_ABI_ASSIGN_WINDOW + BUSTER_ABI_LANES];
    _Alignas(64) uint32_t end_alignment[BUSTER_ABI_ASSIGN_WINDOW + BUSTER_ABI_LANES];
    uint32_t deferred[BUSTER_ABI_ASSIGN_DEFERRED];
    uint64_t deferred_firsts[BUSTER_ABI_ASSIGN_DEFERRED];
    uint32_t deferred_count = 0;
    // The next call to set up and its first argument, the unnamed mark of one that started in an earlier window, and the
    // next call whose totals come and its first argument.
    uint32_t setup = 0;
    uint64_t setup_first = 0;
    uint64_t pending_unnamed = UINT64_MAX;
    uint32_t ending = 0;
    uint64_t ending_first = 0;
    const __m512i zero = _mm512_setzero_si512();
    const __m512i general = _mm512_setr_epi32(BUSTER_ABI_RDI, BUSTER_ABI_RSI, BUSTER_ABI_RDX, BUSTER_ABI_RCX, BUSTER_ABI_R8, BUSTER_ABI_R9, BUSTER_ABI_REGISTER_NONE,
                                              BUSTER_ABI_REGISTER_NONE, BUSTER_ABI_REGISTER_NONE, BUSTER_ABI_REGISTER_NONE, BUSTER_ABI_REGISTER_NONE, BUSTER_ABI_REGISTER_NONE,
                                              BUSTER_ABI_REGISTER_NONE, BUSTER_ABI_REGISTER_NONE, BUSTER_ABI_REGISTER_NONE, BUSTER_ABI_REGISTER_NONE);
    const __m512i low_halves = _mm512_set1_epi32(0xffff);
    const __m512i last_lane = _mm512_set1_epi32(BUSTER_ABI_LANES - 1);
    const __m512i interleave_low = _mm512_setr_epi32(0, 16, 1, 17, 2, 18, 3, 19, 4, 20, 5, 21, 6, 22, 7, 23);
    const __m512i interleave_high = _mm512_setr_epi32(8, 24, 9, 25, 10, 26, 11, 27, 12, 28, 13, 29, 14, 30, 15, 31);
    const __m512i none = _mm512_set1_epi32(BUSTER_ABI_REGISTER_NONE);
    __m512i carry_marks = zero;
    __m512i carry_registers = zero;
    __m512i carry_stack = zero;
    __m512i carry_alignment = zero;
    for (uint64_t window = 0; window < total; window += BUSTER_ABI_ASSIGN_WINDOW)
    {
        const uint64_t window_end = total - window > BUSTER_ABI_ASSIGN_WINDOW ? window + BUSTER_ABI_ASSIGN_WINDOW : total;
        // The setup of the calls that start in the window: each call's result and starting totals and its marks. A call
        // without arguments marks nothing (its first argument is the next call's, or past the last).
        // Only the window's marks and the START past them: a single call clears a few bytes, not the whole window.
        memset(marks, 0, window_end - window + BUSTER_ABI_LANES + 1);
        if (pending_unnamed < window_end)
        {
            marks[pending_unnamed - window] |= BUSTER_ABI_LANE_UNNAMED;
            pending_unnamed = UINT64_MAX;
        }
        for (; setup < signatures.count && setup_first < window_end; setup += 1)
        {
            const uint32_t count = signatures.counts[setup];
            const uint32_t named = signatures.named[setup] < count ? signatures.named[setup] : count;
            const AbiReturn result = abi->results[signatures.results[setup] >> BUSTER_TYPE_INDEX_SHIFT];
            const bool hidden = result.kind == BUSTER_ABI_RESULT_MEMORY;
            const bool demoted = hidden && (result.flags & BUSTER_ABI_FLAG_DEMOTED) != 0;
            calls[setup] = (AbiCall){
                .stack_bytes = 0,
                .stack_alignment_log2 = BUSTER_ABI_STACK_ALIGNMENT_LOG2,
                .integer_registers = hidden ? 1 : 0,
                .vector_registers = 0,
                .flags = 0,
                .result = result,
            };
            const uint32_t starting = BUSTER_ABI_LANE_START | (hidden ? BUSTER_ABI_LANE_HIDDEN : 0) | (demoted ? BUSTER_ABI_LANE_DEMOTED : 0) |
                                      ((signatures.variadic[setup] & BUSTER_ABI_SIGNATURE_VARIADIC) != 0 ? BUSTER_ABI_LANE_VARIADIC : 0) | (count > BUSTER_ABI_COUNTED_ARGUMENTS ? BUSTER_ABI_LANE_LONG : 0);
            marks[setup_first - window] |= (uint8_t)(count != 0 ? starting : 0);
            const uint64_t unnamed = setup_first + named;
            // Without a branch, which a quarter of the calls (variadic, at random) mispredict: an unnamed mark outside
            // the window waits, and a call without one marks the spare byte past the window's marks, which no lane reads.
            const bool has_unnamed = named < count;
            const bool here = has_unnamed && unnamed < window_end;
            marks[here ? unnamed - window : BUSTER_ABI_ASSIGN_SPARE] |= BUSTER_ABI_LANE_UNNAMED;
            pending_unnamed = has_unnamed && !here ? unnamed : pending_unnamed;
            setup_first += count;
        }
        // Past the window's last argument, a START where a call starts there (or the arguments end).
        marks[window_end - window] |= (uint8_t)(window_end == total || setup_first == window_end ? BUSTER_ABI_LANE_START : 0);
        for (uint64_t base = window; base < window_end; base += BUSTER_ABI_LANES)
        {
            const uint8_t* lane_mark = marks + (base - window);
            const uint64_t remaining = window_end - base;
            const __mmask16 valid = remaining >= BUSTER_ABI_LANES ? (__mmask16)0xffff : (__mmask16)((1u << remaining) - 1);
            const __m512i indices = _mm512_srli_epi32(_mm512_maskz_loadu_epi32(valid, signatures.arguments + base), BUSTER_TYPE_INDEX_SHIFT);
            const __m512i pass = _mm512_mask_i32gather_epi32(zero, valid, indices, abi->pass, 4);
            const __m512i bytes = _mm512_mask_i32gather_epi32(zero, valid, indices, abi->stack_bytes, 4);
            // Each lane's marks, its call's (the segment's, from its first lane), and the lanes whose next argument
            // starts a call: the calls' last ones.
            const __m512i lane_marks = _mm512_cvtepu8_epi32(_mm_maskz_loadu_epi8(valid, lane_mark));
            const __mmask16 starts = _mm512_test_epi32_mask(lane_marks, _mm512_set1_epi32(BUSTER_ABI_LANE_START));
            const __mmask16 ends = _mm512_test_epi32_mask(_mm512_cvtepu8_epi32(_mm_maskz_loadu_epi8(valid, lane_mark + 1)), _mm512_set1_epi32(BUSTER_ABI_LANE_START));
            const AbiScan scan = abi_scan(starts);
            const __m512i call_marks = abi_scan_or(_mm512_and_si512(lane_marks, _mm512_set1_epi32(BUSTER_ABI_LANE_UNNAMED | BUSTER_ABI_LANE_VARIADIC)), scan, carry_marks);
            carry_marks = _mm512_permutexvar_epi32(last_lane, call_marks);
            const __mmask16 unnamed = _mm512_test_epi32_mask(call_marks, _mm512_set1_epi32(BUSTER_ABI_LANE_UNNAMED));
            const __mmask16 variadic = _mm512_test_epi32_mask(call_marks, _mm512_set1_epi32(BUSTER_ABI_LANE_VARIADIC));
            const __mmask16 hidden = _mm512_test_epi32_mask(lane_marks, _mm512_set1_epi32(BUSTER_ABI_LANE_HIDDEN));
            const __mmask16 ignore = _mm512_test_epi32_mask(pass, _mm512_set1_epi32(BUSTER_ABI_PASS_IGNORE));
            const __mmask16 uncounted = _mm512_test_epi32_mask(pass, _mm512_set1_epi32(BUSTER_ABI_PASS_UNCOUNTED));
            const __mmask16 in_memory = _mm512_test_epi32_mask(pass, _mm512_set1_epi32(BUSTER_ABI_PASS_MEMORY)) |
                                        (_mm512_test_epi32_mask(pass, _mm512_set1_epi32(BUSTER_ABI_PASS_WIDE)) & unnamed);
            const __mmask16 counted = valid & (__mmask16)~in_memory;
            // The registers each argument needs, as clang counts them.
            const __m512i low_integer = _mm512_and_si512(pass, _mm512_set1_epi32(1));
            const __m512i low_sse = _mm512_and_si512(_mm512_srli_epi32(pass, 1), _mm512_set1_epi32(1));
            const __m512i high_integer = _mm512_and_si512(_mm512_srli_epi32(pass, 2), _mm512_set1_epi32(1));
            const __m512i high_sse = _mm512_and_si512(_mm512_srli_epi32(pass, 3), _mm512_set1_epi32(1));
            const __m512i need_integers = _mm512_maskz_add_epi32(counted, low_integer, high_integer);
            const __m512i need_vectors = _mm512_maskz_add_epi32(counted, low_sse, high_sse);
            const __m512i need = _mm512_add_epi32(need_integers, _mm512_slli_epi32(need_vectors, 16));
            const __m512i inclusive = abi_scan_add(_mm512_mask_add_epi32(need, hidden, need, _mm512_set1_epi32(1)), scan, carry_registers);
            carry_registers = _mm512_permutexvar_epi32(last_lane, inclusive);
            const __m512i exclusive = _mm512_sub_epi32(inclusive, need);
            const __m512i exclusive_integers = _mm512_and_si512(exclusive, low_halves);
            const __m512i exclusive_vectors = _mm512_srli_epi32(exclusive, 16);
            // Each class only where the argument needs it: a long fits after nine doubles, whose sum is past 8 (the
            // benchmark found the vector path left 23% of its arguments to the per-call path before, and 5% so).
            const __mmask16 integers_fit = (__mmask16)~_mm512_test_epi32_mask(need_integers, need_integers) |
                                           _mm512_cmple_epu32_mask(_mm512_add_epi32(exclusive_integers, need_integers), _mm512_set1_epi32(BUSTER_ABI_INTEGER_ARGUMENTS));
            const __mmask16 vectors_fit = (__mmask16)~_mm512_test_epi32_mask(need_vectors, need_vectors) |
                                          _mm512_cmple_epu32_mask(_mm512_add_epi32(exclusive_vectors, need_vectors), _mm512_set1_epi32(BUSTER_ABI_VECTOR_ARGUMENTS));
            const __mmask16 fits = integers_fit & vectors_fit;
            const __mmask16 spills = _mm512_test_epi32_mask(need, need) & (__mmask16)~fits;
            const __mmask16 inexact = spills & ((_mm512_test_epi32_mask(need_integers, need_integers) &
                                                 _mm512_cmplt_epu32_mask(exclusive_integers, _mm512_set1_epi32(BUSTER_ABI_INTEGER_ARGUMENTS))) |
                                                (_mm512_test_epi32_mask(need_vectors, need_vectors) &
                                                 _mm512_cmplt_epu32_mask(exclusive_vectors, _mm512_set1_epi32(BUSTER_ABI_VECTOR_ARGUMENTS))));
            const __mmask16 on_stack = (in_memory | spills) & valid & (__mmask16)~ignore;
            // The stack slots and their alignments (each a power of two of at least 8; 2^32 doesn't fit a lane).
            const __m512i slot_log2 = _mm512_srli_epi32(_mm512_and_si512(pass, _mm512_set1_epi32((int)BUSTER_ABI_PASS_ALIGNMENT)), BUSTER_ABI_PASS_ALIGNMENT_SHIFT);
            const __m512i slot_alignment = _mm512_sllv_epi32(_mm512_set1_epi32(1), slot_log2);
            const __mmask16 huge = on_stack & _mm512_cmpgt_epu32_mask(slot_log2, _mm512_set1_epi32(31));
            const __m512i slot_bytes = _mm512_maskz_mov_epi32(on_stack, bytes);
            const __m512i stack_inclusive = abi_scan_add(slot_bytes, scan, carry_stack);
            carry_stack = _mm512_permutexvar_epi32(last_lane, stack_inclusive);
            const __m512i stack_exclusive = _mm512_sub_epi32(stack_inclusive, slot_bytes);
            const __mmask16 padded = on_stack & _mm512_test_epi32_mask(stack_exclusive, _mm512_sub_epi32(slot_alignment, _mm512_set1_epi32(1)));
            // A named wide vector in a variadic call: clang counts a register that LLVM doesn't give it. And one on the
            // stack whose slot depends on clang's count: of no size, which may take none (EMPTY), or a GROWN one.
            const __mmask16 wide_named = _mm512_test_epi32_mask(pass, _mm512_set1_epi32(BUSTER_ABI_PASS_WIDE)) & variadic & (__mmask16)~unnamed;
            const __mmask16 empty = on_stack & _mm512_test_epi32_mask(pass, _mm512_set1_epi32((int)(BUSTER_ABI_PASS_EMPTY | BUSTER_ABI_PASS_GROWN)));
            const __mmask16 general_low = _mm512_test_epi32_mask(pass, _mm512_set1_epi32((int)BUSTER_ABI_PASS_LOW_GENERAL));
            // DEMOTED and LONG mark a call's first lane, and its ORed alignments take them to its last.
            const __mmask16 demoted = _mm512_test_epi32_mask(lane_marks, _mm512_set1_epi32(BUSTER_ABI_LANE_DEMOTED));
            const __mmask16 long_call = _mm512_test_epi32_mask(lane_marks, _mm512_set1_epi32(BUSTER_ABI_LANE_LONG));
            // A transparent union of a slot of its own (AbiTable.transparent): its member's classes, the per-call kernel's.
            const __m512i transparent = _mm512_mask_i32gather_epi32(zero, valid, indices, abi->transparent, 4);
            const __mmask16 transparent_lanes = _mm512_test_epi32_mask(transparent, transparent);
            const __mmask16 deferred_lanes = valid & (uncounted | inexact | padded | huge | wide_named | empty | general_low | demoted | long_call | transparent_lanes);
            // The alignments ORed (the highest bit is the largest), with DEFERRED for a lane the per-call kernel must assign.
            const __m512i stacked_alignment = _mm512_maskz_mov_epi32(on_stack, slot_alignment);
            const __m512i alignments = _mm512_mask_or_epi32(stacked_alignment, deferred_lanes, stacked_alignment, _mm512_set1_epi32(BUSTER_ABI_LANE_DEFERRED));
            const __m512i alignment_inclusive = abi_scan_or(alignments, scan, carry_alignment);
            carry_alignment = _mm512_permutexvar_epi32(last_lane, alignment_inclusive);
            // The registers: the low eightbyte's, then the high one's (first for a value whose low one is padding).
            const __mmask16 low_integer_lanes = _mm512_test_epi32_mask(low_integer, low_integer);
            const __mmask16 low_sse_lanes = _mm512_test_epi32_mask(low_sse, low_sse);
            const __mmask16 has_low = low_integer_lanes | low_sse_lanes;
            const __m512i first_general = _mm512_permutexvar_epi32(_mm512_min_epu32(exclusive_integers, _mm512_set1_epi32(15)), general);
            const __m512i second_general = _mm512_permutexvar_epi32(_mm512_min_epu32(_mm512_add_epi32(exclusive_integers, low_integer), _mm512_set1_epi32(15)), general);
            const __m512i first_vector = _mm512_or_si512(exclusive_vectors, _mm512_set1_epi32(BUSTER_ABI_REGISTER_VECTOR));
            const __m512i second_vector = _mm512_or_si512(_mm512_add_epi32(exclusive_vectors, low_sse), _mm512_set1_epi32(BUSTER_ABI_REGISTER_VECTOR));
            const __m512i low_register = _mm512_mask_mov_epi32(_mm512_mask_mov_epi32(none, low_sse_lanes, first_vector), low_integer_lanes, first_general);
            const __m512i high_register = _mm512_mask_mov_epi32(_mm512_mask_mov_epi32(none, _mm512_test_epi32_mask(high_sse, high_sse), second_vector),
                                                                _mm512_test_epi32_mask(high_integer, high_integer), second_general);
            const __mmask16 in_registers = valid & (__mmask16)~on_stack & (__mmask16)~ignore;
            const __m512i first_register = _mm512_mask_mov_epi32(none, in_registers, _mm512_mask_mov_epi32(high_register, has_low, low_register));
            const __m512i second_register = _mm512_mask_mov_epi32(none, in_registers & has_low, high_register);
            const __m512i kind = _mm512_mask_mov_epi32(_mm512_maskz_mov_epi32(in_registers, _mm512_set1_epi32(BUSTER_ABI_LOCATION_REGISTERS)), on_stack,
                                                       _mm512_set1_epi32(BUSTER_ABI_LOCATION_STACK));
            const __m512i extension = _mm512_and_si512(_mm512_srli_epi32(pass, 10), _mm512_set1_epi32(BUSTER_ABI_FLAG_SIGN | BUSTER_ABI_FLAG_ZERO));
            const __m512i location_flags = _mm512_mask_or_epi32(extension, in_registers & (__mmask16)~has_low, extension, _mm512_set1_epi32(BUSTER_ABI_FLAG_HIGH));
            const __m512i word = _mm512_or_si512(_mm512_or_si512(first_register, _mm512_slli_epi32(second_register, 8)),
                                                 _mm512_or_si512(_mm512_slli_epi32(kind, 16), _mm512_slli_epi32(location_flags, 24)));
            const __m512i offset = _mm512_maskz_mov_epi32(on_stack, stack_exclusive);
            _mm512_mask_storeu_epi64(locations + base, (__mmask8)valid, _mm512_permutex2var_epi32(offset, interleave_low, word));
            _mm512_mask_storeu_epi64(locations + base + 8, (__mmask8)(valid >> 8), _mm512_permutex2var_epi32(offset, interleave_high, word));
            // The totals of the calls that end here, at their last arguments, which the pass over the window's calls
            // reads (stored in place, not compressed: a compressing store's loads right after it wait on it, and a loop
            // over a vector's calls mispredicts its count, together 25% per argument on the 9700X).
            _mm512_mask_storeu_epi32(end_registers + (base - window), ends, inclusive);
            _mm512_mask_storeu_epi32(end_stack + (base - window), ends, stack_inclusive);
            _mm512_mask_storeu_epi32(end_alignment + (base - window), ends, alignment_inclusive);
        }
        // Each call that ends in the window, its totals from its last argument (a call without arguments keeps its
        // starting ones), and the calls with a deferred argument to abi_assign_lanes. A call without arguments at the
        // window's end waits for the setup of the next window, or for the last pass.
        while (ending < setup && ending_first + signatures.counts[ending] <= window_end)
        {
            const uint32_t count = signatures.counts[ending];
            const bool has = count != 0;
            const uint64_t last = has ? ending_first + count - 1 - window : 0;
            const uint32_t registers = end_registers[last];
            const uint32_t alignment = end_alignment[last];
            const uint32_t integers = registers & 0xffff;
            const uint32_t vectors = registers >> 16;
            const uint32_t largest = 31 - (uint32_t)__builtin_clz(alignment | 1);
            AbiCall* call = calls + ending;
            call->stack_bytes = has ? end_stack[last] : 0;
            call->stack_alignment_log2 = (uint8_t)(has && largest > BUSTER_ABI_STACK_ALIGNMENT_LOG2 ? largest : BUSTER_ABI_STACK_ALIGNMENT_LOG2);
            call->integer_registers = has ? (uint8_t)(integers < BUSTER_ABI_INTEGER_ARGUMENTS ? integers : BUSTER_ABI_INTEGER_ARGUMENTS) : call->integer_registers;
            call->vector_registers = has ? (uint8_t)(vectors < BUSTER_ABI_VECTOR_ARGUMENTS ? vectors : BUSTER_ABI_VECTOR_ARGUMENTS) : 0;
            deferred[deferred_count] = ending;
            deferred_firsts[deferred_count] = ending_first;
            const bool ocl = (signatures.variadic[ending] & BUSTER_ABI_SIGNATURE_INTEL_OCL) != 0;
            deferred_count += has && ((alignment & BUSTER_ABI_LANE_DEFERRED) != 0 || ocl) ? 1 : 0;
            ending_first += count;
            ending += 1;
            if (deferred_count == BUSTER_ABI_ASSIGN_DEFERRED)
            {
                abi_assign_deferred(abi, signatures, deferred, deferred_firsts, deferred_count, locations, calls);
                deferred_count = 0;
            }
        }
    }
    abi_assign_deferred(abi, signatures, deferred, deferred_firsts, deferred_count, locations, calls);
    // The calls past the last argument, which have none.
    for (; setup < signatures.count; setup += 1)
    {
        const AbiReturn result = abi->results[signatures.results[setup] >> BUSTER_TYPE_INDEX_SHIFT];
        const bool hidden = result.kind == BUSTER_ABI_RESULT_MEMORY;
        calls[setup] = (AbiCall){
            .stack_bytes = 0,
            .stack_alignment_log2 = BUSTER_ABI_STACK_ALIGNMENT_LOG2,
            .integer_registers = hidden ? 1 : 0,
            .vector_registers = 0,
            .flags = 0,
            .result = result,
        };
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// va_arg

// clang's EmitVAArg's plan: the type classified as an unnamed argument; from the save area what is passed in registers,
// from the overflow area the rest, which it aligns to the type's alignment as va_arg names it (an aligned typedef's
// included) when that is more than 8.
static AbiVaArg abi_va_arg(const AbiTable* abi, const TypeTable* table, TypeId type)
{
    const uint32_t index = type >> BUSTER_TYPE_INDEX_SHIFT;
    const uint32_t pass = abi->pass[index];
    // EmitVAArg aligns the overflow area to the canonical type's alignment: an aligned typedef's attribute doesn't count.
    const uint32_t alignment_log2 = table->types.alignment_log2[abi_resolved_index(table, type)];
    AbiVaArg result = {
        .kind = BUSTER_ABI_LOCATION_STACK,
        .integer_registers = 0,
        .vector_registers = 0,
        .sources = {
            BUSTER_ABI_VA_NONE,
            BUSTER_ABI_VA_NONE,
        },
        .flags = 0,
        .overflow_alignment_log2 = (uint8_t)(alignment_log2 > BUSTER_ABI_SLOT_LOG2 ? alignment_log2 : BUSTER_ABI_SLOT_LOG2),
        .stack_bytes = (uint32_t)((table->types.size[abi_resolved_index(table, type)] + BUSTER_ABI_SLOT_BYTES - 1) & ~(uint64_t)(BUSTER_ABI_SLOT_BYTES - 1)),
    };
    if ((pass & BUSTER_ABI_PASS_IGNORE) != 0)
    {
        result.kind = BUSTER_ABI_LOCATION_IGNORE;
    }
    else if ((pass & (BUSTER_ABI_PASS_MEMORY | BUSTER_ABI_PASS_WIDE)) == 0)
    {
        result.kind = BUSTER_ABI_LOCATION_REGISTERS;
        result.integer_registers = (uint8_t)(((pass & BUSTER_ABI_PASS_LOW_INTEGER) != 0 ? 1 : 0) + ((pass & BUSTER_ABI_PASS_HIGH_INTEGER) != 0 ? 1 : 0));
        result.vector_registers = (uint8_t)(((pass & BUSTER_ABI_PASS_LOW_SSE) != 0 ? 1 : 0) + ((pass & BUSTER_ABI_PASS_HIGH_SSE) != 0 ? 1 : 0));
        result.sources[0] = (pass & BUSTER_ABI_PASS_LOW_INTEGER) != 0 ? BUSTER_ABI_VA_GENERAL : (pass & BUSTER_ABI_PASS_LOW_SSE) != 0 ? BUSTER_ABI_VA_VECTOR : BUSTER_ABI_VA_NONE;
        result.sources[1] = (pass & BUSTER_ABI_PASS_HIGH_INTEGER) != 0 ? BUSTER_ABI_VA_GENERAL : (pass & BUSTER_ABI_PASS_HIGH_SSE) != 0 ? BUSTER_ABI_VA_VECTOR : BUSTER_ABI_VA_NONE;
        result.flags = (pass & (BUSTER_ABI_PASS_LOW_INTEGER | BUSTER_ABI_PASS_LOW_SSE)) == 0 ? BUSTER_ABI_FLAG_HIGH : 0;
    }
    return result;
}
