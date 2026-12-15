// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The typed stream's rules (#3817): tier0_validate, whether a function's stream (typed_stream.h) keeps them, and the
// helpers it shares with Tier 0's code generation, which takes only a stream tier0_validate accepts. The vector path
// (#569) checks 64 entries at a time and leaves what it doesn't take to the scalar validator (tier0_validate_scalar), a
// stack machine over the stream's classes, so that a refusal is always the scalar one's.
//
// Include after x86_64_encoder.c, lane.c, x86_semantics.c and calling_convention.c; every function in it is static.
//
// Layout, in this order:
//   - What the validator shares with Tier 0: the frame's and the calls' rules (tier0_frame_input_valid,
//     tier0_calls_valid), the classes, the kinds' shapes (tier0_shapes), the inline assembly bodies and the vector
//     operations' rows (tier0_operation_place, tier0_operation_masks).
//   - Validation: Tier0Validator and tier0_validate_scalar.
//   - Validation's vector path and tier0_validate.

#ifndef BUSTER_TYPED_STREAM_INCLUDED
#define BUSTER_TYPED_STREAM_INCLUDED

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <string.h>
#include "host_isa.h"
#include "buster/compiler/typed_stream.h"

// ---------------------------------------------------------------------------------------------------------------------
// What the validator shares with Tier 0

// Whether local `local` is an object in the frame (Tier0Function.local_sizes).
static bool tier0_is_object(const Tier0Function* function, uint64_t local)
{
    return function->local_sizes != 0 && function->local_sizes[local] != 0;
}

static bool tier0_parameters_valid(const Tier0Function* function);
static bool tier0_aggregates_valid(const Tier0Function* function);
static bool tier0_preserve_valid(const Tier0Function* function);
static bool tier0_asm_bodies_valid(const Tier0Function* function);

// The optional frame descriptors are checked even when unused. The typed stream itself retains tier0_validate's
// valid-input precondition; these checks also let both compile paths refuse malformed optional frame metadata: the
// parameters' locations, where an incoming variadic area bounds them or objects may be among them
// (tier0_parameters_valid), and the aggregates' (tier0_aggregates_valid). Out of line: the compile paths call it once
// per function, and inline it changed clang's code for their shared passes (tier0_job_select) whenever it changed.
static __attribute__((noinline)) bool tier0_frame_input_valid(const Tier0Function* function)
{
    bool valid = function->local_count <= BUSTER_TIER0_MAX_LOCALS && function->parameter_count <= function->local_count &&
                 (function->context_call_registers & ~BUSTER_TIER0_FIXED_ARGUMENT_REGISTERS) == 0 && function->swift_error_parameter <= function->parameter_count;
    // A guarded frame's check calls the C library's report, whose symbol it has (#3558).
    valid = valid && function->stack_protector <= BUSTER_TIER0_GUARD_EXEMPT && (function->stack_protector != BUSTER_TIER0_GUARD_ON || function->stack_check_fail != 0);
    const AbiCall* incoming = function->incoming_variadic;
    if (incoming != 0)
    {
        // The incoming area at 16 bytes' alignment, or a named argument's past it, which raises it.
        valid = valid && incoming->integer_registers <= BUSTER_ABI_INTEGER_ARGUMENTS && incoming->vector_registers <= BUSTER_ABI_VECTOR_ARGUMENTS &&
            incoming->stack_alignment_log2 >= BUSTER_ABI_STACK_ALIGNMENT_LOG2 && incoming->stack_alignment_log2 <= BUSTER_TIER0_MAX_OBJECT_ALIGNMENT_LOG2 &&
            incoming->stack_bytes % BUSTER_ABI_SLOT_BYTES == 0 && incoming->stack_bytes <= INT32_MAX;
    }
    for (uint32_t local = 0; valid && local < function->local_count; local += 1)
    {
        const uint32_t flags = function->local_flags[local];
        const uint32_t role = flags & BUSTER_TYPED_LOCAL_ADDRESS_ONLY;
        valid = (flags & ~(BUSTER_TYPED_LOCAL_ADDRESS_TAKEN | BUSTER_TYPED_LOCAL_ADDRESS_ONLY | BUSTER_TYPED_LOCAL_VOLATILE)) == 0 &&
                ((flags & BUSTER_TYPED_LOCAL_VOLATILE) == 0 || (flags & BUSTER_TYPED_LOCAL_ADDRESS_TAKEN) != 0);
        if (role != 0)
        {
            valid = valid && (role & (role - 1)) == 0 && local >= function->parameter_count && function->local_classes[local] == BUSTER_TYPED_CLASS_U64 &&
                (flags & BUSTER_TYPED_LOCAL_ADDRESS_TAKEN) != 0 && (role == BUSTER_TYPED_LOCAL_VA_LIST || incoming != 0);
        }
    }
    valid = valid && ((incoming == 0 && function->local_sizes == 0) || tier0_parameters_valid(function));
    return valid && tier0_preserve_valid(function) && tier0_aggregates_valid(function) && tier0_asm_bodies_valid(function);
}

// Whether a FENCE's value is one: an order of C's (0 to 5) and the scope's bit, nothing else.
static bool tier0_fence_valid(uint64_t value)
{
    return (value & ~(uint64_t)(BUSTER_TYPED_FENCE_ORDER | BUSTER_TYPED_FENCE_SIGNAL)) == 0 && (value & BUSTER_TYPED_FENCE_ORDER) <= BUSTER_TYPED_FENCE_SEQ_CST;
}

// Whether an ATOMIC_RMW is one: of an integer class, and of an order of C's (0 to 5) and the operation's bit, nothing else.
static bool tier0_atomic_rmw_valid(uint32_t class, uint64_t value)
{
    return class >= BUSTER_TYPED_CLASS_I8 && class <= BUSTER_TYPED_CLASS_U64 && (value & ~(uint64_t)(BUSTER_TYPED_FENCE_ORDER | BUSTER_TYPED_RMW_ADD)) == 0 &&
           (value & BUSTER_TYPED_FENCE_ORDER) <= BUSTER_TYPED_FENCE_SEQ_CST;
}

// Whether an ATOMIC_CAS is one: of an integer class, of an order of C's (0 to 5) and of a local of U64, nothing else.
static bool tier0_atomic_cas_valid(const Tier0Function* function, uint32_t class, uint64_t value)
{
    const uint64_t local = value >> BUSTER_TYPED_CAS_LOCAL_SHIFT;
    return class >= BUSTER_TYPED_CLASS_I8 && class <= BUSTER_TYPED_CLASS_U64 && (value & ((UINT64_C(1) << BUSTER_TYPED_CAS_LOCAL_SHIFT) - 1) & ~(uint64_t)BUSTER_TYPED_FENCE_ORDER) == 0 &&
           (value & BUSTER_TYPED_FENCE_ORDER) <= BUSTER_TYPED_FENCE_SEQ_CST && local < function->local_count && function->local_classes[local] == BUSTER_TYPED_CLASS_U64;
}

// A preserving frame's metadata (Tier0Function.preserve_general and the rest): caller-saved general registers, whole vector
// registers of a width their numbers allow (16 to 31 only as ZMM's), the mask registers' widths, and none of the frames
// whose teardowns and saves don't know them: eh_return's, tail calls', __builtin_setjmp's.
static bool tier0_preserve_valid(const Tier0Function* function)
{
    const uint32_t vectors = function->preserve_vectors;
    const uint32_t bytes = function->preserve_vector_bytes;
    const uint32_t masks = function->preserve_mask_bytes;
    const bool preserving = function->preserve_general != 0 || vectors != 0 || masks != 0;
    const bool widths = (vectors == 0 && bytes == 0) || (vectors != 0 && (vectors >> 16) == 0 && (bytes == 16 || bytes == 32 || bytes == 64)) ||
                        ((vectors >> 16) != 0 && bytes == 64);
    // An interrupt service routine (Tier0Function.interrupt) keeps registers, returns nothing, and takes its frame's
    // address, and the error code where it has one, at their System V locations, in rdi and rsi; a variadic one's list
    // takes no register for them (#1447).
    const uint32_t interrupt = function->interrupt;
    const AbiLocation* parameters = function->parameters;
    const AbiCall* incoming = function->incoming_variadic;
    const bool handler = interrupt == 0 ||
                         (interrupt <= BUSTER_TIER0_INTERRUPT_ERROR_CODE && preserving && function->parameter_count == interrupt && parameters != 0 &&
                          function->result.kind == BUSTER_ABI_RESULT_IGNORE &&
                          (incoming == 0 || (incoming->integer_registers == 0 && incoming->vector_registers == 0)) &&
                          parameters[0].kind == BUSTER_ABI_LOCATION_REGISTERS && parameters[0].registers[0] == X86_REGISTER_RDI &&
                          (interrupt == BUSTER_TIER0_INTERRUPT_HANDLER ||
                           (parameters[1].kind == BUSTER_ABI_LOCATION_REGISTERS && parameters[1].registers[0] == X86_REGISTER_RSI)));
    return (function->preserve_general & ~BUSTER_TIER0_GENERAL_CALLER_SAVED) == 0 && widths && (masks == 0 || masks == 2 || masks == 8) &&
           (!preserving || (!function->eh_return && !function->returns_twice && function->call_tails == 0)) && handler;
}

static bool tier0_class_floating(uint32_t class)
{
    return class == BUSTER_TYPED_CLASS_F32 || class == BUSTER_TYPED_CLASS_F64;
}

static bool tier0_class_integer(uint32_t class)
{
    return class >= BUSTER_TYPED_CLASS_I8 && class <= BUSTER_TYPED_CLASS_U64;
}

// Whether a class is long double's: its values take integer depths and live in their frame slots (BUSTER_TYPED_CLASS_F80).
static bool tier0_class_x87(uint32_t class)
{
    return class == BUSTER_TYPED_CLASS_F80;
}

// Whether a class is a 128-bit integer's (I128, U128), whose values take integer depths and live in their frame slots too.
static bool tier0_class_int128(uint32_t class)
{
    return class == BUSTER_TYPED_CLASS_I128 || class == BUSTER_TYPED_CLASS_U128;
}

// Whether a class is a memory class, whose values take integer depths and live in their 16-byte frame slots
// (Tier0Frame.memory_area): long double's and the 128-bit integers'.
static bool tier0_class_memory(uint32_t class)
{
    return tier0_class_x87(class) || tier0_class_int128(class);
}

// Whether a class is a vector's, whose values take integer depths and live in their 64-byte frame slots
// (Tier0Frame.vector_area).
static bool tier0_class_vector(uint32_t class)
{
    return class == BUSTER_TYPED_CLASS_VECTOR;
}

// Whether a class is a mask's (#179), whose values take the mask stack's depths (tier0_mask_register).
static bool tier0_class_mask(uint32_t class)
{
    return class == BUSTER_TYPED_CLASS_MASK;
}

// Whether a mask's bytes are a width Tier 0 has: 1, 2, 4 or 8, kmovb's, kmovw's, kmovd's and kmovq's.
static bool tier0_mask_bytes_valid(uint64_t bytes)
{
    return bytes == 1 || bytes == 2 || bytes == 4 || bytes == 8;
}

// A class's width in bytes (0 for VOID), a long double's, a vector's and a mask's their slots'.
static uint32_t tier0_class_bytes(uint32_t class)
{
    static const uint8_t bytes[BUSTER_TYPED_CLASS_LIMIT] = { 0, 1, 1, 2, 2, 4, 4, 8, 8, 4, 8, 16, 16, 16, 64, 8 };
    return bytes[class & (BUSTER_TYPED_CLASS_LIMIT - 1)];
}

// Whether a vector's bytes are a whole vector register's: 16, 32 or 64, an XMM, YMM or ZMM register's, as a call passes
// and returns one (tier0_aggregate_result_valid).
static bool tier0_vector_bytes_valid(uint64_t bytes)
{
    return bytes == 16 || bytes == 32 || bytes == 64;
}

// Whether a function's vectors take the EVEX path (Tier0Function.vector_bytes 0, or BUSTER_TIER0_VECTOR_WIDE's at a
// target without AVX512VL), whose own moves go through zmm16 and on.
static bool tier0_vector_evex(const Tier0Function* function)
{
    return function->vector_bytes == 0 || function->vector_bytes == BUSTER_TIER0_VECTOR_WIDE;
}

// The widths of a function's vectors (#3880), each width's bit its bytes (4, 8, 16, 32 or 64), which a front end
// choosing BUSTER_TIER0_VECTOR_WIDE and the validation read: its VECTOR entries' values (a constant's, an object's, an
// access's, a row's result's) and its rows' vector operands and results. A copy, a call's argument or result, or a
// return moves a value one of those made.
static uint32_t tier0_vector_widths(const Tier0Function* function)
{
    uint32_t widths = 0;
    for (uint32_t i = 0; i < function->count; i += 1)
    {
        const uint64_t value = function->values[i];
        uint64_t bytes = 0;
        if (function->classes[i] == BUSTER_TYPED_CLASS_VECTOR)
        {
            switch (function->kinds[i])
            {
                case BUSTER_TYPED_CONST: bytes = value < function->vector_constant_count ? function->vector_constant_bytes[value] : 0; break;
                case BUSTER_TYPED_LOCAL:
                case BUSTER_TYPED_STORE_LOCAL:
                case BUSTER_TYPED_SET_LOCAL: bytes = value < function->local_count && function->local_sizes != 0 ? function->local_sizes[value] : 0; break;
                case BUSTER_TYPED_LOAD:
                case BUSTER_TYPED_STORE:
                case BUSTER_TYPED_SET: bytes = value; break;
                default: break;
            }
        }
        widths |= bytes <= 64 ? (uint32_t)bytes : 0;
    }
    for (uint32_t k = 0; k < function->operation_count; k += 1)
    {
        const Tier0Operation* operation = &function->operations[k];
        widths |= tier0_class_vector(operation->result_class) && operation->result_bytes <= 64 ? operation->result_bytes : 0;
        for (uint32_t j = 0; j < operation->operand_count; j += 1)
        {
            widths |= tier0_class_vector(operation->operand_classes[j]) && operation->operand_bytes[j] <= 64 ? operation->operand_bytes[j] : 0;
        }
    }
    return widths;
}

// Whether a VECTOR value's bytes are a width Tier 0 has: a whole vector register's (tier0_vector_bytes_valid), or 4 or
// 8, an XMM register's low bytes (MMX's __m64, and the narrow vectors of shuffles and conversions), which its loads and
// stores move alone (vmovd and vmovq: tier0_vector_load) and which a row's operand has with the register's bytes past
// them zero.
static bool tier0_vector_value_bytes_valid(uint64_t bytes)
{
    return bytes == 4 || bytes == 8 || tier0_vector_bytes_valid(bytes);
}

// Whether a vector register's part of `bytes` is a payload that its register is wider than (#2113): a record SSE, SSEUP's
// <size / 8 x double> of 24 bytes, in a YMM register, or of 40, 48 or 56, in a ZMM one (abi_vector_payload_bytes), which
// loads and stores move in pieces (tier0_payload_load, tier0_payload_store) so as not to reach past the record.
static bool tier0_vector_payload(uint64_t bytes)
{
    return bytes == 24 || bytes == 40 || bytes == 48 || bytes == 56;
}

// An ABI register (BUSTER_ABI_*, a vector register's with BUSTER_ABI_REGISTER_VECTOR) as Tier 0 numbers it.
static uint8_t tier0_abi_register(uint8_t reg)
{
    return (uint8_t)((reg & BUSTER_ABI_REGISTER_VECTOR) != 0 ? BUSTER_TIER0_XMM(reg & 0x1f) : reg);
}

static uint32_t tier0_argument_slot(AbiLocation location)
{
    return (abi_location_flags(location) & BUSTER_ABI_FLAG_PACKED_I32) != 0 ? 4 : BUSTER_ABI_SLOT_BYTES;
}

static uint32_t tier0_packed_parts_extent(AbiLocation location)
{
    return location.registers[0] + ((location.flags & BUSTER_ABI_FLAG_HIGH) != 0 ? 4u : BUSTER_ABI_SLOT_BYTES);
}

// Whether an aggregate at `location` is on the stack whole, its bytes in its slots from its first: STACK, but for the high
// eightbyte alone (BUSTER_ABI_FLAG_HIGH, which abi_assign puts in one slot when LLVM has no register left for it) and the
// low eightbyte alone of a larger value (BUSTER_ABI_FLAG_LOW, in one slot too: a copy of the value would run into the
// next argument's).
static bool tier0_aggregate_whole(AbiLocation location)
{
    return location.kind == BUSTER_ABI_LOCATION_STACK && (abi_location_flags(location) & (BUSTER_ABI_FLAG_HIGH | BUSTER_ABI_FLAG_LOW)) == 0;
}

// The bytes of an aggregate of `size` bytes that `location` carries: its size, or at a FIRST location its first 16 bytes
// alone, or the exact PREFIX byte count (#1844: a transparent union's first member, whose bytes past it are padding).
static uint32_t tier0_location_size(AbiLocation location, uint32_t size)
{
    return abi_location_size(location, size);
}

// The bytes of the stack an aggregate of `size` bytes on the stack whole at `location` takes: its size rounded up to 8,
// or at a PAYLOAD location its vector register's width (#2113), or at a FIRST one its first 16 bytes'.
static uint64_t tier0_whole_slot(AbiLocation location, uint32_t size)
{
    size = tier0_location_size(location, size);
    const bool payload = (abi_location_flags(location) & BUSTER_ABI_FLAG_PAYLOAD) != 0;
    const bool prefix = (location.flags & BUSTER_ABI_FLAG_PREFIX) != 0 && size > BUSTER_ABI_SLOT_BYTES;
    const uint32_t slot = tier0_argument_slot(location);
    return slot == 4 ? slot : payload || prefix ? abi_vector_register_bytes(abi_vector_payload_bytes(size)) : ((uint64_t)size + 7) & ~UINT64_C(7);
}

// How many vector registers a vector result wider than the target's registers comes back in (#1193, #137): two or four
// of the target's widest (a vector's size is a power of two), 16, 32 or 64 bytes each (xmm0 and xmm1 or xmm0 to xmm3
// without AVX, ymm's with AVX, zmm's with AVX-512F, a transport vector's of more than 64 bytes among them), registers[k]
// the k-th, part k at byte k * part_bytes (abi_value_result's split, LLVM's and so clang's); 0 for any other result.
static uint32_t tier0_vector_result_parts(AbiReturn result)
{
    uint32_t count = 0;
    while (count < BUSTER_ABI_RESULT_PARTS && result.registers[count] == (uint8_t)(BUSTER_ABI_REGISTER_VECTOR | count))
    {
        count += 1;
    }
    bool rest = true;
    for (uint32_t k = count; k < BUSTER_ABI_RESULT_PARTS; k += 1)
    {
        rest = rest && result.registers[k] == BUSTER_ABI_REGISTER_NONE;
    }
    const bool shape = (count == 2 || count == 4) && (result.part_bytes == 16 || result.part_bytes == 32 || result.part_bytes == 64);
    const bool split = result.kind == BUSTER_ABI_RESULT_REGISTERS && (result.flags & BUSTER_ABI_FLAG_HIGH) == 0 && shape && rest;
    return split ? count : 0;
}

// How many registers hold a result of `size` bytes whose elements LLVM returns one per register (#137, abi_vector_llvm:
// an extended vector in memory of three 8-byte elements): rax, rdx and rcx for integers, xmm0, xmm1 and st0 for doubles,
// each 8 bytes of the result's object, the third at 16 (tier0_element_x87 for st0's); 0 for any other result.
static uint32_t tier0_element_parts(AbiReturn result, uint32_t size)
{
    const bool integers = result.registers[0] == BUSTER_ABI_RAX && result.registers[1] == BUSTER_ABI_RDX && result.registers[2] == BUSTER_ABI_RCX;
    const bool doubles = result.registers[0] == BUSTER_ABI_REGISTER_VECTOR && result.registers[1] == (BUSTER_ABI_REGISTER_VECTOR | 1) &&
                         result.registers[2] == BUSTER_ABI_REGISTER_X87;
    const bool shape = result.kind == BUSTER_ABI_RESULT_REGISTERS && result.part_bytes == 8 && (result.flags & BUSTER_ABI_FLAG_HIGH) == 0 &&
                       result.registers[3] == BUSTER_ABI_REGISTER_NONE && (integers || doubles) && size >= 24 && size <= 32;
    return shape ? 3 : 0;
}

// ABI register `reg`'s bit in a register set when it is one of `allowed` (BUSTER_TIER0_ARGUMENT_REGISTERS or
// BUSTER_TIER0_RESULT_REGISTERS), else 0: none for BUSTER_ABI_REGISTER_NONE, an x87 register or any other.
static uint32_t tier0_register_bit(uint8_t reg, uint32_t allowed)
{
    return (reg & ~BUSTER_ABI_REGISTER_VECTOR) < 16 ? (1u << tier0_abi_register(reg)) & allowed : 0;
}

// Whether two registers hold an aggregate of `size` bytes as eightbytes: each one of `allowed` (the argument registers,
// or the results') or none, and two apart; the first one present (eightbyte 0, or with `high` eightbyte 1 alone), the
// second only past 8 bytes; with `split`, exactly one present (the other part in a stack slot) and 9 to 16 bytes. A
// 16-byte aggregate's only XMM part takes the whole register, and so does a 32- or 64-byte one's YMM or ZMM part (a
// vector's, or a struct of one's), which only an only vector register holds. A record SSE, SSEUP of 17 to 63 bytes has
// its payload in that single register (#2113, abi_vector_payload_bytes), its remaining bytes absent from it.
static bool tier0_parts_valid(const uint8_t* registers, bool high, bool split, uint32_t size, uint32_t allowed)
{
    const bool first = registers[0] != BUSTER_ABI_REGISTER_NONE;
    const bool second = registers[1] != BUSTER_ABI_REGISTER_NONE;
    const uint32_t first_bit = tier0_register_bit(registers[0], allowed);
    const uint32_t second_bit = tier0_register_bit(registers[1], allowed);
    const bool wide = size > 16 && size <= 64 && first && (registers[0] & BUSTER_ABI_REGISTER_VECTOR) != 0 && !second && !high && !split;
    bool valid = size != 0 && (size <= 16 || wide) && (!first || first_bit != 0) && (!second || second_bit != 0) && (first_bit & second_bit) == 0;
    if (split)
    {
        valid = valid && first != second && !high && size > 8;
    }
    else
    {
        valid = valid && first && (high ? !second && size > 8 : !second || size > 8);
    }
    return valid;
}

// Whether `location` places an aggregate of `size` bytes: ignored, on the stack inside `stack_bytes` (the area its call's
// arguments take, or an incoming one's) whole, or in argument registers (tier0_parts_valid), a SPLIT one's stack part in
// an 8-byte slot, as is the high or the low eightbyte alone on the stack, with no register.
static bool tier0_aggregate_location_valid(AbiLocation location, uint32_t size, uint64_t stack_bytes, uint32_t allowed)
{
    const uint8_t flags = abi_location_flags(location);
    if (flags == BUSTER_ABI_FLAG_SWIFT_PAIR)
    {
        const bool stacked = location.kind == BUSTER_ABI_LOCATION_STACK_PARTS;
        const bool split = location.kind == BUSTER_ABI_LOCATION_SPLIT;
        const uint64_t end = (uint64_t)location.stack_offset + (stacked ? 2u : 1u) * BUSTER_ABI_SLOT_BYTES;
        const bool regs = location.kind == BUSTER_ABI_LOCATION_REGISTERS && location.registers[1] != BUSTER_ABI_REGISTER_NONE;
        return size == 8 && (regs || ((stacked || split) && location.stack_offset % BUSTER_ABI_SLOT_BYTES == 0 && end <= stack_bytes)) &&
               (stacked ? location.registers[0] == BUSTER_ABI_SLOT_BYTES && location.registers[1] == BUSTER_ABI_REGISTER_NONE :
                          tier0_parts_valid(location.registers, false, split, 16, BUSTER_TIER0_ARGUMENT_REGISTERS));
    }
    if (location.kind == BUSTER_ABI_LOCATION_STACK_PARTS)
    {
        const uint32_t first = flags == BUSTER_ABI_FLAG_LOW ? 4 : 8;
        const uint32_t gap = location.registers[0];
        const uint64_t offset = location.stack_offset;
        const bool aligned = offset % first == 0 && (flags == BUSTER_ABI_FLAG_HIGH || (offset + gap) % 8 == 0);
        return (flags == BUSTER_ABI_FLAG_LOW || flags == BUSTER_ABI_FLAG_HIGH) && size > 8 && size <= 16 && aligned &&
               (gap == first || gap == 8) && offset + tier0_packed_parts_extent(location) <= stack_bytes;
    }
    const bool prefix_valid = abi_location_prefix_valid(location, size);
    // FIRST, of a value past 16 bytes, isn't PAYLOAD's.
    const bool first = (flags & BUSTER_ABI_FLAG_FIRST) != 0;
    const bool first_valid = !first || (size > BUSTER_ABI_REGISTER_BYTES && (flags & BUSTER_ABI_FLAG_PAYLOAD) == 0 && location.kind != BUSTER_ABI_LOCATION_IGNORE);
    size = tier0_location_size(location, size);
    const bool high = (flags & BUSTER_ABI_FLAG_HIGH) != 0;
    const bool low = (flags & BUSTER_ABI_FLAG_LOW) != 0;
    const bool whole = tier0_aggregate_whole(location);
    const bool payload = (flags & BUSTER_ABI_FLAG_PAYLOAD) != 0;
    const uint32_t stack_slot = tier0_argument_slot(location);
    const uint64_t slot = whole ? tier0_whole_slot(location, size) : stack_slot;
    const bool stack = location.kind == BUSTER_ABI_LOCATION_STACK || location.kind == BUSTER_ABI_LOCATION_SPLIT;
    bool valid = location.kind == BUSTER_ABI_LOCATION_IGNORE || stack || location.kind == BUSTER_ABI_LOCATION_REGISTERS;
    valid = valid && (!stack || (location.stack_offset % stack_slot == 0 && (uint64_t)location.stack_offset + slot <= stack_bytes));
    if (location.kind == BUSTER_ABI_LOCATION_STACK && (high || low))
    {
        valid = valid && !(high && low) && location.registers[0] == BUSTER_ABI_REGISTER_NONE && location.registers[1] == BUSTER_ABI_REGISTER_NONE &&
                size > 8 && size <= 16;
    }
    else if (location.kind == BUSTER_ABI_LOCATION_REGISTERS || location.kind == BUSTER_ABI_LOCATION_SPLIT)
    {
        // An explicitly aligned context value has a frame object's storage. Its argument still occupies one register.
        const uint32_t registers = BUSTER_TIER0_ARGUMENT_REGISTERS | (size == BUSTER_ABI_SLOT_BYTES ? allowed & BUSTER_TIER0_CONTEXT_REGISTERS : 0);
        valid = valid && tier0_parts_valid(location.registers, high, location.kind == BUSTER_ABI_LOCATION_SPLIT, size, registers);
    }
    // LOW is a STACK location's alone, and PAYLOAD a whole one's, of a record past its payload (#2113).
    valid = valid && (!low || location.kind == BUSTER_ABI_LOCATION_STACK);
    valid = valid && (!payload || (whole && size > abi_vector_payload_bytes(size) && size <= 64));
    return valid && first_valid && prefix_valid;
}

// How many x87 registers a result comes back in: st0, or st0 and st1 (a COMPLEX_X87 one), each part 16 bytes after the
// one before; 0 for any other result.
static uint32_t tier0_x87_parts(AbiReturn result)
{
    const bool x87 = result.kind == BUSTER_ABI_RESULT_REGISTERS && !abi_swift_direct_result(result) && result.registers[0] == BUSTER_ABI_REGISTER_X87;
    return x87 ? (result.registers[1] == (BUSTER_ABI_REGISTER_X87 | 1) ? 2u : 1u) : 0u;
}

// Whether a result in x87 registers is one the emitters follow: st0, or st0 and st1, 16 bytes apart, for an aggregate
// of up to 16 bytes a part (`size`), or a long double's value (0).
static bool tier0_x87_result_valid(AbiReturn result, uint32_t size)
{
    const uint32_t parts = tier0_x87_parts(result);
    const bool second = result.registers[1] == BUSTER_ABI_REGISTER_NONE || parts == 2;
    return parts != 0 && second && result.part_bytes == 16 && (result.flags & BUSTER_ABI_FLAG_HIGH) == 0 && result.registers[2] == BUSTER_ABI_REGISTER_NONE &&
           result.registers[3] == BUSTER_ABI_REGISTER_NONE && size <= 16 * parts;
}

// Whether `result` returns an aggregate of `size` bytes in registers: as eightbytes (16 bytes at most), in two result
// registers at most, 8-byte parts or a 16-, 32- or 64-byte one in a vector register whole, or a value of fewer than 8
// bytes alone in one register, an eightbyte's part as any other (an _Atomic vector of 4 bytes, which LLVM returns as its
// value in xmm0, its part_bytes its size, #137); or in x87 registers (tier0_x87_result_valid), a struct of a long
// double's in st0; or a vector's split across vector registers (tier0_vector_result_parts), its parts its bytes. A
// record's payload in one vector register (#2113) is its part_bytes.
static bool tier0_aggregate_result_valid(AbiReturn result, uint32_t size)
{
    if (abi_swift_direct_result(result))
    {
        const uint32_t count = abi_swift_result_components(result);
        return count != 0 && size >= abi_swift_result_extent(result);
    }
    if (result.flags == BUSTER_ABI_FLAG_SWIFT_PAIR)
    {
        return size == 8 && result.kind == BUSTER_ABI_RESULT_REGISTERS && result.part_bytes == 4 &&
               result.registers[1] != BUSTER_ABI_REGISTER_NONE && result.registers[2] == BUSTER_ABI_REGISTER_NONE &&
               result.registers[3] == BUSTER_ABI_REGISTER_NONE && tier0_parts_valid(result.registers, false, false, 16, BUSTER_TIER0_RESULT_REGISTERS);
    }
    const bool high = (result.flags & BUSTER_ABI_FLAG_HIGH) != 0;
    const bool payload = tier0_vector_bytes_valid(result.part_bytes) || tier0_vector_payload(result.part_bytes);
    const bool vector = payload && result.registers[1] == BUSTER_ABI_REGISTER_NONE && (result.registers[0] & BUSTER_ABI_REGISTER_VECTOR) != 0 && !high && size >= 16 &&
                        size <= 64 && result.part_bytes == abi_vector_payload_bytes(size);
    const bool narrow = result.part_bytes != 0 && result.part_bytes < 8 && result.registers[1] == BUSTER_ABI_REGISTER_NONE && !high && size <= 8;
    const bool eightbytes = result.kind == BUSTER_ABI_RESULT_REGISTERS && (result.part_bytes == 8 || narrow || vector) &&
                            result.registers[2] == BUSTER_ABI_REGISTER_NONE && result.registers[3] == BUSTER_ABI_REGISTER_NONE &&
                            tier0_parts_valid(result.registers, high, false, size, BUSTER_TIER0_RESULT_REGISTERS);
    const uint32_t split = tier0_vector_result_parts(result);
    return eightbytes || (split != 0 && size == split * result.part_bytes) || (size != 0 && tier0_x87_result_valid(result, size)) ||
           tier0_element_parts(result, size) != 0;
}

// The bytes a call's aggregate result in registers stores into its object (tier0_emit_call): each part's register whole,
// 8 bytes from its eightbyte's offset (three elements' 24, tier0_element_parts), or 16, 32 or 64 for a vector's (each of
// a split one's parts) or its payload (#2113), or 16 for an x87 register's (whose fstp writes 10 of them).
static uint32_t tier0_result_extent(AbiReturn result)
{
    const bool high = (result.flags & BUSTER_ABI_FLAG_HIGH) != 0;
    const uint32_t x87 = tier0_x87_parts(result);
    const uint32_t split = tier0_vector_result_parts(result);
    return abi_swift_direct_result(result) ? abi_swift_result_extent(result) : result.flags == BUSTER_ABI_FLAG_SWIFT_PAIR ? 8 : tier0_element_parts(result, 32) != 0 ? 24
           : x87 != 0                     ? 16 * x87
           : split != 0                 ? split * result.part_bytes
           : result.part_bytes >= 16    ? result.part_bytes
           : high || result.registers[1] != BUSTER_ABI_REGISTER_NONE ? 16
                                                                     : 8;
}

// Whether a call's argument or a parameter at `location`, an aggregate of `size` bytes (0 for a value), is one the
// emitters follow inside `stack_bytes` (its call's stack area, or the incoming one): a value ignored, in an argument
// register or in an 8-byte slot, and an aggregate as tier0_aggregate_location_valid has it. `registers` gets the
// argument registers it takes, as a register set.
static bool tier0_place_valid(AbiLocation location, uint32_t size, uint64_t stack_bytes, uint32_t allowed, uint32_t* registers)
{
    if (abi_swift_direct_location(location))
    {
        *registers = 0;
        if (!abi_swift_components_valid(location, size))
        {
            return false;
        }
        const uint32_t registered = abi_swift_registered(location);
        for (uint32_t k = 0; k < abi_swift_part_count(location); k += 1)
        {
            *registers |= tier0_register_bit(abi_swift_component_register(location, k), allowed);
        }
        return registered == abi_swift_part_count(location) || abi_swift_stack_position(location, abi_swift_part_count(location)) <= stack_bytes;
    }
    const uint32_t first = tier0_register_bit(location.registers[0], allowed);
    bool valid = false;
    if (size == 0)
    {
        const bool in_register = location.kind == BUSTER_ABI_LOCATION_REGISTERS;
        const uint32_t bytes = tier0_argument_slot(location);
        const bool slot = location.kind == BUSTER_ABI_LOCATION_STACK && location.stack_offset % bytes == 0 &&
                          (uint64_t)location.stack_offset + bytes <= stack_bytes;
        valid = location.kind == BUSTER_ABI_LOCATION_IGNORE || (in_register && first != 0) || slot;
        *registers = in_register ? first : 0;
    }
    else
    {
        const bool parts = location.kind == BUSTER_ABI_LOCATION_REGISTERS || location.kind == BUSTER_ABI_LOCATION_SPLIT;
        valid = tier0_aggregate_location_valid(location, size, stack_bytes, allowed);
        *registers = parts ? first | tier0_register_bit(location.registers[1], allowed) : 0;
    }
    return valid;
}

// The end of the function's own stack arguments, from its incoming area's start: the most any parameter's slot reaches (an
// aggregate's slots whole, an eightbyte's 8-byte slot, a value's), 0 for none. A tail call's stack arguments end within
// it (tier0_tail_call_valid): its callee's parameters arrive where the function's own did, which its caller made room for.
static uint64_t tier0_incoming_bytes(const Tier0Function* function)
{
    uint64_t end = 0;
    for (uint32_t p = 0; p < function->parameter_count; p += 1)
    {
        const AbiLocation location = function->parameters[p];
        const uint32_t size = tier0_is_object(function, p) ? function->local_sizes[p] : 0;
        const bool separate = location.kind == BUSTER_ABI_LOCATION_STACK_PARTS;
        const bool components = abi_swift_direct_location(location) && abi_swift_registered(location) < abi_swift_part_count(location);
        const uint64_t slot = components ? abi_swift_stack_position(location, abi_swift_part_count(location)) - location.stack_offset : separate ? tier0_packed_parts_extent(location) :
                              size != 0 && tier0_aggregate_whole(location) ? tier0_whole_slot(location, size) : tier0_argument_slot(location);
        const bool stack = location.kind == BUSTER_ABI_LOCATION_STACK || location.kind == BUSTER_ABI_LOCATION_SPLIT || separate || components;
        const uint64_t reach = stack ? (uint64_t)location.stack_offset + slot : 0;
        end = reach > end ? reach : end;
    }
    return end;
}

// 1 for a call that passes a static chain (#148, __builtin_call_with_static_chain's): its argument 0 in r10, which a front
// end puts there and nothing else does; else 0. A consumer that runs the call itself (the interpreters) passes the
// chain in r10 to a native callee and nothing to an interpreted one, whose C parameters don't include it.
static __attribute__((unused)) uint32_t tier0_call_chain(const Tier0Function* function, uint32_t c)
{
    const bool placed = function->argument_locations != 0 && function->call_argument_counts[c] != 0;
    const AbiLocation location = placed ? function->argument_locations[function->call_first[c]] : (AbiLocation){ 0 };
    return location.kind == BUSTER_ABI_LOCATION_REGISTERS && location.registers[0] == BUSTER_ABI_R10 ? 1u : 0u;
}

// A Swift async tail entry moves the return slot by the difference in padded pop sizes. Its
// first extra argument slots cross the live frame. Each of xmm8..15 can hold 16 bytes across teardown.
#define BUSTER_TIER0_SWIFT_TAIL_HEAD (8u * 16u)
static int32_t tier0_tail_delta(const Tier0Function* function, uint32_t call)
{
    return ((int32_t)function->result.callee_pop_slots - function->calls[call].result.callee_pop_slots) * BUSTER_ABI_SLOT_BYTES;
}

// Whether call `c` is one a TAIL_CALL may make (Tier0Function.call_tails): neither it nor the function variadic, its
// result the function's own (so that its callee returns where the function returns, the same registers or the same
// hidden pointer), no result object, and its stack arguments within the function's incoming ones (tier0_incoming_bytes),
// which it writes before it jumps.
static bool tier0_tail_call_valid(const Tier0Function* function, uint32_t c)
{
    // __builtin_eh_return's row (Tier0Function.eh_return), in an eh_return function alone, which may be variadic (its
    // unwinding passes none of the function's arguments on) and may make musttail calls too (#148).
    const bool eh = function->call_tails[c] == BUSTER_TIER0_TAIL_EH;
    const uint32_t first = function->call_first[c];
    const bool offset = function->call_argument_counts[c] == 1 && function->argument_classes[first] == BUSTER_TYPED_CLASS_U64 &&
                        function->argument_locations[first].kind == BUSTER_ABI_LOCATION_REGISTERS && function->argument_locations[first].registers[0] == BUSTER_ABI_RCX &&
                        (function->argument_sizes == 0 || function->argument_sizes[first] == 0);
    const AbiReturn result = function->calls[c].result;
    const AbiReturn own = function->result;
    const bool same = result.kind == own.kind && result.flags == own.flags && result.part_bytes == own.part_bytes &&
                      memcmp(result.registers, own.registers, sizeof(result.registers)) == 0;
    const uint32_t object = function->call_result_objects != 0 ? function->call_result_objects[c] : 0;
    const bool chain_conflict = abi_hidden_register(result) == BUSTER_ABI_RAX && tier0_tail_delta(function, c) != 0 && tier0_call_chain(function, c) != 0;
    return same && !chain_conflict && object == 0 && !function->call_variadic[c] && (eh || function->incoming_variadic == 0) &&
           (eh || ((result.callee_pop_slots == 0) == (own.callee_pop_slots == 0) && tier0_tail_delta(function, c) >= -(int32_t)BUSTER_TIER0_SWIFT_TAIL_HEAD)) &&
           function->calls[c].stack_bytes <= (own.callee_pop_slots != 0 ? (uint64_t)result.callee_pop_slots * BUSTER_ABI_SLOT_BYTES : tier0_incoming_bytes(function)) && (!eh || function->eh_return) &&
           (!eh || (function->call_targets[c] == 0 && offset && function->calls[c].stack_bytes == 0));
}

static bool tier0_call_avx512_ocl(const Tier0Function* function, uint32_t call)
{
    return __builtin_expect(function->call_avx512_ocl != 0, 0) && function->call_avx512_ocl[call] != 0;
}

// Call `c`'s locations and its aggregates' metadata (argument_sizes and call_result_objects), so that no emitter reads or
// writes out of place: every argument where tier0_place_valid has it in the call's stack area, no register two arguments
// take, and an aggregate of 64 KB at most; a result object an object with room for what the call stores, its hidden
// pointer's rdi no argument's; and no hidden pointer without an object, which would point nowhere, but a tail call's,
// which passes the function's own on (tier0_tail_call_valid), and a call's whose object is the function's own hidden
// pointer's target (BUSTER_TIER0_RESULT_HIDDEN, #2684): a call of no tail through a hidden pointer, in a function whose
// result goes through one too (parameter 0, tier0_aggregates_valid), its bytes known (Tier0Function.hidden_size).
static bool tier0_call_valid(const Tier0Function* function, uint32_t c)
{
    const uint32_t first = function->call_first[c];
    const uint32_t count = function->call_argument_counts[c];
    const AbiReturn result = function->calls[c].result;
    const uint32_t object = function->call_result_objects != 0 ? function->call_result_objects[c] : 0;
    const uint64_t stack_bytes = function->calls[c].stack_bytes;
    // The registers the call's arguments take, as a register set (BUSTER_TIER0_XMM's). The outgoing area starts at rsp,
    // a multiple of the frame's alignment at the call: 16, or the most a call's area needs past it, to which the frame
    // is realigned (tier0_frame_alignment_vector).
    uint32_t taken = 0;
    bool valid = (uint64_t)first + count <= function->argument_count && function->calls[c].stack_alignment_log2 <= BUSTER_TIER0_MAX_OBJECT_ALIGNMENT_LOG2;
    if (result.callee_pop_slots != 0)
    {
        valid = valid && function->asynchronous_calls && (function->context_call_registers & BUSTER_TIER0_CONTEXT_REGISTERS) == BUSTER_TIER0_CONTEXT_REGISTERS &&
                result.callee_pop_slots == abi_swift_callee_pop_slots(stack_bytes) && !function->call_variadic[c];
    }
    // An asm body's arguments (#1839) are values in the registers its template finds them in: any general register but
    // rsp, and xmm0 to xmm15.
    const bool body = function->call_asm != 0 && function->call_asm[c] != 0;
    if (tier0_call_avx512_ocl(function, c))
    {
        valid = valid && !body && (function->call_tails == 0 || function->call_tails[c] == 0) &&
                function->call_avx512_ocl[c] <= function->call_avx512_ocl_count;
    }
    const uint32_t allowed = body ? (0xffffu & ~(1u << X86_REGISTER_RSP)) | BUSTER_TIER0_XMM_ALL :
                                   BUSTER_TIER0_ARGUMENT_REGISTERS | (function->context_call_registers & BUSTER_TIER0_FIXED_ARGUMENT_REGISTERS);
    for (uint32_t a = 0; valid && a < count; a += 1)
    {
        const uint32_t size = function->argument_sizes != 0 ? function->argument_sizes[first + a] : 0;
        uint32_t registers = 0;
        valid = size <= BUSTER_TIER0_MAX_ARGUMENT_BYTES && !(body && size != 0) &&
                tier0_place_valid(function->argument_locations[first + a], size, stack_bytes, allowed, &registers) &&
                (taken & registers) == 0;
        taken |= registers;
    }
    if (object == BUSTER_TIER0_RESULT_HIDDEN)
    {
        const bool tail = function->call_tails != 0 && function->call_tails[c] != 0;
        valid = valid && !tail && result.kind == BUSTER_ABI_RESULT_MEMORY && function->result.kind == BUSTER_ABI_RESULT_MEMORY && function->result_size == 0 &&
                function->parameter_count != 0 && function->hidden_size != 0 && function->hidden_alignment <= BUSTER_TIER0_MAX_OBJECT_ALIGNMENT_LOG2 &&
                (taken >> abi_hidden_register(result) & 1) == 0;
    }
    else if (object != 0)
    {
        const uint32_t local = object - 1;
        valid = valid && local < function->local_count && tier0_is_object(function, local);
        if (valid && result.kind == BUSTER_ABI_RESULT_REGISTERS)
        {
            const uint32_t extent = tier0_result_extent(result);
            valid = tier0_aggregate_result_valid(result, extent) && (((uint64_t)function->local_sizes[local] + 7) & ~UINT64_C(7)) >= extent;
        }
        else
        {
            valid = valid && (result.kind == BUSTER_ABI_RESULT_MEMORY || result.kind == BUSTER_ABI_RESULT_IGNORE);
            valid = valid && (result.kind != BUSTER_ABI_RESULT_MEMORY || (taken >> abi_hidden_register(result) & 1) == 0);
        }
    }
    else
    {
        const bool tail = function->call_tails != 0 && function->call_tails[c] != 0;
        valid = valid && (result.kind != BUSTER_ABI_RESULT_MEMORY || (tail && (taken >> abi_hidden_register(result) & 1) == 0));
    }
    if (function->call_tails != 0 && function->call_tails[c] != 0)
    {
        valid = valid && tier0_tail_call_valid(function, c);
    }
    return valid;
}

// Whether every call is as tier0_call_valid has it: tier0_validate's check of the calls, a function's without aggregates
// among them, whose calls tier0_aggregates_valid leaves to it.
static bool tier0_calls_valid(const Tier0Function* function)
{
    bool valid = true;
    for (uint32_t c = 0; valid && c < function->call_count; c += 1)
    {
        valid = tier0_call_valid(function, c);
    }
    return valid;
}

// The parameters' locations, as tier0_place_valid has them inside the incoming area (a variadic function's, else all of
// int32), each object's aligned to 2^30 at most, and no register two parameters take: each arrives in its own, which the
// prologue reads it from or leaves it in as its home. tier0_validate's check of the parameters, and the compile paths'
// where an optional part bounds them (incoming_variadic) or may make objects of them (local_sizes).
static bool tier0_parameters_valid(const Tier0Function* function)
{
    const uint64_t incoming = function->incoming_variadic != 0 ? function->incoming_variadic->stack_bytes : INT32_MAX;
    uint32_t taken = 0;
    bool valid = true;
    for (uint32_t p = 0; valid && p < function->parameter_count; p += 1)
    {
        const bool object = tier0_is_object(function, p);
        uint32_t registers = 0;
        const uint32_t hidden = p == 0 && abi_hidden_register(function->result) == BUSTER_ABI_RAX ? 1u << BUSTER_ABI_RAX : 0;
        valid = (!object || (function->local_alignments != 0 && function->local_alignments[p] <= BUSTER_TIER0_MAX_OBJECT_ALIGNMENT_LOG2)) &&
                tier0_place_valid(function->parameters[p], object ? function->local_sizes[p] : 0, incoming, hidden | BUSTER_TIER0_ARGUMENT_REGISTERS | BUSTER_TIER0_FIXED_ARGUMENT_REGISTERS, &registers) &&
                (taken & registers) == 0;
        taken |= registers;
    }
    const uint32_t error = function->swift_error_parameter;
    const bool error_parameter = error == 0 || (error <= function->parameter_count && function->local_classes[error - 1] == BUSTER_TYPED_CLASS_U64 &&
                                                (function->local_flags[error - 1] & BUSTER_TYPED_LOCAL_ADDRESS_TAKEN) != 0 &&
                                                function->parameters[error - 1].kind == BUSTER_ABI_LOCATION_REGISTERS &&
                                                function->parameters[error - 1].registers[0] == BUSTER_ABI_R12);
    return valid && error_parameter && (function->result.callee_pop_slots == 0 ||
                                       (function->incoming_variadic == 0 && function->result.callee_pop_slots == abi_swift_callee_pop_slots(tier0_incoming_bytes(function))));
}

// The aggregates' metadata (argument_sizes, call_result_objects and result_size; the parameters that are objects
// tier0_parameters_valid checks), checked by both compile paths too, so that no emitter reads or writes out of place:
// each call of a function that passes or receives aggregates (tier0_call_valid; a function without argument_sizes and
// call_result_objects has its typed stream's calls, which tier0_validate checks as the compile paths' precondition, at no
// cost to them), and a function whose result goes through a hidden pointer taking it as parameter 0 (U64, in rdi).
static bool tier0_aggregates_valid(const Tier0Function* function)
{
    bool valid = (function->argument_sizes == 0 && function->call_result_objects == 0) || tier0_calls_valid(function);
    if (function->result_size != 0)
    {
        valid = valid && tier0_aggregate_result_valid(function->result, function->result_size);
    }
    else if (function->result.kind == BUSTER_ABI_RESULT_MEMORY)
    {
        const AbiLocation hidden = function->parameter_count != 0 ? function->parameters[0] : (AbiLocation){ 0 };
        valid = valid && function->parameter_count != 0 && !tier0_is_object(function, 0) && function->local_classes[0] == BUSTER_TYPED_CLASS_U64 &&
                hidden.kind == BUSTER_ABI_LOCATION_REGISTERS && hidden.registers[0] == abi_hidden_register(function->result);
    }
    return valid;
}

// What an entry pops and pushes, by kind: its first operand's stack (none, its own class's, its last operand's class's,
// or the integer stack: an address), whether it has a last operand (the entry before it, of that entry's class), and
// what it pushes (none, a value of its class, or an integer). CALL's are its arguments' and result's, and X86's its
// row's operands' and result's (tier0_operation_effects).
#define BUSTER_TIER0_STACK_NONE 0
#define BUSTER_TIER0_STACK_CLASS 1
#define BUSTER_TIER0_STACK_OPERAND 2
#define BUSTER_TIER0_STACK_INTEGER 3

typedef struct Tier0Shape Tier0Shape;
struct Tier0Shape
{
    uint8_t first;
    uint8_t last;
    uint8_t push;
};

#define BUSTER_TIER0_LEAF { BUSTER_TIER0_STACK_NONE, BUSTER_TIER0_STACK_NONE, BUSTER_TIER0_STACK_CLASS }
#define BUSTER_TIER0_UNARY { BUSTER_TIER0_STACK_NONE, BUSTER_TIER0_STACK_OPERAND, BUSTER_TIER0_STACK_CLASS }
#define BUSTER_TIER0_BINARY { BUSTER_TIER0_STACK_CLASS, BUSTER_TIER0_STACK_OPERAND, BUSTER_TIER0_STACK_CLASS }
#define BUSTER_TIER0_COMPARE { BUSTER_TIER0_STACK_OPERAND, BUSTER_TIER0_STACK_OPERAND, BUSTER_TIER0_STACK_INTEGER }
#define BUSTER_TIER0_ADDRESSED { BUSTER_TIER0_STACK_INTEGER, BUSTER_TIER0_STACK_OPERAND, BUSTER_TIER0_STACK_CLASS }
#define BUSTER_TIER0_SINK { BUSTER_TIER0_STACK_NONE, BUSTER_TIER0_STACK_OPERAND, BUSTER_TIER0_STACK_NONE }
static const Tier0Shape tier0_shapes[BUSTER_TYPED_KIND_LIMIT] = {
    [BUSTER_TYPED_CONST] = BUSTER_TIER0_LEAF,
    [BUSTER_TYPED_LOCAL] = BUSTER_TIER0_LEAF,
    [BUSTER_TYPED_LOCAL_ADDRESS] = BUSTER_TIER0_LEAF,
    [BUSTER_TYPED_GLOBAL] = BUSTER_TIER0_LEAF,
    [BUSTER_TYPED_GLOBAL_ADDRESS] = BUSTER_TIER0_LEAF,
    [BUSTER_TYPED_DUP] = BUSTER_TIER0_LEAF,
    [BUSTER_TYPED_NEG] = BUSTER_TIER0_UNARY,
    [BUSTER_TYPED_NOT] = BUSTER_TIER0_UNARY,
    [BUSTER_TYPED_CONVERT] = BUSTER_TIER0_UNARY,
    [BUSTER_TYPED_LOAD] = BUSTER_TIER0_UNARY,
    [BUSTER_TYPED_ADD] = BUSTER_TIER0_BINARY,
    [BUSTER_TYPED_SUB] = BUSTER_TIER0_BINARY,
    [BUSTER_TYPED_MUL] = BUSTER_TIER0_BINARY,
    [BUSTER_TYPED_DIV] = BUSTER_TIER0_BINARY,
    [BUSTER_TYPED_MOD] = BUSTER_TIER0_BINARY,
    [BUSTER_TYPED_AND] = BUSTER_TIER0_BINARY,
    [BUSTER_TYPED_OR] = BUSTER_TIER0_BINARY,
    [BUSTER_TYPED_XOR] = BUSTER_TIER0_BINARY,
    [BUSTER_TYPED_SHL] = BUSTER_TIER0_BINARY,
    [BUSTER_TYPED_SHR] = BUSTER_TIER0_BINARY,
    [BUSTER_TYPED_PTR_ADD] = BUSTER_TIER0_ADDRESSED,
    [BUSTER_TYPED_EQ] = BUSTER_TIER0_COMPARE,
    [BUSTER_TYPED_NE] = BUSTER_TIER0_COMPARE,
    [BUSTER_TYPED_LT] = BUSTER_TIER0_COMPARE,
    [BUSTER_TYPED_LE] = BUSTER_TIER0_COMPARE,
    [BUSTER_TYPED_GT] = BUSTER_TIER0_COMPARE,
    [BUSTER_TYPED_GE] = BUSTER_TIER0_COMPARE,
    [BUSTER_TYPED_STORE] = BUSTER_TIER0_ADDRESSED,
    [BUSTER_TYPED_SET] = { BUSTER_TIER0_STACK_INTEGER, BUSTER_TIER0_STACK_OPERAND, BUSTER_TIER0_STACK_NONE },
    [BUSTER_TYPED_STORE_LOCAL] = BUSTER_TIER0_UNARY,
    [BUSTER_TYPED_SET_LOCAL] = BUSTER_TIER0_SINK,
    [BUSTER_TYPED_STORE_GLOBAL] = BUSTER_TIER0_UNARY,
    [BUSTER_TYPED_SET_GLOBAL] = BUSTER_TIER0_SINK,
    [BUSTER_TYPED_CALL] = { BUSTER_TIER0_STACK_NONE, BUSTER_TIER0_STACK_NONE, BUSTER_TIER0_STACK_CLASS },
    [BUSTER_TYPED_DISCARD] = BUSTER_TIER0_SINK,
    [BUSTER_TYPED_BRANCH_FALSE] = BUSTER_TIER0_SINK,
    [BUSTER_TYPED_BRANCH_TRUE] = BUSTER_TIER0_SINK,
    [BUSTER_TYPED_JUMP] = { BUSTER_TIER0_STACK_NONE, BUSTER_TIER0_STACK_NONE, BUSTER_TIER0_STACK_NONE },
    [BUSTER_TYPED_JUMP_VALUE] = BUSTER_TIER0_SINK,
    [BUSTER_TYPED_RETURN] = BUSTER_TIER0_SINK,
    [BUSTER_TYPED_COPY] = { BUSTER_TIER0_STACK_INTEGER, BUSTER_TIER0_STACK_OPERAND, BUSTER_TIER0_STACK_NONE },
    [BUSTER_TYPED_ALLOCA] = BUSTER_TIER0_UNARY,
    [BUSTER_TYPED_STACK_SAVE] = BUSTER_TIER0_LEAF,
    [BUSTER_TYPED_STACK_RESTORE] = BUSTER_TIER0_SINK,
    [BUSTER_TYPED_JUMP_INDIRECT] = BUSTER_TIER0_SINK,
    [BUSTER_TYPED_TAIL_CALL] = { BUSTER_TIER0_STACK_NONE, BUSTER_TIER0_STACK_NONE, BUSTER_TIER0_STACK_NONE },
    [BUSTER_TYPED_X86] = { BUSTER_TIER0_STACK_NONE, BUSTER_TIER0_STACK_NONE, BUSTER_TIER0_STACK_CLASS },
    [BUSTER_TYPED_FENCE] = { BUSTER_TIER0_STACK_NONE, BUSTER_TIER0_STACK_NONE, BUSTER_TIER0_STACK_NONE },
    [BUSTER_TYPED_ATOMIC_RMW] = BUSTER_TIER0_ADDRESSED,
    [BUSTER_TYPED_ATOMIC_CAS] = BUSTER_TIER0_BINARY,
    [BUSTER_TYPED_FRAME_ADDRESS] = BUSTER_TIER0_LEAF,
    [BUSTER_TIER0_KIND_GOT] = BUSTER_TIER0_LEAF,
    [BUSTER_TIER0_KIND_GOT + 1] = BUSTER_TIER0_LEAF,
    [BUSTER_TIER0_KIND_GOT + 2] = BUSTER_TIER0_UNARY,
    [BUSTER_TIER0_KIND_GOT + 3] = BUSTER_TIER0_SINK,
    [BUSTER_TIER0_KIND_LOCAL_EXEC] = BUSTER_TIER0_LEAF,
    [BUSTER_TIER0_KIND_LOCAL_EXEC + 1] = BUSTER_TIER0_LEAF,
    [BUSTER_TIER0_KIND_LOCAL_EXEC + 2] = BUSTER_TIER0_UNARY,
    [BUSTER_TIER0_KIND_LOCAL_EXEC + 3] = BUSTER_TIER0_SINK,
    [BUSTER_TIER0_KIND_INITIAL_EXEC] = BUSTER_TIER0_LEAF,
    [BUSTER_TIER0_KIND_INITIAL_EXEC + 1] = BUSTER_TIER0_LEAF,
    [BUSTER_TIER0_KIND_INITIAL_EXEC + 2] = BUSTER_TIER0_UNARY,
    [BUSTER_TIER0_KIND_INITIAL_EXEC + 3] = BUSTER_TIER0_SINK,
};

// Whether a kind names a symbol (GLOBAL, GLOBAL_ADDRESS, STORE_GLOBAL and SET_GLOBAL), which the access column reaches.
static bool tier0_global_kind(uint32_t kind)
{
    return kind == BUSTER_TYPED_GLOBAL || kind == BUSTER_TYPED_GLOBAL_ADDRESS || kind == BUSTER_TYPED_STORE_GLOBAL || kind == BUSTER_TYPED_SET_GLOBAL;
}

static bool tier0_label(const uint64_t* labels, uint32_t entry)
{
    return ((labels[entry >> 6] >> (entry & 63)) & 1) != 0;
}

// The jump tables' columns (Tier0Function.table_jumps): each table's jump a JUMP_INDIRECT, after the one before; each
// label of no table or of one of them, table t's labels after table t - 1's (each table's at its dispatch); and each table
// with a label. An optional table_addresses column names direct U64 symbol addresses before their jumps, in entry
// order, which ir_lower can safely materialize in its preheader without moving a load or a TLS access (#1217).
static bool tier0_jump_tables_valid(const Tier0Function* function)
{
    const uint32_t tables = function->table_count;
    bool valid = tables == 0 || (function->label_tables != 0 && function->table_jumps != 0 && function->label_entries != 0);
    for (uint32_t t = 0; valid && t < tables; t += 1)
    {
        const uint32_t entry = function->table_jumps[t];
        valid = entry < function->count && function->kinds[entry] == BUSTER_TYPED_JUMP_INDIRECT && (t == 0 || function->table_jumps[t - 1] < entry);
        if (valid && function->table_addresses != 0)
        {
            const uint32_t address = function->table_addresses[t];
            valid = address < entry && (t == 0 || function->table_addresses[t - 1] < address) &&
                    function->kinds[address] == BUSTER_TYPED_GLOBAL_ADDRESS && function->classes[address] == BUSTER_TYPED_CLASS_U64;
            if (valid)
            {
                const uint64_t symbol = function->values[address];
                valid = symbol != 0 && symbol <= UINT32_MAX &&
                        (function->symbol_access == 0 || (symbol < function->symbol_count && function->symbol_access[symbol] == BUSTER_TIER0_ACCESS_DIRECT));
            }
        }
    }
    uint32_t next = 1;
    for (uint32_t k = 0; valid && tables != 0 && k < function->label_count; k += 1)
    {
        const uint32_t table = function->label_tables[k];
        valid = table == 0 || table == next - 1 || table == next;
        next += valid && table == next ? 1 : 0;
    }
    return valid && next == tables + 1;
}

// Whether entry i takes a last operand whose class the compile reads from the entry before it (its stack in
// tier0_raw_effects, and the entry's template key and variant): a kind whose shape has one, but RETURN of nothing. A
// call reads its own arguments' classes.
static bool tier0_takes_last(const Tier0Function* function, uint32_t i)
{
    const uint8_t kind = function->kinds[i];
    return tier0_shapes[kind].last == BUSTER_TIER0_STACK_OPERAND && !(kind == BUSTER_TYPED_RETURN && function->classes[i] == BUSTER_TYPED_CLASS_VOID);
}

// Whether LOCAL, STORE_LOCAL and SET_LOCAL of a VECTOR may name local `local` (below the count): an object of the
// vector's bytes (4, 8, 16, 32 or 64), all of which the entries read or write, but an address-only one.
static bool tier0_vector_object(const Tier0Function* function, uint64_t local)
{
    return tier0_is_object(function, local) && tier0_vector_value_bytes_valid(function->local_sizes[local]) &&
           (function->local_flags[local] & BUSTER_TYPED_LOCAL_ADDRESS_ONLY) == 0;
}

// Whether LOCAL, STORE_LOCAL and SET_LOCAL of class `class` may name local `local` (below the count) as an object: one of
// at least the class's bytes (a memory class's slot's 16), but an address-only one (a va_list's, a variadic frame's
// anchor), whose first bytes the entries read and write, as its home's, the place in the frame it has as a slot would:
// a front end's temporaries of a memory class and its locals, which live in memory, and its values that must (one aligned
// past 8 bytes, its object's alignment). A value's local of the class is named otherwise.
static bool tier0_value_object(const Tier0Function* function, uint64_t local, uint32_t class)
{
    return class != BUSTER_TYPED_CLASS_VOID && class < BUSTER_TYPED_CLASSES && tier0_is_object(function, local) &&
           function->local_sizes[local] >= tier0_class_bytes(class) && (function->local_flags[local] & BUSTER_TYPED_LOCAL_ADDRESS_ONLY) == 0;
}

static __mmask64 tier0_lanes(int64_t first, uint32_t count);
static __m512i tier0_bytes_at(const uint8_t* column, int64_t first, uint32_t count);

// The asm body call row `call` runs in its place (#1839, Tier0AsmBody), or 0 for a call of a callee.
static const Tier0AsmBody* tier0_call_body(const Tier0Function* function, uint32_t call)
{
    const uint32_t index = function->call_asm != 0 ? function->call_asm[call] : 0;
    return index != 0 && index <= function->asm_body_count ? &function->asm_bodies[index - 1] : 0;
}

static const Tier0Operation* tier0_asm_projection(const Tier0Function* function, uint32_t entry)
{
    const bool row = entry < function->count && function->kinds[entry] == BUSTER_TYPED_X86 &&
                     function->values[entry] < function->operation_count && function->operations != NULL;
    const Tier0Operation* operation = row ? function->operations + function->values[entry] : NULL;
    return operation != NULL && operation->asm_result != 0 ? operation : NULL;
}

static bool tier0_asm_result_class(const Tier0AsmBody* body, uint32_t reg, uint32_t class)
{
    const uint32_t bit = reg < 32 ? 1u << reg : 0;
    const bool wide = (body->result_wide & bit) != 0;
    const bool typed = reg >= 16 ? class == (wide ? BUSTER_TYPED_CLASS_F64 : BUSTER_TYPED_CLASS_F32) :
                       wide ? class == BUSTER_TYPED_CLASS_I64 || class == BUSTER_TYPED_CLASS_U64 :
                              class == BUSTER_TYPED_CLASS_I32 || class == BUSTER_TYPED_CLASS_U32;
    return (body->result_registers & bit) != 0 && typed;
}

// Validate the whole result group before any consumer captures registers. The primary CALL and every secondary X86
// projection are followed by their own SET_LOCAL, in source output order, each declared register exactly once.
// The result is the last SET_LOCAL's entry, or UINT32_MAX. At most 32 outputs are representable by the mask.
static uint32_t tier0_asm_result_group(const Tier0Function* function, uint32_t entry, const Tier0AsmBody* body)
{
    bool valid = body->result != 0 && body->result <= 32 && body->result_registers != 0;
    uint32_t remaining = body->result_registers;
    uint32_t reg = valid ? body->result - 1u : 0;
    uint32_t class = function->classes[entry];
    uint32_t at = entry;
    while (valid && remaining != 0)
    {
        valid = tier0_asm_result_class(body, reg, class) && (remaining & (1u << reg)) != 0 && at + 1 < function->count;
        if (valid)
        {
            at += 1;
            const uint64_t local = function->values[at];
            valid = function->kinds[at] == BUSTER_TYPED_SET_LOCAL && function->classes[at] == class && local < function->local_count &&
                    function->local_classes[local] == class && !tier0_is_object(function, local) &&
                    (function->local_flags[local] & (BUSTER_TYPED_LOCAL_ADDRESS_ONLY | BUSTER_TYPED_LOCAL_VOLATILE)) == 0;
            remaining &= ~(1u << reg);
        }
        if (valid && remaining != 0)
        {
            at += 1;
            const Tier0Operation* operation = tier0_asm_projection(function, at);
            valid = operation != NULL && operation->asm_result <= 32 && operation->operand_count == 0 && operation->record_count == 0 &&
                    operation->result_class == function->classes[at] && operation->result_bytes == 0;
            reg = valid ? operation->asm_result - 1u : 0;
            class = valid ? operation->result_class : BUSTER_TYPED_CLASS_VOID;
        }
    }
    return valid ? at : UINT32_MAX;
}

// A projection is meaningful only in the contiguous group of the preceding body call. This also rejects one in a
// function with no asm bodies, without adding a full-function scan to the common function-header validator.
static bool tier0_asm_projection_valid(const Tier0Function* function, uint32_t entry)
{
    uint32_t at = entry;
    bool valid = false;
    for (uint32_t n = 0; !valid && at >= 2 && n < 32; n += 1)
    {
        if (function->kinds[at - 1] != BUSTER_TYPED_SET_LOCAL)
        {
            break;
        }
        at -= 2;
        if (function->kinds[at] == BUSTER_TYPED_CALL && function->values[at] < function->call_count)
        {
            const Tier0AsmBody* body = tier0_call_body(function, (uint32_t)function->values[at]);
            const uint32_t last = body != NULL ? tier0_asm_result_group(function, at, body) : UINT32_MAX;
            valid = last != UINT32_MAX && entry < last;
            break;
        }
        if (tier0_asm_projection(function, at) == NULL)
        {
            break;
        }
    }
    return valid;
}

static bool tier0_asm_result_interior(const Tier0Function* function, uint32_t entry)
{
    bool interior = tier0_asm_projection(function, entry) != NULL;
    if (!interior && entry != 0 && entry < function->count && function->kinds[entry] == BUSTER_TYPED_SET_LOCAL)
    {
        const uint32_t prior = entry - 1;
        const bool call = function->kinds[prior] == BUSTER_TYPED_CALL && function->values[prior] < function->call_count;
        const Tier0AsmBody* body = call ? tier0_call_body(function, (uint32_t)function->values[prior]) : NULL;
        interior = tier0_asm_projection(function, prior) != NULL || (body != NULL && body->result_registers != 0);
    }
    return interior;
}

// Whether the asm bodies (#1839) are as Tier0AsmBody has them: each named by call rows of the body target alone (whose
// arguments are its register operands, in their registers), which CALL entries of class VOID, I32 (an asm goto's exit)
// or a declared scalar result make; its block an object of the function's; and its touched registers none that holds
// the frame (rsp, rbp, r15). The entries go 64 kinds at a time. Out of line and cold: few functions have them.
static __attribute__((noinline, cold)) bool tier0_asm_bodies_check(const Tier0Function* function)
{
    bool valid = function->call_asm != 0 && (function->asm_body_count == 0 || function->asm_bodies != 0);
    // Whether an entry may be inside a result group (tier0_asm_result_interior): only past a body with result
    // registers, or as an operation's projection.
    bool groups = function->operation_count != 0;
    for (uint32_t b = 0; valid && b < function->asm_body_count; b += 1)
    {
        const Tier0AsmBody* body = &function->asm_bodies[b];
        groups = groups || body->result_registers != 0;
        valid = (body->block == BUSTER_TIER0_ASM_NO_BLOCK || (body->block < function->local_count && tier0_is_object(function, body->block))) &&
                (body->count == 0 || body->records != 0) &&
                (body->touched & (1u << X86_REGISTER_RSP | 1u << X86_REGISTER_RBP | 1u << X86_REGISTER_R15)) == 0;
        valid = valid && (body->result_wide & ~body->result_registers) == 0 && (body->result_registers & ~body->touched) == 0 &&
                (body->result_registers == 0 || (body->result != 0 && body->result <= 32 &&
                                                (body->result_registers & (1u << (body->result - 1))) != 0 && body->exits == 0 && !body->leaves));
        valid = valid && body->branch_count <= body->count && (body->branch_count == 0 || (body->branches != 0 && body->targets != 0));
        for (uint32_t b = 0; valid && b < body->branch_count; b += 1)
        {
            valid = body->branches[b] < body->count && (b == 0 || body->branches[b - 1] < body->branches[b]) && body->targets[b] <= body->count;
        }
        valid = valid && (body->label_count == 0 || (body->label_records != 0 && body->label_names != 0)) &&
                (body->exits == 0 || (body->goto_labels != 0 && body->exits < body->count &&
                                      (uint64_t)body->exits + 2 * (uint64_t)body->goto_labels + 2 <= body->count));
        for (uint32_t k = 0; valid && k < body->label_count; k += 1)
        {
            valid = body->label_records[k] <= body->count;
        }
        for (uint32_t r = 0; valid && r < body->count; r += 1)
        {
            const X86Instruction* record = &body->records[r];
            const bool block = (record->mode & BUSTER_X86_MODE_MEMORY) != 0 && (record->mode & BUSTER_X86_MODE_BASE) != 0 && record->rm == BUSTER_TIER0_ASM_BLOCK;
            valid = !block || body->block != BUSTER_TIER0_ASM_NO_BLOCK;
        }
    }
    for (uint32_t c = 0; valid && c < function->call_count; c += 1)
    {
        const uint32_t index = function->call_asm[c];
        valid = index == 0 ? function->call_targets[c] != BUSTER_TIER0_CALL_ASM_TARGET
                           : index <= function->asm_body_count && function->call_targets[c] == BUSTER_TIER0_CALL_ASM_TARGET &&
                                 (function->call_tails == 0 || function->call_tails[c] == 0) && (function->call_result_objects == 0 || function->call_result_objects[c] == 0) &&
                                 !function->call_variadic[c];
    }
    // The entries, 64 kinds at a time: the calls' entries a call at a time, and the branches' targets a branch at a time
    // where a result group may be.
    for (uint32_t first = 0; valid && first < function->count; first += 64)
    {
        const __mmask64 lanes = tier0_lanes(first, function->count);
        const __m512i kinds = tier0_bytes_at(function->kinds, first, function->count);
        uint64_t rows = lanes & (_mm512_cmpeq_epi8_mask(kinds, _mm512_set1_epi8(BUSTER_TYPED_CALL)) | _mm512_cmpeq_epi8_mask(kinds, _mm512_set1_epi8(BUSTER_TYPED_TAIL_CALL)));
        uint64_t branches = groups ? lanes & _mm512_cmpge_epu8_mask(kinds, _mm512_set1_epi8(BUSTER_TYPED_BRANCH_FALSE)) & _mm512_cmple_epu8_mask(kinds, _mm512_set1_epi8(BUSTER_TYPED_JUMP_VALUE)) : 0;
        for (; valid && rows != 0; rows &= rows - 1)
        {
            const uint32_t i = first + (uint32_t)__builtin_ctzll(rows);
            const uint32_t kind = function->kinds[i];
            const bool body = function->values[i] < function->call_count && function->call_asm[function->values[i]] != 0;
            // Void, or an asm goto's exit number (#1839's item 2), an int the body leaves in eax as a call's result, or an
            // output of 4 or 8 bytes in its body's result register (#2144).
            const Tier0AsmBody* asm_body = body && function->call_asm[function->values[i]] <= function->asm_body_count ?
                                               &function->asm_bodies[function->call_asm[function->values[i]] - 1] : 0;
            const uint32_t class = function->classes[i];
            const bool returned = asm_body != 0 && asm_body->result != 0;
            valid = !body || (kind == BUSTER_TYPED_CALL && asm_body != 0 &&
                              (asm_body->result_registers != 0 ? tier0_asm_result_group(function, i, asm_body) != UINT32_MAX :
                               returned ? asm_body->result <= 16 && asm_body->result - 1 != X86_REGISTER_RSP && asm_body->exits == 0 &&
                                              ((asm_body->touched >> (asm_body->result - 1)) & 1) != 0 &&
                                              (class == BUSTER_TYPED_CLASS_I32 || class == BUSTER_TYPED_CLASS_U32 || class == BUSTER_TYPED_CLASS_I64 || class == BUSTER_TYPED_CLASS_U64) :
                                          (class == BUSTER_TYPED_CLASS_VOID || class == BUSTER_TYPED_CLASS_I32)));
        }
        for (; valid && branches != 0; branches &= branches - 1)
        {
            const uint32_t i = first + (uint32_t)__builtin_ctzll(branches);
            valid = function->values[i] >= function->count || !tier0_asm_result_interior(function, (uint32_t)function->values[i]);
        }
    }
    for (uint32_t l = 0; valid && l < function->label_count; l += 1)
    {
        valid = function->label_entries != NULL && !tier0_asm_result_interior(function, function->label_entries[l]);
    }
    return valid;
}

static bool tier0_asm_bodies_valid(const Tier0Function* function)
{
    return (function->call_asm == 0 && function->asm_body_count == 0) || tier0_asm_bodies_check(function);
}

// Where an X86 entry's roles are (tier0_operation_placement), from its depths before it, d and f: each operand's place
// by operand, the first pushed first at the lowest depth of its stack (an integer's register, a floating value's XMM
// register, a VECTOR's integer depth, its slot's); the integer result's register and the floating result's, at the
// first depth of their stack's operands (at d or f with none); the scratch registers, the depth registers from d on (from
// d + 1 where an integer result takes d's); and the first VECTOR register, the floating stack's from f on (from f + 1
// where a floating result takes f's), which a VEX form names below 16 and an EVEX form below 32. `scratch_depth` is the
// first scratch register's depth, and `result_depth` the result's on its stack.
typedef struct Tier0Placement Tier0Placement;
struct Tier0Placement
{
    uint8_t operands[BUSTER_TIER0_OPERATION_OPERANDS];
    uint8_t scratch[BUSTER_TIER0_SCRATCH];
    uint8_t integer_result;
    uint8_t floating_result;
    uint8_t vector;
    int32_t scratch_depth;
    int32_t result_depth;
    // The opmask registers' roles (#179, tier0_operation_mask_place): each mask operand's, the mask result's and the
    // mask scratch registers'.
    uint8_t masks[BUSTER_TIER0_OPERATION_OPERANDS];
    uint8_t mask_scratch[BUSTER_TIER0_SCRATCH];
    uint8_t mask_result;
};

// Whether an /is4 operand is the form's: a register in the immediate's bits 7 to 4, of the reg operand's class.
static bool tier0_form_is4(const X86FormDescription* description)
{
    const uint8_t syntax = description->syntax;
    return syntax == X86_SYNTAX_REG_VVVV_RM_IS4 || syntax == X86_SYNTAX_REG_VVVV_IS4_RM || syntax == X86_SYNTAX_REG_VVVV_RM_IS4_IMM ||
           syntax == X86_SYNTAX_REG_VVVV_IS4_RM_IMM;
}

// A row's record's register fields, as its form has them (tier0_operation_fields): up to four, each a pointer to its byte
// in the record and its register class (BUSTER_X86_CLASS_*, a memory operand's base and a general index GPR64's, a VSIB
// index its vector class's); and whether the form has an /is4 operand, whose role (j, for VECTOR(j)) is in the
// immediate's bits 7 to 4.
#define BUSTER_TIER0_FIELDS 4
typedef struct Tier0Fields Tier0Fields;
struct Tier0Fields
{
    uint8_t* bytes[BUSTER_TIER0_FIELDS];
    uint8_t classes[BUSTER_TIER0_FIELDS];
    uint32_t count;
    bool is4;
};

static Tier0Fields tier0_operation_fields(X86Instruction* record)
{
    const X86FormDescription* description = x86_form_description(record->form);
    Tier0Fields fields;
    memset(&fields, 0, sizeof(fields));
    const uint16_t operands[2] = { description->reg, description->vvvv };
    uint8_t* bytes[2] = { &record->reg, &record->vvvv };
    for (uint32_t k = 0; k < 2; k += 1)
    {
        if ((operands[k] & BUSTER_X86_OPERAND_CLASS) != BUSTER_X86_CLASS_NONE)
        {
            fields.bytes[fields.count] = bytes[k];
            fields.classes[fields.count] = (uint8_t)(operands[k] & BUSTER_X86_OPERAND_CLASS);
            fields.count += 1;
        }
    }
    if (record->mode == BUSTER_X86_REGISTER_DIRECT && (description->rm & BUSTER_X86_OPERAND_CLASS) != BUSTER_X86_CLASS_NONE)
    {
        fields.bytes[fields.count] = &record->rm;
        fields.classes[fields.count] = (uint8_t)(description->rm & BUSTER_X86_OPERAND_CLASS);
        fields.count += 1;
    }
    else if (record->mode != BUSTER_X86_REGISTER_DIRECT)
    {
        if ((record->mode & BUSTER_X86_MODE_BASE) != 0)
        {
            fields.bytes[fields.count] = &record->rm;
            fields.classes[fields.count] = BUSTER_X86_CLASS_GPR64;
            fields.count += 1;
        }
        if ((record->mode & BUSTER_X86_MODE_INDEX) != 0)
        {
            const bool vsib = (description->rm & BUSTER_X86_OPERAND_VSIB) != 0;
            fields.bytes[fields.count] = &record->index;
            fields.classes[fields.count] = (uint8_t)(vsib ? description->rm & BUSTER_X86_OPERAND_CLASS : BUSTER_X86_CLASS_GPR64);
            fields.count += 1;
        }
    }
    fields.is4 = tier0_form_is4(description);
    return fields;
}

// Whether a register class is a vector register's (XMM, YMM, ZMM) or a general register's (16, 32 or 64 bits).
static bool tier0_vector_register_class(uint32_t class)
{
    return class == BUSTER_X86_CLASS_XMM || class == BUSTER_X86_CLASS_YMM || class == BUSTER_X86_CLASS_ZMM;
}

static bool tier0_general_register_class(uint32_t class)
{
    return class == BUSTER_X86_CLASS_GPR8 || class == BUSTER_X86_CLASS_GPR16 || class == BUSTER_X86_CLASS_GPR32 || class == BUSTER_X86_CLASS_GPR64;
}

// A role's register by `placement` (tier0_operation_placement's), in a field of register class `class`: in a vector
// register's, VECTOR(j)'s, FLOATING(j)'s or FLOATING_RESULT's; in a general register's, INTEGER(j)'s, INTEGER_RESULT's or
// SCRATCH(k)'s; in an opmask register's, MASK(j)'s, MASK_RESULT's or MASK_SCRATCH(k)'s, or a number, itself.
static uint8_t tier0_operation_register(uint8_t role, uint32_t class, const Tier0Placement* placement)
{
    uint8_t reg = role;
    if (tier0_vector_register_class(class))
    {
        reg = role < BUSTER_TIER0_ROLE_FLOATING(0)        ? (uint8_t)(placement->vector + (role & 15))
              : role == BUSTER_TIER0_ROLE_FLOATING_RESULT ? placement->floating_result
                                                          : placement->operands[role & 7];
    }
    else if (tier0_general_register_class(class))
    {
        reg = role == BUSTER_TIER0_ROLE_INTEGER_RESULT ? placement->integer_result
              : role >= BUSTER_TIER0_ROLE_SCRATCH(0)   ? placement->scratch[role & 3]
                                                       : placement->operands[role & 7];
    }
    else if (class == BUSTER_X86_CLASS_OPMASK && role >= BUSTER_TIER0_ROLE)
    {
        reg = role == BUSTER_TIER0_ROLE_MASK_RESULT       ? placement->mask_result
              : role >= BUSTER_TIER0_ROLE_MASK_SCRATCH(0) ? placement->mask_scratch[role & 3]
                                                          : placement->masks[role & 7];
    }
    return reg;
}

// A row's record with its roles placed (tier0_emit_operation's, and tier0_operation_valid's with a placement of its own).
static X86Instruction tier0_operation_place(X86Instruction record, const Tier0Placement* placement)
{
    Tier0Fields fields = tier0_operation_fields(&record);
    for (uint32_t k = 0; k < fields.count; k += 1)
    {
        *fields.bytes[k] = tier0_operation_register(*fields.bytes[k], fields.classes[k], placement);
    }
    if (fields.is4)
    {
        const uint32_t reg = (uint32_t)placement->vector + ((uint32_t)record.immediate >> 4 & 15);
        record.immediate = (int32_t)((reg << 4) | ((uint32_t)record.immediate & 15));
    }
    if ((record.decorations & BUSTER_TIER0_DECORATION_ROLE) != 0)
    {
        // An opmask decoration's role, MASK(j) or MASK_SCRATCH(k), as its register.
        const uint32_t index = record.decorations & BUSTER_X86_DECORATION_MASK;
        const uint8_t reg = (record.decorations & BUSTER_TIER0_DECORATION_MASK_SCRATCH(0)) != 0 ? placement->mask_scratch[index & 3] : placement->masks[index];
        record.decorations = (uint8_t)((record.decorations & ~(BUSTER_TIER0_DECORATION_ROLE | BUSTER_X86_DECORATION_MASK)) | reg);
    }
    return record;
}

// What a row's records do with the opmask registers (#179, tier0_operation_masks): its mask operands, whether its result
// is a mask, one past the highest MASK_SCRATCH(k) its fields and decorations name (0 for none), whether they name a
// role at all, and the registers they name by number, k1 to k7 (a bit per register, a pair's two: VP2INTERSECT's).
typedef struct Tier0Masks Tier0Masks;
struct Tier0Masks
{
    uint32_t operands;
    bool result;
    uint32_t scratch;
    bool roles;
    uint32_t named;
};

static Tier0Masks tier0_operation_masks(const Tier0Operation* operation)
{
    Tier0Masks masks = { 0, tier0_class_mask(operation->result_class), 0, false, 0 };
    for (uint32_t j = 0; j < operation->operand_count; j += 1)
    {
        masks.operands += tier0_class_mask(operation->operand_classes[j]) ? 1 : 0;
    }
    for (uint32_t r = 0; r < operation->record_count; r += 1)
    {
        const X86Instruction* record = &operation->records[r];
        const X86FormDescription* description = x86_form_description(record->form);
        const uint16_t operands[3] = { description->reg, description->vvvv, record->mode == BUSTER_X86_REGISTER_DIRECT ? description->rm : (uint16_t)0 };
        const uint8_t fields[3] = { record->reg, record->vvvv, record->rm };
        for (uint32_t k = 0; k < 3; k += 1)
        {
            if ((operands[k] & BUSTER_X86_OPERAND_CLASS) == BUSTER_X86_CLASS_OPMASK)
            {
                const uint8_t role = fields[k];
                const bool scratch = role >= BUSTER_TIER0_ROLE_MASK_SCRATCH(0);
                masks.roles |= role >= BUSTER_TIER0_ROLE;
                masks.scratch = scratch && (uint32_t)(role & 3) + 1 > masks.scratch ? (uint32_t)(role & 3) + 1 : masks.scratch;
                masks.named |= role < 8 ? (operands[k] == BUSTER_X86_OPERAND_KP ? 3u : 1u) << role : 0;
            }
        }
        const uint32_t decoration = record->decorations;
        const uint32_t index = decoration & BUSTER_X86_DECORATION_MASK;
        const bool scratch = (decoration & BUSTER_TIER0_DECORATION_MASK_SCRATCH(0)) != 0;
        masks.roles |= (decoration & BUSTER_TIER0_DECORATION_ROLE) != 0;
        masks.scratch = scratch && (index & 3) + 1 > masks.scratch ? (index & 3) + 1 : masks.scratch;
        masks.named |= (decoration & BUSTER_TIER0_DECORATION_ROLE) == 0 ? 1u << index : 0;
    }
    masks.named &= 0xfe;
    return masks;
}

// Whether a function returns a long double's value, in st0 from slot 0, where every RETURN leaves it.
static bool tier0_x87_returns(const Tier0Function* function)
{
    return function->result_size == 0 && tier0_x87_parts(function->result) != 0;
}

// ---------------------------------------------------------------------------------------------------------------------
// Validation

// The stream's rules, checked by running it as a stack machine over one stack of classes (in push order, which the two
// register stacks project), with a hash of the stack recorded at each target when control first reaches it and
// compared on every other arrival.
typedef struct Tier0Validator Tier0Validator;
struct Tier0Validator
{
    uint8_t* stack;
    uint32_t depth;
    bool reachable;
    Tier0Check check;
    // Each target's stack when control first reached it (its depth, and where its copy is in `saved`), for the code
    // only jumps reach.
    uint32_t* saved_depths;
    uint64_t* saved_offsets;
    Arena* saved;
};

static void tier0_reject(Tier0Validator* validator, uint32_t node, const char* rule)
{
    if (validator->check.error == TIER0_OK)
    {
        validator->check.error = TIER0_ERROR_INVALID;
        validator->check.node = node;
        validator->check.rule = rule;
    }
}

// A scratch arena refusal is a memory error, not a rule failure: the caller's lanes can run the part again where
// there is room.
static void tier0_reject_memory(Tier0Validator* validator, uint32_t node)
{
    if (validator->check.error == TIER0_OK)
    {
        validator->check.error = TIER0_ERROR_MEMORY;
        validator->check.node = node;
        validator->check.rule = "no scratch memory";
    }
}

static uint32_t tier0_pop(Tier0Validator* validator, uint32_t node)
{
    uint32_t class = BUSTER_TYPED_CLASS_VOID;
    if (validator->depth == 0)
    {
        tier0_reject(validator, node, "an operand the stack doesn't have");
    }
    else
    {
        validator->depth -= 1;
        class = validator->stack[validator->depth];
    }
    return class;
}

static void tier0_push(Tier0Validator* validator, uint32_t class)
{
    validator->stack[validator->depth] = (uint8_t)class;
    validator->depth += 1;
}

static uint64_t tier0_stack_hash(const Tier0Validator* validator)
{
    uint64_t hash = 0xcbf29ce484222325ull ^ validator->depth;
    for (uint32_t d = 0; d < validator->depth; d += 1)
    {
        hash = (hash ^ validator->stack[d]) * 0x100000001b3ull;
    }
    return hash;
}

// Records the stack at a target (its hash and a copy), or compares it with the one recorded (`hashes` and `seen` per
// entry, and the end).
static void tier0_arrive(Tier0Validator* validator, uint64_t* hashes, uint8_t* seen, uint32_t target, uint32_t node)
{
    const uint64_t hash = tier0_stack_hash(validator);
    if (seen[target] == 0)
    {
        hashes[target] = hash;
        seen[target] = 1;
        uint8_t* copy = BUSTER_ARENA_PUSH_ARRAY(validator->saved, uint8_t, (uint64_t)validator->depth + 1);
        if (copy == 0)
        {
            tier0_reject_memory(validator, node);
        }
        else
        {
            memcpy(copy, validator->stack, validator->depth);
            validator->saved_depths[target] = validator->depth;
            validator->saved_offsets[target] = (uint64_t)(copy - validator->saved->base);
        }
    }
    else if (hashes[target] != hash)
    {
        tier0_reject(validator, node, "a target reached with different stacks");
    }
}

// A VECTOR value in tier0_validate's stack: its bytes in a byte of its own past the classes (17, 18, 20, 24 and 32 for
// 4, 8, 16, 32 and 64), so that a vector's width follows it from depth to depth, and a join compares it, as a class.
#define BUSTER_TIER0_STACK_VECTOR(bytes) (BUSTER_TYPED_CLASS_LIMIT + ((bytes) >> 2))
// A MASK value's (#179), past the vectors': 33, 34, 35 and 36 for 1, 2, 4 and 8 bytes, BUSTER_TIER0_STACK_MASKS for none.
#define BUSTER_TIER0_STACK_MASKS (BUSTER_TIER0_STACK_VECTOR(64) + 1)

static uint32_t tier0_stack_mask(uint64_t bytes)
{
    return bytes == 1 ? BUSTER_TIER0_STACK_MASKS : bytes == 2 ? BUSTER_TIER0_STACK_MASKS + 1 : bytes == 4 ? BUSTER_TIER0_STACK_MASKS + 2 : bytes == 8 ? BUSTER_TIER0_STACK_MASKS + 3 : 0;
}

// Whether a byte of tier0_validate's stack is a mask's, and a vector's.
static bool tier0_stack_is_mask(uint32_t entry)
{
    return entry >= BUSTER_TIER0_STACK_MASKS && entry < BUSTER_TIER0_STACK_MASKS + 4;
}

static bool tier0_stack_is_vector(uint32_t entry)
{
    return entry >= BUSTER_TYPED_CLASS_LIMIT && entry < BUSTER_TIER0_STACK_MASKS;
}

// The class of a byte of tier0_validate's stack: VECTOR for a vector's, MASK for a mask's, the class itself otherwise.
static uint32_t tier0_stack_class(uint32_t entry)
{
    return entry >= BUSTER_TIER0_STACK_MASKS ? BUSTER_TYPED_CLASS_MASK : entry >= BUSTER_TYPED_CLASS_LIMIT ? BUSTER_TYPED_CLASS_VECTOR : entry;
}

// A row's operand's or result's place in tier0_validate's stack: a VECTOR one's or a MASK one's by its bytes.
static uint32_t tier0_stack_operand(uint32_t class, uint32_t bytes)
{
    return tier0_class_vector(class) ? BUSTER_TIER0_STACK_VECTOR(bytes) : tier0_class_mask(class) ? tier0_stack_mask(bytes) : class;
}

// Whether entry i takes its last operand (tier0_takes_last) from a stack whose top has another class than the entry
// before it, which the compile reads for it: in postorder that entry is the operand itself, and a value left under a
// store of its class (an increment's DUP leaves one) has it too. At a target, every way control arrives brings the same
// stack (tier0_arrive), the top's class among it.
static inline __attribute__((always_inline)) bool tier0_last_mismatch(const Tier0Function* function, const Tier0Validator* validator, uint32_t i)
{
    return tier0_takes_last(function, i) && validator->depth != 0 && tier0_stack_class(validator->stack[validator->depth - 1]) != function->classes[i - 1];
}

// The legacy forms a row may have (tier0_operation_form_valid), for the x86 builtins VEX and EVEX have no form of
// (#148): ones that touch no stack, string or fixed register, and whose other effects (flags; the FS and GS bases, the
// shadow stack, the caches, the x87's tags, a transaction, the user interrupts' flag, MSRs) aren't any value Tier 0 keeps
// across an entry. MOV, the flags' tests' SETcc, AND and OR of bytes and MOVZX, ADC, SBB and NEG, CRC32, RDRAND, RDSEED
// and RDPID, the FS and GS bases, the non-temporal and direct stores, the cache lines' flushes, demotion and prefetches,
// FXSAVE (not FXRSTOR, which writes the XMM registers floating values live in), the shadow stack's, SHA's and SSE4A's
// (whose XMM registers are below 16, as VEX's: tier0_operation_reach), EMMS, WBINVD, WBNOINVD and INVPCID, and the
// extensions' (c_check_program_x86.c): RAO-INT's atomic operations, SERIALIZE, UINTR's, PTWRITE, UMONITOR, MOVRS's loads,
// RTM's XEND and XTEST, TSXLDTRK's, ENQCMD's and USER_MSR's register forms.
static const uint16_t tier0_operation_legacy_forms[] = {
    X86_FORM_MOV_R32_IMM32, X86_FORM_MOV_R32_RM32, X86_FORM_MOV_R64_RM64, X86_FORM_MOV_RM16_R16, X86_FORM_MOV_RM32_R32, X86_FORM_MOV_RM64_R64,
    X86_FORM_SETO_RM8, X86_FORM_SETNO_RM8, X86_FORM_SETB_RM8, X86_FORM_SETAE_RM8, X86_FORM_SETE_RM8, X86_FORM_SETNE_RM8, X86_FORM_SETBE_RM8,
    X86_FORM_SETA_RM8, X86_FORM_SETS_RM8, X86_FORM_SETNS_RM8, X86_FORM_SETP_RM8, X86_FORM_SETNP_RM8, X86_FORM_SETL_RM8, X86_FORM_SETGE_RM8,
    X86_FORM_SETLE_RM8, X86_FORM_SETG_RM8, X86_FORM_AND_RM8_R8, X86_FORM_OR_RM8_R8, X86_FORM_MOVZX_R32_RM8, X86_FORM_NEG_RM32, X86_FORM_ADC_R32_RM32,
    X86_FORM_ADC_R64_RM64, X86_FORM_SBB_R32_RM32, X86_FORM_SBB_R64_RM64, X86_FORM_CRC32_R32_RM8, X86_FORM_CRC32_R32_RM16, X86_FORM_CRC32_R32_RM32,
    X86_FORM_CRC32_R64_RM64, X86_FORM_RDRAND_R16, X86_FORM_RDRAND_R32, X86_FORM_RDRAND_R64, X86_FORM_RDSEED_R16, X86_FORM_RDSEED_R32, X86_FORM_RDSEED_R64,
    X86_FORM_RDPID_R64, X86_FORM_RDFSBASE_R32, X86_FORM_RDFSBASE_R64, X86_FORM_RDGSBASE_R32, X86_FORM_RDGSBASE_R64, X86_FORM_WRFSBASE_R32,
    X86_FORM_WRFSBASE_R64, X86_FORM_WRGSBASE_R32, X86_FORM_WRGSBASE_R64, X86_FORM_MOVNTI_M32_R32, X86_FORM_MOVNTI_M64_R64, X86_FORM_MOVDIRI_M32_R32,
    X86_FORM_MOVDIRI_M64_R64, X86_FORM_MOVDIR64B_R64_M512, X86_FORM_CLWB_M8, X86_FORM_CLFLUSHOPT_M8, X86_FORM_PREFETCHIT0_M8, X86_FORM_PREFETCHIT1_M8,
    X86_FORM_FXSAVE_M, X86_FORM_FXSAVE64_M, X86_FORM_RDSSPD_R32, X86_FORM_RDSSPQ_R64, X86_FORM_INCSSPD_R32, X86_FORM_INCSSPQ_R64, X86_FORM_WRSSD_M32_R32,
    X86_FORM_WRSSQ_M64_R64, X86_FORM_WRUSSD_M32_R32, X86_FORM_WRUSSQ_M64_R64, X86_FORM_RSTORSSP_M64, X86_FORM_CLRSSBSY_M64, X86_FORM_SAVEPREVSSP,
    X86_FORM_SETSSBSY, X86_FORM_SHA1MSG1_X_XM128, X86_FORM_SHA1MSG2_X_XM128, X86_FORM_SHA1NEXTE_X_XM128, X86_FORM_SHA1RNDS4_X_XM128_IMM8, X86_FORM_SHA256MSG1_X_XM128,
    X86_FORM_SHA256MSG2_X_XM128, X86_FORM_EXTRQ_X_X, X86_FORM_INSERTQ_X_X, X86_FORM_EXTRQ_X_IMM8_IMM8, X86_FORM_INSERTQ_X_X_IMM8_IMM8,
    X86_FORM_MOVNTSD_M64_X, X86_FORM_MOVNTSS_M32_X, X86_FORM_EMMS, X86_FORM_WBINVD,
    X86_FORM_WBNOINVD, X86_FORM_INVPCID_R64_M128, X86_FORM_AADD_M32_R32, X86_FORM_AADD_M64_R64, X86_FORM_AAND_M32_R32, X86_FORM_AAND_M64_R64,
    X86_FORM_AOR_M32_R32, X86_FORM_AOR_M64_R64, X86_FORM_AXOR_M32_R32, X86_FORM_AXOR_M64_R64, X86_FORM_CLDEMOTE_M8, X86_FORM_SERIALIZE, X86_FORM_CLUI,
    X86_FORM_STUI, X86_FORM_TESTUI, X86_FORM_SENDUIPI_R64, X86_FORM_PTWRITE_RM32, X86_FORM_PTWRITE_RM64, X86_FORM_UMONITOR_R64, X86_FORM_MOVRS_R8_M8,
    X86_FORM_MOVRS_R16_M16, X86_FORM_MOVRS_R32_M32, X86_FORM_MOVRS_R64_M64, X86_FORM_MOVZX_R32_RM16, X86_FORM_PREFETCHRST2_M8, X86_FORM_XEND,
    X86_FORM_XTEST, X86_FORM_XSUSLDTRK, X86_FORM_XRESLDTRK, X86_FORM_ENQCMD_R64_M512, X86_FORM_ENQCMDS_R64_M512, X86_FORM_URDMSR_R64_R64,
    X86_FORM_UWRMSR_R64_R64,
};

// Whether a general-purpose legacy form's effects (x86_semantics.c's) may be a row's (#1059: an inline assembly
// statement placed in its caller, c_check_program_asm.c's check_asm_row), beside the rule every form keeps (a covered
// form whose syntax names its operands, without implicit registers or a branch): control goes on (no jump through a
// register, call, return or trap), no flag changes but the status ones (cld and std write the direction flag, which the
// convention keeps clear at every call and Tier 0's code assumes clear), and it touches neither the x87's state (its
// stack, which Tier 0 keeps empty between entries, and its control word), nor vector registers no field names (Key
// Locker's), nor an operand no role names (RARE), nor an opmask register.
static bool tier0_operation_general_effects(const X86Effects* effects)
{
    const uint32_t control = (uint32_t)effects->kinds >> 4;
    const uint32_t kept = BUSTER_X86_EFFECT_X87 | BUSTER_X86_EFFECT_X87_CONTROL | BUSTER_X86_EFFECT_IMPLICIT_VECTORS | BUSTER_X86_EFFECT_RARE | BUSTER_X86_EFFECT_OPMASKS;
    return control == BUSTER_X86_CONTROL_NONE && ((effects->flags_written | effects->flags_undefined) & BUSTER_X86_FLAG_DF) == 0 && (effects->properties & kept) == 0;
}

// Whether a form may be a row's (tier0_operation_valid): a VEX or EVEX one, without a segment override (below
// X86_FORM_COUNT: without BUSTER_X86_FORM_FS or BUSTER_X86_FORM_GS, the only ones 64-bit mode has; a 64-bit-mode
// record's decorations have none), a symbol or a branch, whose syntax names its operands (or that has none:
// TILERELEASE, and VZEROUPPER and VZEROALL, which the effects keep out), that has a vector or an opmask operand when it
// is EVEX (APX's forms of general registers alone are a target's that Tier 0 doesn't take), and whose effects
// (x86_semantics.c's, #760) touch nothing its syntax doesn't name: a covered form without implicit registers (mulx's
// rdx) or vzeroupper's every vector register. A form the tables don't cover has the conservative record, whose
// registers are all implicit: vzeroall, vmaskmovdqu (rdi's memory) and the string compares (rax, rcx, rdx and xmm0)
// among them. Or one of tier0_operation_legacy_forms. Or a general-purpose legacy form (#1059, inline assembly placed in
// its caller: tier0_operation_general_effects) of the same rule. Requires x86_semantics_initialize, as tier0_compile does.
static bool tier0_operation_form_valid(uint32_t form)
{
    bool valid = form < X86_FORM_COUNT;
    if (valid)
    {
        const X86Effects* effects = x86_effects(form);
        const X86FormDescription* description = x86_form_description(form);
        const uint8_t syntax = description->syntax;
        const bool explicit = syntax == X86_SYNTAX_RM || syntax == X86_SYNTAX_RM_REG || syntax == X86_SYNTAX_REG_RM || syntax == X86_SYNTAX_RM_IMM ||
                              syntax == X86_SYNTAX_REG_RM_IMM || syntax == X86_SYNTAX_RM_REG_IMM || syntax == X86_SYNTAX_REG_VVVV_RM ||
                              syntax == X86_SYNTAX_REG_VVVV_RM_IMM || syntax == X86_SYNTAX_REG_RM_VVVV || syntax == X86_SYNTAX_VVVV_RM ||
                              syntax == X86_SYNTAX_VVVV_RM_IMM || syntax == X86_SYNTAX_RM_REG_VVVV || syntax == X86_SYNTAX_RM_VVVV_REG ||
                              syntax == X86_SYNTAX_REG || syntax == X86_SYNTAX_NONE || tier0_form_is4(description);
        const bool vex = description->family == BUSTER_X86_FAMILY_VEX;
        const bool evex = description->family == BUSTER_X86_FAMILY_EVEX && x86_form_has_vector_operand(description) &&
                          (description->evex & (BUSTER_X86_EVEX_ND | BUSTER_X86_EVEX_NF)) == 0;
        const bool named = effects->operation != X86_OPERATION_NONE && effects->implicit_reads == 0 && effects->implicit_writes == 0 &&
                           (effects->properties & BUSTER_X86_EFFECT_ZERO_UPPER) == 0;
        bool legacy = false;
        for (uint32_t k = 0; !legacy && description->family == BUSTER_X86_FAMILY_LEGACY && k < BUSTER_ARRAY_LENGTH(tier0_operation_legacy_forms); k += 1)
        {
            legacy = form == tier0_operation_legacy_forms[k];
        }
        const bool sse = description->family == BUSTER_X86_FAMILY_LEGACY && x86_form_has_vector_operand(description);
        const bool general = description->family == BUSTER_X86_FAMILY_LEGACY && !sse && (explicit || syntax == X86_SYNTAX_RM_ONE) && named &&
                             description->relative_bytes == 0 && tier0_operation_general_effects(effects);
        valid = legacy || general || (explicit && (vex || evex || sse) && named && description->relative_bytes == 0);
    }
    return valid;
}

// Whether a form's operand is no pair or block of registers, but an opmask pair (VP2INTERSECT's k and k + 1), which writes
// two of the opmask registers no value keeps between entries.
static bool tier0_operation_single(uint16_t operand)
{
    return (operand & (BUSTER_X86_OPERAND_PAIR | BUSTER_X86_OPERAND_BLOCK)) == 0 || operand == BUSTER_X86_OPERAND_KP;
}

// Whether a role may be in a field of register class `class` of `operation`'s records: in a vector register's, VECTOR(j)
// for any j below 16, FLOATING(j) for a floating operand j and FLOATING_RESULT for a floating result, those two in an XMM
// field; in a general register's (8, 16, 32 or 64 bits: a memory operand's base or index too), INTEGER(j) for an integer
// operand j no narrower than the field, INTEGER_RESULT for an integer result in a field of 32 or 64 bits and SCRATCH(k);
// in an opmask register's, k0 to k7. An integer's register holds its class's bytes, the rest unspecified, so a field reads
// it only where it is no wider: a base or an index (GPR64) a 64-bit integer's, a 32-bit field a 32- or 64-bit one's, and a
// front end extends a narrower operand first (CONVERT). A result's field is written whole: a 32-bit one zero-extends
// into the register, where an 8- or 16-bit one (the legacy forms', tier0_operation_legacy_forms) would leave the rest.
static bool tier0_operation_role_valid(const Tier0Operation* operation, uint8_t role, uint32_t class)
{
    const uint32_t j = role & 7;
    const bool operand = j < operation->operand_count;
    bool valid = false;
    if (tier0_vector_register_class(class))
    {
        const bool xmm = class == BUSTER_X86_CLASS_XMM;
        valid = (role >= BUSTER_TIER0_ROLE_VECTOR(0) && role < BUSTER_TIER0_ROLE_VECTOR(BUSTER_TIER0_OPERATION_VECTORS)) ||
                (xmm && role >= BUSTER_TIER0_ROLE_FLOATING(0) && role < BUSTER_TIER0_ROLE_FLOATING(BUSTER_TIER0_OPERATION_OPERANDS) && operand &&
                 tier0_class_floating(operation->operand_classes[j])) ||
                (xmm && role == BUSTER_TIER0_ROLE_FLOATING_RESULT && tier0_class_floating(operation->result_class));
    }
    else if (tier0_general_register_class(class))
    {
        const uint32_t bytes = class == BUSTER_X86_CLASS_GPR64 ? 8 : class == BUSTER_X86_CLASS_GPR32 ? 4 : class == BUSTER_X86_CLASS_GPR16 ? 2 : 1;
        valid = (role >= BUSTER_TIER0_ROLE_INTEGER(0) && role < BUSTER_TIER0_ROLE_INTEGER(BUSTER_TIER0_OPERATION_OPERANDS) && operand &&
                 tier0_class_integer(operation->operand_classes[j]) && tier0_class_bytes(operation->operand_classes[j]) >= bytes) ||
                (role == BUSTER_TIER0_ROLE_INTEGER_RESULT && tier0_class_integer(operation->result_class) && bytes >= 4) ||
                (role >= BUSTER_TIER0_ROLE_SCRATCH(0) && role < BUSTER_TIER0_ROLE_SCRATCH(BUSTER_TIER0_SCRATCH));
    }
    else if (class == BUSTER_X86_CLASS_OPMASK)
    {
        // A number, k0 to k7; or MASK(j) for a mask operand j, MASK_RESULT for a mask result and MASK_SCRATCH(k) (#179).
        valid = role < 8 ||
                (role >= BUSTER_TIER0_ROLE_MASK(0) && role < BUSTER_TIER0_ROLE_MASK(BUSTER_TIER0_OPERATION_OPERANDS) && operand &&
                 tier0_class_mask(operation->operand_classes[j])) ||
                (role == BUSTER_TIER0_ROLE_MASK_RESULT && tier0_class_mask(operation->result_class)) ||
                (role >= BUSTER_TIER0_ROLE_MASK_SCRATCH(0) && role < BUSTER_TIER0_ROLE_MASK_SCRATCH(BUSTER_TIER0_SCRATCH));
    }
    return valid;
}

// Whether a record's opmask decoration is a number, k0 to k7, or a role a row may have there (#179): MASK(j) of a mask
// operand j, or MASK_SCRATCH(k), by bits 3 and 4 (BUSTER_TIER0_DECORATION_ROLE: one of them, or neither for a number),
// which no segment override has in 64-bit mode. Its other bits are x86_validate's once the role is placed: bit 5, which
// the 16- and 32-bit modes' FS and GS overrides set, is rounding's in 64-bit mode, of an _ER form alone.
static bool tier0_operation_decoration_valid(const Tier0Operation* operation, uint32_t decorations)
{
    const uint32_t index = decorations & BUSTER_X86_DECORATION_MASK;
    const uint32_t role = decorations & BUSTER_TIER0_DECORATION_ROLE;
    return role == 0 || (role == BUSTER_TIER0_DECORATION_MASK(0) && index < operation->operand_count && tier0_class_mask(operation->operand_classes[index])) ||
           (role == BUSTER_TIER0_DECORATION_MASK_SCRATCH(0) && index < BUSTER_TIER0_SCRATCH);
}

// Whether a machine operation's row is one Tier 0 places and emits as Tier0Operation has it: its counts within their
// bounds; its operands integers, floating values and VECTORs of 4, 8, 16, 32 or 64 bytes; its result VOID or one of
// those; and each record of a form tier0_operation_form_valid takes, with its fields' roles as
// tier0_operation_role_valid has them, no pair or block of registers but an opmask pair (tier0_operation_single), a
// memory operand's address from a base and an optional index (no RIP-relative or absolute one), and then, with its
// roles placed somewhere (VECTOR(j) as register j), a record x86_validate takes.
static bool tier0_operation_valid(const Tier0Operation* operation)
{
    // A row past the fixed columns is refused before any of them is read: the mask analysis and the sample placement
    // below index them by the row's counts.
    if (operation->record_count > BUSTER_TIER0_OPERATION_RECORDS || operation->operand_count > BUSTER_TIER0_OPERATION_OPERANDS)
    {
        return false;
    }
    bool valid = true;
    for (uint32_t j = 0; valid && j < operation->operand_count; j += 1)
    {
        const uint32_t class = operation->operand_classes[j];
        valid = tier0_class_integer(class) || tier0_class_floating(class) || (tier0_class_vector(class) && tier0_vector_value_bytes_valid(operation->operand_bytes[j])) ||
                (tier0_class_mask(class) && tier0_mask_bytes_valid(operation->operand_bytes[j]));
    }
    const uint32_t result = operation->result_class;
    valid = valid && (result == BUSTER_TYPED_CLASS_VOID || tier0_class_integer(result) || tier0_class_floating(result) ||
                      (tier0_class_vector(result) && tier0_vector_value_bytes_valid(operation->result_bytes)) ||
                      (tier0_class_mask(result) && tier0_mask_bytes_valid(operation->result_bytes)));
    if (operation->asm_result != 0)
    {
        const uint32_t reg = operation->asm_result - 1u;
        valid = valid && reg < 32 && operation->record_count == 0 && operation->operand_count == 0 && operation->result_bytes == 0 &&
                (reg >= 16 ? tier0_class_floating(result) : tier0_class_integer(result)) &&
                (tier0_class_bytes(result) == 4 || tier0_class_bytes(result) == 8);
    }
    // A row with masks (#179) names k1 to k7 by role alone, and its mask operands (or its result) and its mask scratch
    // registers come to no more than the seven a row past the mask registers borrows.
    const Tier0Masks masks = tier0_operation_masks(operation);
    const uint32_t width = masks.operands > (masks.result ? 1u : 0u) ? masks.operands : (masks.result ? 1u : 0u);
    valid = valid && (masks.named == 0 || (masks.operands == 0 && !masks.result && !masks.roles)) && width + masks.scratch <= BUSTER_TIER0_MASK_DEPTHS;
    Tier0Placement sample;
    memset(&sample, 0, sizeof(sample));
    for (uint32_t j = 0; j < BUSTER_TIER0_OPERATION_OPERANDS; j += 1)
    {
        sample.operands[j] = tier0_class_floating(operation->operand_classes[j]) ? (uint8_t)j : X86_REGISTER_RSI;
        sample.masks[j] = 1;
    }
    for (uint32_t k = 0; k < BUSTER_TIER0_SCRATCH; k += 1)
    {
        sample.scratch[k] = X86_REGISTER_RDX;
        sample.mask_scratch[k] = (uint8_t)(2 + k);
    }
    sample.integer_result = X86_REGISTER_RAX;
    sample.mask_result = 1;
    for (uint32_t r = 0; valid && r < operation->record_count; r += 1)
    {
        X86Instruction record = operation->records[r];
        valid = (record.form & BUSTER_X86_FORM_FIXUP) == 0 && tier0_operation_form_valid(record.form);
        if (valid)
        {
            const X86FormDescription* description = x86_form_description(record.form);
            const bool memory = record.mode != BUSTER_X86_REGISTER_DIRECT;
            valid = tier0_operation_single(description->reg) && tier0_operation_single(description->vvvv) && tier0_operation_single(description->rm) &&
                    (!memory || (record.mode & BUSTER_X86_MODE_BASE) != 0) && (record.mode & BUSTER_X86_MODE_RIP) == 0;
            const Tier0Fields fields = tier0_operation_fields(&record);
            for (uint32_t k = 0; valid && k < fields.count; k += 1)
            {
                valid = tier0_operation_role_valid(operation, *fields.bytes[k], fields.classes[k]);
            }
            valid = valid && tier0_operation_decoration_valid(operation, record.decorations);
            const X86Instruction placed = tier0_operation_place(record, &sample);
            valid = valid && x86_validate(&placed, 1) == 1;
        }
    }
    return valid;
}

// Whether local `local` (below the count) is an object a mask's LOCAL, STORE_LOCAL and SET_LOCAL may name (#179): one of
// a mask's bytes (1, 2, 4 or 8), all of which they read or write, but an address-only one.
static bool tier0_mask_object(const Tier0Function* function, uint64_t local)
{
    return tier0_is_object(function, local) && tier0_mask_bytes_valid(function->local_sizes[local]) &&
           (function->local_flags[local] & BUSTER_TYPED_LOCAL_ADDRESS_ONLY) == 0;
}

// tier0_validate's rules for a mask's entry (#179: one of class MASK but an X86 entry), its operands and result in the
// validator's stack as their widths' (tier0_stack_mask): kinds, bytes and objects as Tier0Function has them, in a function
// with masks. A conversion from a mask is the CONVERT case's.
static void tier0_validate_mask(const Tier0Function* function, Tier0Validator* validator, uint64_t* hashes, uint8_t* seen, uint32_t i)
{
    const uint8_t kind = function->kinds[i];
    const uint64_t value = function->values[i];
    const uint32_t entry = tier0_stack_mask(value);
    if (!function->masks || function->vector_bytes != 0)
    {
        tier0_reject(validator, i, "a mask entry in a function without masks, or on a vector transport without AVX-512");
    }
    else if (kind == BUSTER_TYPED_CONVERT)
    {
        if (!tier0_class_integer(tier0_pop(validator, i)) || entry == 0)
        {
            tier0_reject(validator, i, "a CONVERT to a mask from a class that isn't an integer's, or of other bytes than 1, 2, 4 or 8");
        }
        tier0_push(validator, entry);
    }
    else if (kind == BUSTER_TYPED_LOAD)
    {
        if (tier0_pop(validator, i) != BUSTER_TYPED_CLASS_U64 || entry == 0)
        {
            tier0_reject(validator, i, "a mask's LOAD from something that isn't U64, or of other bytes than 1, 2, 4 or 8");
        }
        tier0_push(validator, entry);
    }
    else if (kind == BUSTER_TYPED_STORE || kind == BUSTER_TYPED_SET)
    {
        const uint32_t stored = tier0_pop(validator, i);
        const uint32_t address = tier0_pop(validator, i);
        if (address != BUSTER_TYPED_CLASS_U64 || entry == 0 || stored != entry)
        {
            tier0_reject(validator, i, "a mask's store's address, or a mask of other bytes than its own");
        }
        if (kind == BUSTER_TYPED_STORE)
        {
            tier0_push(validator, stored);
        }
    }
    else if (kind == BUSTER_TYPED_LOCAL || kind == BUSTER_TYPED_STORE_LOCAL || kind == BUSTER_TYPED_SET_LOCAL)
    {
        const bool object = value < function->local_count && tier0_mask_object(function, value);
        const uint32_t local = object ? tier0_stack_mask(function->local_sizes[value]) : 0;
        if (!object || (kind != BUSTER_TYPED_LOCAL && tier0_pop(validator, i) != local))
        {
            tier0_reject(validator, i, "a mask's local that isn't an object of its bytes (1, 2, 4 or 8)");
        }
        if (kind != BUSTER_TYPED_SET_LOCAL)
        {
            tier0_push(validator, local);
        }
    }
    else if (kind == BUSTER_TYPED_AND || kind == BUSTER_TYPED_OR || kind == BUSTER_TYPED_XOR || kind == BUSTER_TYPED_NOT)
    {
        const bool binary = kind != BUSTER_TYPED_NOT;
        const uint32_t last = tier0_pop(validator, i);
        const uint32_t first = binary ? tier0_pop(validator, i) : entry;
        if (entry == 0 || last != entry || first != entry)
        {
            tier0_reject(validator, i, "a mask's logic of masks of other bytes than its value's");
        }
        tier0_push(validator, entry);
    }
    else if (kind == BUSTER_TYPED_DUP)
    {
        if (validator->depth == 0 || !tier0_stack_is_mask(validator->stack[validator->depth - 1]))
        {
            tier0_reject(validator, i, "DUP of a mask it doesn't have");
        }
        else
        {
            tier0_push(validator, validator->stack[validator->depth - 1]);
        }
    }
    else if (kind == BUSTER_TYPED_DISCARD || kind == BUSTER_TYPED_JUMP_VALUE)
    {
        const uint32_t taken = tier0_pop(validator, i);
        if (!tier0_stack_is_mask(taken))
        {
            tier0_reject(validator, i, "DISCARD or JUMP_VALUE of a mask it doesn't have");
        }
        if (kind == BUSTER_TYPED_JUMP_VALUE)
        {
            tier0_push(validator, taken);
            tier0_arrive(validator, hashes, seen, (uint32_t)value, i);
            validator->depth -= 1;
            validator->reachable = false;
        }
    }
    else
    {
        tier0_reject(validator, i, "a mask entry of a kind masks don't take (no constant, call, return or compare has one)");
    }
}

// tier0_validate's rules for a vector's entry (an X86 entry, or one of class VECTOR), whose operands and result take
// their places in the validator's stack, a VECTOR one as its width's (BUSTER_TIER0_STACK_VECTOR): kinds, constants,
// objects and rows (which tier0_validate checks first, tier0_operation_valid) as Tier0Function has them.
static void tier0_validate_vector(const Tier0Function* function, Tier0Validator* validator, uint64_t* hashes, uint8_t* seen, uint32_t i)
{
    const uint8_t kind = function->kinds[i];
    const uint8_t class = function->classes[i];
    const uint64_t value = function->values[i];
    if (!function->vectors)
    {
        tier0_reject(validator, i, "a vector entry in a function without vectors");
    }
    else if (kind == BUSTER_TYPED_X86)
    {
        const Tier0Operation* operation = value < function->operation_count ? &function->operations[value] : 0;
        if (operation == 0 || operation->result_class != class)
        {
            tier0_reject(validator, i, "an X86 entry past the operations, or of another class than its row's result");
        }
        if (operation != NULL && operation->asm_result != 0 && !tier0_asm_projection_valid(function, i))
        {
            tier0_reject(validator, i, "an asm result projection outside its body's complete result group");
        }
        if (operation != 0 && !function->masks && (tier0_operation_masks(operation).operands != 0 || tier0_class_mask(operation->result_class)))
        {
            tier0_reject(validator, i, "an X86 entry of a row with masks in a function without masks");
        }
        for (uint32_t j = operation != 0 ? operation->operand_count : 0; j > 0 && validator->check.error == TIER0_OK; j -= 1)
        {
            const uint32_t expected = tier0_stack_operand(operation->operand_classes[j - 1], operation->operand_bytes[j - 1]);
            if (tier0_pop(validator, i) != expected)
            {
                tier0_reject(validator, i, "an X86 entry's operand of another class or width than its row's");
            }
        }
        if (operation != 0 && class != BUSTER_TYPED_CLASS_VOID)
        {
            tier0_push(validator, tier0_stack_operand(class, operation->result_bytes));
        }
    }
    else if (tier0_class_mask(class))
    {
        tier0_validate_mask(function, validator, hashes, seen, i);
    }
    else if (kind == BUSTER_TYPED_CONST)
    {
        if (value >= function->vector_constant_count)
        {
            tier0_reject(validator, i, "a vector constant past vector_constants");
        }
        else
        {
            tier0_push(validator, BUSTER_TIER0_STACK_VECTOR(function->vector_constant_bytes[value]));
        }
    }
    else if (kind == BUSTER_TYPED_DUP)
    {
        if (validator->depth == 0 || !tier0_stack_is_vector(validator->stack[validator->depth - 1]))
        {
            tier0_reject(validator, i, "DUP of a vector it doesn't have");
        }
        else
        {
            tier0_push(validator, validator->stack[validator->depth - 1]);
        }
    }
    else if (kind == BUSTER_TYPED_LOAD)
    {
        if (tier0_pop(validator, i) != BUSTER_TYPED_CLASS_U64 || !tier0_vector_value_bytes_valid(value))
        {
            tier0_reject(validator, i, "a vector's LOAD from something that isn't U64, or of 4, 8, 16, 32 or 64 bytes");
        }
        tier0_push(validator, BUSTER_TIER0_STACK_VECTOR(tier0_vector_value_bytes_valid(value) ? value : 16));
    }
    else if (kind == BUSTER_TYPED_STORE || kind == BUSTER_TYPED_SET)
    {
        const uint32_t stored = tier0_pop(validator, i);
        const uint32_t address = tier0_pop(validator, i);
        if (address != BUSTER_TYPED_CLASS_U64 || !tier0_vector_value_bytes_valid(value) || stored != BUSTER_TIER0_STACK_VECTOR(value))
        {
            tier0_reject(validator, i, "a vector's store's address, or a value of other bytes than its own");
        }
        if (kind == BUSTER_TYPED_STORE)
        {
            tier0_push(validator, stored);
        }
    }
    else if (kind == BUSTER_TYPED_LOCAL || kind == BUSTER_TYPED_STORE_LOCAL || kind == BUSTER_TYPED_SET_LOCAL)
    {
        const bool object = value < function->local_count && tier0_vector_object(function, value);
        const uint32_t entry = object ? BUSTER_TIER0_STACK_VECTOR(function->local_sizes[value]) : 0;
        if (!object || (kind != BUSTER_TYPED_LOCAL && tier0_pop(validator, i) != entry))
        {
            tier0_reject(validator, i, "a vector's local that isn't an object of its bytes (4, 8, 16, 32 or 64)");
        }
        if (kind != BUSTER_TYPED_SET_LOCAL)
        {
            tier0_push(validator, entry);
        }
    }
    else if (kind == BUSTER_TYPED_DISCARD || kind == BUSTER_TYPED_JUMP_VALUE)
    {
        const uint32_t taken = tier0_pop(validator, i);
        if (!tier0_stack_is_vector(taken))
        {
            tier0_reject(validator, i, "DISCARD or JUMP_VALUE of a vector it doesn't have");
        }
        if (kind == BUSTER_TYPED_JUMP_VALUE)
        {
            tier0_push(validator, taken);
            tier0_arrive(validator, hashes, seen, (uint32_t)value, i);
            validator->depth -= 1;
            validator->reachable = false;
        }
    }
    else
    {
        tier0_reject(validator, i, "a vector entry of a kind vectors don't take (their operations are X86 entries, their calls an aggregate's)");
    }
}

// tier0_validate_scalar's checks of the tables beside the stream, which the vector path (tier0_validate_accepts) shares:
// the locals and the objects, the vectors' constants and the operations' rows, long double's constants and result, the
// objects' bytes, the parameters' locations and the calls' arguments. Each refusal is at node 0.
static void tier0_validate_tables(const Tier0Function* function, Tier0Validator* validator)
{
    if (function->vector_bytes != 0 && function->vector_bytes != 16 && function->vector_bytes != 32 && function->vector_bytes != BUSTER_TIER0_VECTOR_WIDE)
    {
        tier0_reject(validator, 0, "vector transport other than EVEX, SSE2 or AVX");
    }
    else if (function->vector_bytes == BUSTER_TIER0_VECTOR_WIDE && (tier0_vector_widths(function) & (16 | 32)) != 0)
    {
        tier0_reject(validator, 0, "a vector of 16 or 32 bytes on the EVEX path of a target without AVX512VL");
    }
    if (function->masks && (!function->vectors || function->vector_bytes != 0))
    {
        tier0_reject(validator, 0, "masks in a function without vectors, or on a vector transport without AVX-512");
    }
    if (function->local_sizes != 0 && function->local_alignments == 0)
    {
        tier0_reject(validator, 0, "the objects' sizes without their alignments");
    }
    uint64_t object_bytes = 0;
    for (uint32_t l = 0; l < function->local_count && validator->check.error == TIER0_OK; l += 1)
    {
        if (tier0_is_object(function, l))
        {
            if (function->local_classes[l] != BUSTER_TYPED_CLASS_VOID || (function->local_flags[l] & BUSTER_TYPED_LOCAL_ADDRESS_TAKEN) == 0 ||
                function->local_alignments[l] > BUSTER_TIER0_MAX_OBJECT_ALIGNMENT_LOG2)
            {
                tier0_reject(validator, 0, "an object that isn't an address-taken local of class VOID, or aligned past 2^30");
            }
            // Its size rounded up to 16 and, aligned past 16, the most its place may move by for its alignment.
            const uint64_t alignment = UINT64_C(1) << (function->local_alignments[l] & 63);
            object_bytes += (((uint64_t)function->local_sizes[l] + 15) & ~15ull) + (alignment > 16 ? alignment - 16 : 0);
        }
        else if (function->local_classes[l] == BUSTER_TYPED_CLASS_VOID || function->local_classes[l] >= BUSTER_TYPED_CLASSES)
        {
            tier0_reject(validator, 0, "a local without a class");
        }
        else if (tier0_class_memory(function->local_classes[l]))
        {
            tier0_reject(validator, 0, "a long double or 128-bit integer local that isn't an object");
        }
        else if (tier0_class_vector(function->local_classes[l]) || tier0_class_mask(function->local_classes[l]))
        {
            tier0_reject(validator, 0, "a vector or mask local that isn't an object");
        }
    }
    // The vectors' constants, 4, 8, 16, 32 or 64 bytes each, and the machine operations' rows (tier0_operation_valid).
    if ((function->vector_constant_count != 0 && (function->vector_constants == 0 || function->vector_constant_bytes == 0)) ||
        (function->operation_count != 0 && function->operations == 0))
    {
        tier0_reject(validator, 0, "the vectors' constants' or the operations' count without their columns");
    }
    for (uint32_t k = 0; k < function->vector_constant_count && validator->check.error == TIER0_OK; k += 1)
    {
        if (!tier0_vector_value_bytes_valid(function->vector_constant_bytes[k]))
        {
            tier0_reject(validator, 0, "a vector constant of other than 4, 8, 16, 32 or 64 bytes");
        }
    }
    for (uint32_t k = 0; k < function->operation_count && validator->check.error == TIER0_OK; k += 1)
    {
        if (!tier0_operation_valid(&function->operations[k]))
        {
            tier0_reject(validator, 0, "an operation's row Tier 0 doesn't place: its counts, classes, forms, roles or memory operands");
        }
        else if (!tier0_vector_evex(function))
        {
            const Tier0Operation* operation = &function->operations[k];
            bool fits = !tier0_class_vector(operation->result_class) || operation->result_bytes <= function->vector_bytes;
            for (uint32_t j = 0; j < operation->operand_count; j += 1)
            {
                fits = fits && (!tier0_class_vector(operation->operand_classes[j]) || operation->operand_bytes[j] <= function->vector_bytes);
            }
            if (!fits)
            {
                tier0_reject(validator, 0, "an operation's vector wider than the target's registers");
            }
        }
    }
    if (function->x87_constant_count != 0 && function->x87_constants == 0)
    {
        tier0_reject(validator, 0, "long double's constants' count without the constants");
    }
    // A long double result in st0, which the epilogue loads from slot 0; a complex one (st0 and st1) isn't Tier 0's.
    if (function->result_size == 0 && tier0_x87_parts(function->result) != 0 && (tier0_x87_parts(function->result) != 1 || !tier0_x87_result_valid(function->result, 0)))
    {
        tier0_reject(validator, 0, "a function's x87 result that isn't one long double in st0");
    }
    // Long double's values have their slots only in a function that says it has them (Tier0Function.x87): its result,
    // from slot 0, and below each entry of class F80.
    if (tier0_x87_returns(function) && !function->x87)
    {
        tier0_reject(validator, 0, "a long double result in a function without x87");
    }
    if (object_bytes > BUSTER_TIER0_MAX_OBJECT_BYTES)
    {
        tier0_reject(validator, 0, "objects past BUSTER_TIER0_MAX_OBJECT_BYTES");
    }
    for (uint32_t p = 0; p < function->parameter_count; p += 1)
    {
        // A value in a register of its kind (an object's location, and the registers, tier0_parameters_valid checks).
        const AbiLocation location = function->parameters[p];
        const bool floating = tier0_class_floating(function->local_classes[p]);
        const bool vector = (location.registers[0] & BUSTER_ABI_REGISTER_VECTOR) != 0;
        if (!tier0_is_object(function, p) && location.kind != BUSTER_ABI_LOCATION_STACK && (location.kind != BUSTER_ABI_LOCATION_REGISTERS || floating != vector))
        {
            tier0_reject(validator, 0, "a parameter's location doesn't fit its class");
        }
    }
    for (uint32_t c = 0; c < function->call_count; c += 1)
    {
        if ((uint64_t)function->call_first[c] + function->call_argument_counts[c] > function->argument_count ||
            function->call_argument_counts[c] > BUSTER_TIER0_MAX_CALL_ARGUMENTS)
        {
            tier0_reject(validator, 0, "a call's arguments past the argument columns");
        }
        for (uint32_t a = 0; a < function->call_argument_counts[c] && validator->check.error == TIER0_OK; a += 1)
        {
            // A value in a register of its kind; an aggregate's address U64 (its location tier0_aggregates_valid checks).
            const uint32_t argument = function->call_first[c] + a;
            const uint32_t class = function->argument_classes[argument];
            const AbiLocation location = function->argument_locations[argument];
            const bool aggregate = function->argument_sizes != 0 && function->argument_sizes[argument] != 0;
            const bool vector = (location.registers[0] & BUSTER_ABI_REGISTER_VECTOR) != 0;
            // A long double on the stack alone, in 16 bytes at a multiple of 16 inside its call's area.
            const bool x87 = tier0_class_x87(class) &&
                             (aggregate || location.kind != BUSTER_ABI_LOCATION_STACK || location.stack_offset % 16 != 0 ||
                              (uint64_t)location.stack_offset + 16 > function->calls[c].stack_bytes);
            if (x87 || (aggregate ? class != BUSTER_TYPED_CLASS_U64 : location.kind == BUSTER_ABI_LOCATION_REGISTERS && tier0_class_floating(class) != vector))
            {
                tier0_reject(validator, 0, "a call's argument whose class doesn't fit its location, or an aggregate's that isn't U64");
            }
            // A 128-bit integer argument is an object's address, as a struct of two INTEGER eightbytes is, and so is a
            // vector's, whose bytes one vector register holds whole. A class past the classes is none: a vector's
            // stack byte (BUSTER_TIER0_STACK_VECTOR) would match one at the CALL, which compares its arguments' bytes
            // with these (#556's review).
            if (tier0_class_int128(class) || tier0_class_vector(class))
            {
                tier0_reject(validator, 0, "a call's 128-bit integer or vector argument as a value, which an object passes");
            }
            if (class == BUSTER_TYPED_CLASS_VOID || class >= BUSTER_TYPED_CLASSES)
            {
                tier0_reject(validator, 0, "a call's argument without a class");
            }
        }
    }
}

// The scalar validator's return class before the function's first RETURN: no class's (#3817 gave it its own name;
// it was Tier 0's BUSTER_TIER0_ANY_DEPTH, the same value).
#define BUSTER_TIER0_NO_RETURN_CLASS 0xff

// The stream's rules an entry at a time: the twin and oracle of the vector path (tier0_validate_accepts), which gives
// tier0_validate's verdict and rule wherever the vector path doesn't take a stream. Out of line: it runs for --scalar and
// for the streams the vector path leaves to it, not for every function the lowering validates.
// tier0_validate_scalar's body, for a function without segment overrides.
static __attribute__((noinline)) Tier0Check tier0_validate_scalar_entries(const Tier0Function* function)
{
    Tier0Validator validator;
    memset(&validator, 0, sizeof(validator));
    validator.reachable = true;
    const uint32_t count = function->count;
    Scratch scratch = scratch_begin(0);
    validator.stack = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint8_t, (uint64_t)count + 1);
    uint64_t* hashes = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint64_t, (uint64_t)count + 1);
    uint8_t* seen = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint8_t, (uint64_t)count + 1);
    uint64_t* labels = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint64_t, (uint64_t)count / 64 + 2);
    validator.saved_depths = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint32_t, (uint64_t)count + 1);
    validator.saved_offsets = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint64_t, (uint64_t)count + 1);
    validator.saved = scratch.arena;
    if (validator.stack == 0 || hashes == 0 || seen == 0 || labels == 0 || validator.saved_depths == 0 || validator.saved_offsets == 0)
    {
        tier0_reject_memory(&validator, 0);
    }
    else if (count > BUSTER_TIER0_MAX_ENTRIES || function->local_count > BUSTER_TIER0_MAX_LOCALS || function->parameter_count > function->local_count)
    {
        tier0_reject(&validator, 0, "more entries or locals than Tier 0 takes, or more parameters than locals");
    }
    else if (!tier0_frame_input_valid(function) || !tier0_calls_valid(function) || !tier0_parameters_valid(function))
    {
        tier0_reject(&validator, 0, "invalid incoming variadic metadata, address-only local role, call or parameter location, aggregate metadata or preserved registers");
    }
    else
    {
        memset(seen, 0, (uint64_t)count + 1);
        memset(labels, 0, ((uint64_t)count / 64 + 2) * sizeof(uint64_t));
        for (uint32_t i = 0; i < count; i += 1)
        {
            const uint8_t kind = function->kinds[i];
            if (kind >= BUSTER_TYPED_BRANCH_FALSE && kind <= BUSTER_TYPED_JUMP_VALUE)
            {
                if (function->values[i] > count)
                {
                    tier0_reject(&validator, i, "a target past the function's end");
                }
                else
                {
                    labels[function->values[i] >> 6] |= 1ull << (function->values[i] & 63);
                }
            }
        }
        if (function->label_count != 0 && function->label_entries == 0)
        {
            tier0_reject(&validator, 0, "the labels' count without their entries");
        }
        if (!tier0_jump_tables_valid(function))
        {
            tier0_reject(&validator, 0, "jump tables whose jumps, direct addresses or labels aren't in their tables' order");
        }
        for (uint32_t k = 0; k < function->label_count && function->label_entries != 0 && validator.check.error == TIER0_OK; k += 1)
        {
            const uint32_t target = function->label_entries[k];
            if (target > count)
            {
                tier0_reject(&validator, 0, "a label past the function's end");
            }
            else
            {
                // A JUMP_INDIRECT may arrive at any label, with nothing on the stacks: as if before the first entry.
                labels[target >> 6] |= 1ull << (target & 63);
                tier0_arrive(&validator, hashes, seen, target, 0);
            }
        }
        tier0_validate_tables(function, &validator);
        uint32_t return_class = BUSTER_TIER0_NO_RETURN_CLASS;
        // A function returning an aggregate leaves rax an address at every RETURN: in registers, its bytes', which the
        // epilogue loads the result from; through a hidden pointer, the pointer, which the caller may read the result
        // through. Only a RETURN of U64 leaves it there.
        const bool aggregate_result = function->result_size != 0 || function->result.kind == BUSTER_ABI_RESULT_MEMORY;
        for (uint32_t i = 0; i < count && validator.check.error == TIER0_OK; i += 1)
        {
            const uint8_t kind = function->kinds[i];
            const uint8_t class = function->classes[i];
            const uint64_t value = function->values[i];
            if (tier0_label(labels, i))
            {
                if (validator.reachable)
                {
                    tier0_arrive(&validator, hashes, seen, i, i);
                }
                else if (seen[i] != 0)
                {
                    // Only jumps reach it: the stack they recorded.
                    validator.depth = validator.saved_depths[i];
                    memcpy(validator.stack, validator.saved->base + validator.saved_offsets[i], validator.depth);
                    validator.reachable = true;
                }
            }
            if (!validator.reachable)
            {
                // Code no path reaches (after a jump or a return, before a target): at statement level.
                validator.depth = 0;
                validator.reachable = true;
            }
            // An unknown kind or class, the vectors' (X86 and VECTOR, the last class) and FENCE, past X86, take one
            // test, so that the other entries run no test of their own for vectors: the lowering validates every function
            // it lowers, and a second test per entry cost sqlite3.c's -c 1.5 million instructions (#556's review). A vector's entry
            // checks its last operand as the others do below (tier0_last_mismatch), then the vectors' rules; none of the
            // memory classes' checks applies to it.
            if (kind == BUSTER_TYPED_NONE || kind >= BUSTER_TYPED_X86 || class >= BUSTER_TYPED_CLASS_VECTOR)
            {
                if (kind == BUSTER_TYPED_NONE || kind >= BUSTER_TYPED_KINDS || class >= BUSTER_TYPED_CLASSES)
                {
                    tier0_reject(&validator, i, "an unknown kind or class");
                    break;
                }
                if (tier0_last_mismatch(function, &validator, i))
                {
                    tier0_reject(&validator, i, "a last operand of another class than the entry before it, which both paths read for it");
                    break;
                }
                if (kind == BUSTER_TYPED_FENCE)
                {
                    // A fence takes and leaves the stacks as they are, anywhere a value may be on them.
                    if (class != BUSTER_TYPED_CLASS_VOID || !tier0_fence_valid(value))
                    {
                        tier0_reject(&validator, i, "a fence of a class, or of an order or a scope that isn't one");
                    }
                    continue;
                }
                if (kind == BUSTER_TYPED_ATOMIC_CAS)
                {
                    // An atomic compare-exchange takes its expected and its desired values of its class, its address from its
                    // local, and leaves the old value.
                    const uint32_t desired = tier0_pop(&validator, i);
                    const uint32_t expected = tier0_pop(&validator, i);
                    if (!tier0_atomic_cas_valid(function, class, value) || desired != class || expected != class)
                    {
                        tier0_reject(&validator, i, "an atomic compare-exchange's values, class, order or address's local");
                    }
                    tier0_push(&validator, class);
                    continue;
                }
                if (kind == BUSTER_TYPED_ATOMIC_RMW)
                {
                    // An atomic read/modify/write takes its operand of its class and an address, and leaves the old value.
                    const uint32_t operand = tier0_pop(&validator, i);
                    const uint32_t address = tier0_pop(&validator, i);
                    if (!tier0_atomic_rmw_valid(class, value) || operand != class || address != BUSTER_TYPED_CLASS_U64)
                    {
                        tier0_reject(&validator, i, "an atomic read/modify/write's address, operand, class, operation or order");
                    }
                    tier0_push(&validator, class);
                    continue;
                }
                tier0_validate_vector(function, &validator, hashes, seen, i);
                continue;
            }
            if (tier0_class_x87(class) && !function->x87)
            {
                tier0_reject(&validator, i, "a long double entry in a function without x87");
                break;
            }
            if (tier0_class_int128(class) && !function->int128)
            {
                tier0_reject(&validator, i, "a 128-bit integer entry in a function without int128");
                break;
            }
            if (tier0_global_kind(kind) && function->symbol_access != 0 && (value >= function->symbol_count || function->symbol_access[value] >= BUSTER_TIER0_ACCESSES))
            {
                tier0_reject(&validator, i, "a symbol past the access column, or an access that doesn't exist");
                break;
            }
            if (tier0_last_mismatch(function, &validator, i))
            {
                tier0_reject(&validator, i, "a last operand of another class than the entry before it, which both paths read for it");
                break;
            }
            const uint32_t operand = i > 0 ? function->classes[i - 1] : BUSTER_TYPED_CLASS_VOID;
            switch (kind)
            {
            case BUSTER_TYPED_CONST:
            case BUSTER_TYPED_GLOBAL:
                if (class == BUSTER_TYPED_CLASS_VOID || (kind == BUSTER_TYPED_GLOBAL && (value == 0 || value > UINT32_MAX)))
                {
                    tier0_reject(&validator, i, "a leaf without a class, or a global without a symbol");
                }
                if (tier0_class_x87(class) && (kind == BUSTER_TYPED_GLOBAL || value >= function->x87_constant_count))
                {
                    tier0_reject(&validator, i, "a long double global read as a value (its address's LOAD reads it), or a constant past x87_constants");
                }
                if (tier0_class_int128(class) && kind == BUSTER_TYPED_GLOBAL)
                {
                    tier0_reject(&validator, i, "a 128-bit integer global read as a value (its address's LOAD reads it)");
                }
                tier0_push(&validator, class);
                break;
            case BUSTER_TYPED_LOCAL:
            case BUSTER_TYPED_LOCAL_ADDRESS:
                if (value >= function->local_count ||
                    (kind == BUSTER_TYPED_LOCAL && !tier0_value_object(function, value, class) &&
                     (function->local_classes[value] != class || tier0_is_object(function, value) ||
                      (function->local_flags[value] & BUSTER_TYPED_LOCAL_ADDRESS_ONLY) != 0)) ||
                    (kind == BUSTER_TYPED_LOCAL_ADDRESS && (class != BUSTER_TYPED_CLASS_U64 || (function->local_flags[value] & BUSTER_TYPED_LOCAL_ADDRESS_TAKEN) == 0)))
                {
                    tier0_reject(&validator, i, "a local reference that doesn't match its local");
                }
                tier0_push(&validator, class);
                break;
            case BUSTER_TYPED_GLOBAL_ADDRESS:
                if (class != BUSTER_TYPED_CLASS_U64 || value == 0 || value > UINT32_MAX)
                {
                    tier0_reject(&validator, i, "an address that isn't U64, or without a symbol");
                }
                tier0_push(&validator, class);
                break;
            case BUSTER_TYPED_DUP:
                if (validator.depth == 0 || validator.stack[validator.depth - 1] != class)
                {
                    tier0_reject(&validator, i, "DUP of a value it doesn't have");
                }
                tier0_push(&validator, class);
                break;
            case BUSTER_TYPED_NEG:
            case BUSTER_TYPED_NOT:
                if (tier0_pop(&validator, i) != class || class == BUSTER_TYPED_CLASS_VOID ||
                    (kind == BUSTER_TYPED_NOT && !tier0_class_integer(class) && !tier0_class_int128(class)))
                {
                    tier0_reject(&validator, i, "NEG or NOT of another class");
                }
                tier0_push(&validator, class);
                break;
            case BUSTER_TYPED_CONVERT:
            {
                const uint32_t from = tier0_pop(&validator, i);
                if (from == BUSTER_TYPED_CLASS_VOID || class == BUSTER_TYPED_CLASS_VOID)
                {
                    tier0_reject(&validator, i, "CONVERT from or to VOID");
                }
                // A vector's stack byte, which is no class, would pass the check above: a vector's conversions are X86
                // entries (#556's review). The kinds that compare an operand with a class refuse one already.
                if (tier0_stack_class(from) == BUSTER_TYPED_CLASS_VECTOR)
                {
                    tier0_reject(&validator, i, "a CONVERT of a vector, whose conversions are X86 entries");
                }
                // A mask's (#179), to an integer class, of its value's bytes.
                if (tier0_stack_is_mask(from) && (!function->masks || !tier0_class_integer(class) || from != tier0_stack_mask(value)))
                {
                    tier0_reject(&validator, i, "a CONVERT from a mask to a class that isn't an integer's, or of other bytes than its value, or without masks");
                }
                // A 128-bit integer converts to and from the other integers alone: a front end calls its runtime's
                // functions for the floating classes, as clang's code does.
                if ((tier0_class_int128(from) && !tier0_class_integer(class) && !tier0_class_int128(class)) ||
                    (tier0_class_int128(class) && !tier0_class_integer(from) && !tier0_class_int128(from)))
                {
                    tier0_reject(&validator, i, "a conversion between a 128-bit integer and a floating class");
                }
                tier0_push(&validator, class);
                break;
            }
            case BUSTER_TYPED_LOAD:
                if (tier0_pop(&validator, i) != BUSTER_TYPED_CLASS_U64 || class == BUSTER_TYPED_CLASS_VOID)
                {
                    tier0_reject(&validator, i, "LOAD from something that isn't U64");
                }
                tier0_push(&validator, class);
                break;
            case BUSTER_TYPED_PTR_ADD:
            {
                const uint32_t index = tier0_pop(&validator, i);
                const uint32_t pointer = tier0_pop(&validator, i);
                if (class != BUSTER_TYPED_CLASS_U64 || pointer != BUSTER_TYPED_CLASS_U64 || (index != BUSTER_TYPED_CLASS_I64 && index != BUSTER_TYPED_CLASS_U64) || value == 0)
                {
                    tier0_reject(&validator, i, "PTR_ADD's operands or size");
                }
                tier0_push(&validator, class);
                break;
            }
            case BUSTER_TYPED_STORE:
            case BUSTER_TYPED_SET:
            {
                const uint32_t stored = tier0_pop(&validator, i);
                const uint32_t address = tier0_pop(&validator, i);
                if (address != BUSTER_TYPED_CLASS_U64 || stored != class || class == BUSTER_TYPED_CLASS_VOID)
                {
                    tier0_reject(&validator, i, "a store's address or value");
                }
                if (kind == BUSTER_TYPED_STORE)
                {
                    tier0_push(&validator, class);
                }
                break;
            }
            case BUSTER_TYPED_STORE_LOCAL:
            case BUSTER_TYPED_SET_LOCAL:
            case BUSTER_TYPED_STORE_GLOBAL:
            case BUSTER_TYPED_SET_GLOBAL:
            {
                const bool local = kind == BUSTER_TYPED_STORE_LOCAL || kind == BUSTER_TYPED_SET_LOCAL;
                const bool bad_target = local ? value >= function->local_count ||
                                                    (!tier0_value_object(function, value, class) &&
                                                     (function->local_classes[value] != class || tier0_is_object(function, value) ||
                                                      (function->local_flags[value] & BUSTER_TYPED_LOCAL_ADDRESS_ONLY) != 0))
                                              : value == 0 || value > UINT32_MAX || tier0_class_memory(class);
                if (tier0_pop(&validator, i) != class || bad_target)
                {
                    tier0_reject(&validator, i, "a store to a local or a global that doesn't match");
                }
                if (kind == BUSTER_TYPED_STORE_LOCAL || kind == BUSTER_TYPED_STORE_GLOBAL)
                {
                    tier0_push(&validator, class);
                }
                break;
            }
            case BUSTER_TYPED_CALL:
            {
                if (value >= function->call_count)
                {
                    tier0_reject(&validator, i, "a call past the calls table");
                    break;
                }
                if (function->call_tails != 0 && function->call_tails[value] != 0)
                {
                    tier0_reject(&validator, i, "a CALL of a tail call's row (call_tails), which a TAIL_CALL makes");
                }
                const uint32_t first = function->call_first[value];
                const uint32_t arguments = function->call_argument_counts[value];
                for (uint32_t a = arguments; a > 0; a -= 1)
                {
                    if (tier0_pop(&validator, i) != function->argument_classes[first + a - 1])
                    {
                        tier0_reject(&validator, i, "a call's argument of another class");
                    }
                }
                if (function->call_targets[value] == 0 && tier0_pop(&validator, i) != BUSTER_TYPED_CLASS_U64)
                {
                    tier0_reject(&validator, i, "an indirect call's callee that isn't U64");
                }
                const bool object = function->call_result_objects != 0 && function->call_result_objects[value] != 0;
                if (object && class != BUSTER_TYPED_CLASS_VOID)
                {
                    tier0_reject(&validator, i, "a call whose result goes to its object, with a class");
                }
                // A 128-bit integer result comes back into an object, as a struct of two INTEGER eightbytes does.
                if (tier0_class_int128(class))
                {
                    tier0_reject(&validator, i, "a call's 128-bit integer result as a value, which an object takes");
                }
                // A result in x87 registers leaves them only as a long double's value (st0, the call's class F80) or
                // into its object (tier0_call_valid checks its registers), which the call pops.
                const AbiReturn returned = function->calls[value].result;
                const bool x87_value = tier0_x87_parts(returned) == 1 && tier0_x87_result_valid(returned, 0);
                if ((tier0_x87_parts(returned) != 0 && !object && !tier0_class_x87(class)) || (tier0_class_x87(class) && (!x87_value || object)))
                {
                    tier0_reject(&validator, i, "a call whose x87 result neither a long double's class nor an object takes");
                }
                if (class != BUSTER_TYPED_CLASS_VOID)
                {
                    tier0_push(&validator, class);
                }
                break;
            }
            case BUSTER_TYPED_TAIL_CALL:
            {
                // A call's operands, nothing left under them, as a RETURN's; its row a tail call's, whose rules
                // tier0_call_valid checked (tier0_tail_call_valid); and the end of the code falling through, as a RETURN.
                if (value >= function->call_count || function->call_tails == 0 || function->call_tails[value] == 0 || class != BUSTER_TYPED_CLASS_VOID)
                {
                    tier0_reject(&validator, i, "a tail call past the calls table, of a row that isn't a tail call's (call_tails), or with a class");
                    break;
                }
                const uint32_t first = function->call_first[value];
                const uint32_t arguments = function->call_argument_counts[value];
                for (uint32_t a = arguments; a > 0; a -= 1)
                {
                    if (tier0_pop(&validator, i) != function->argument_classes[first + a - 1])
                    {
                        tier0_reject(&validator, i, "a call's argument of another class");
                    }
                }
                if (function->call_targets[value] == 0 && tier0_pop(&validator, i) != BUSTER_TYPED_CLASS_U64)
                {
                    tier0_reject(&validator, i, "an indirect call's callee that isn't U64");
                }
                if (validator.depth != 0)
                {
                    tier0_reject(&validator, i, "a tail call with values left under its operands");
                }
                validator.reachable = false;
                break;
            }
            case BUSTER_TYPED_DISCARD:
            case BUSTER_TYPED_JUMP_VALUE:
                if (tier0_pop(&validator, i) != class || class == BUSTER_TYPED_CLASS_VOID)
                {
                    tier0_reject(&validator, i, "DISCARD or JUMP_VALUE of another class");
                }
                if (kind == BUSTER_TYPED_JUMP_VALUE)
                {
                    tier0_push(&validator, class);
                    tier0_arrive(&validator, hashes, seen, (uint32_t)value, i);
                    validator.depth -= 1;
                    validator.reachable = false;
                }
                break;
            case BUSTER_TYPED_BRANCH_FALSE:
            case BUSTER_TYPED_BRANCH_TRUE:
                if (tier0_pop(&validator, i) != class || !tier0_class_integer(class))
                {
                    tier0_reject(&validator, i, "a branch on something that isn't an integer of its class");
                }
                tier0_arrive(&validator, hashes, seen, (uint32_t)value, i);
                break;
            case BUSTER_TYPED_JUMP:
                tier0_arrive(&validator, hashes, seen, (uint32_t)value, i);
                validator.reachable = false;
                break;
            case BUSTER_TYPED_JUMP_INDIRECT:
                // To one of the labels, which tier0_arrive found reached with nothing on the stacks.
                if (tier0_pop(&validator, i) != BUSTER_TYPED_CLASS_U64 || class != BUSTER_TYPED_CLASS_U64 || value != 0)
                {
                    tier0_reject(&validator, i, "an indirect jump to something that isn't an address (U64), or with a value");
                }
                if (validator.depth != 0 || function->label_count == 0)
                {
                    tier0_reject(&validator, i, "an indirect jump with values left, or in a function without labels");
                }
                validator.reachable = false;
                break;
            case BUSTER_TYPED_RETURN:
                if (class != BUSTER_TYPED_CLASS_VOID && tier0_pop(&validator, i) != class)
                {
                    tier0_reject(&validator, i, "a return of another class");
                }
                if (aggregate_result && class != BUSTER_TYPED_CLASS_U64)
                {
                    tier0_reject(&validator, i, "a return of an aggregate that isn't an address (U64): its bytes', or the hidden pointer");
                }
                if (tier0_class_int128(class))
                {
                    tier0_reject(&validator, i, "a return of a 128-bit integer as a value, which a result object's address returns");
                }
                if (tier0_x87_returns(function) != tier0_class_x87(class))
                {
                    tier0_reject(&validator, i, "a return of a long double from a function whose result isn't one in st0, or of another class from one whose is");
                }
                if (validator.depth != 0 || (return_class != BUSTER_TIER0_NO_RETURN_CLASS && return_class != class))
                {
                    tier0_reject(&validator, i, "a return with values left, or of two classes");
                }
                return_class = class;
                validator.reachable = false;
                break;
            case BUSTER_TYPED_COPY:
            {
                const uint32_t source = tier0_pop(&validator, i);
                const uint32_t destination = tier0_pop(&validator, i);
                if (source != BUSTER_TYPED_CLASS_U64 || destination != BUSTER_TYPED_CLASS_U64 || class != BUSTER_TYPED_CLASS_VOID || value == 0 ||
                    value > BUSTER_TIER0_MAX_COPY_VALUE)
                {
                    tier0_reject(&validator, i, "a copy's addresses, class or size");
                }
                break;
            }
            case BUSTER_TYPED_ALLOCA:
            case BUSTER_TYPED_STACK_SAVE:
            case BUSTER_TYPED_STACK_RESTORE:
            case BUSTER_TYPED_FRAME_ADDRESS:
            {
                // A byte count in, an address out; a position out; a position in; the frame's address out.
                // A frame address of value 1 (#4701) is a landing pad's exception object (rax on entry to the
                // pad), only in a function with pads.
                const bool leaf = kind == BUSTER_TYPED_STACK_SAVE || kind == BUSTER_TYPED_FRAME_ADDRESS;
                const bool exception = kind == BUSTER_TYPED_FRAME_ADDRESS && value == 1 && function->eh_pads;
                if ((!leaf && tier0_pop(&validator, i) != BUSTER_TYPED_CLASS_U64) || class != BUSTER_TYPED_CLASS_U64 || (value != 0 && !exception))
                {
                    tier0_reject(&validator, i, "an allocation, a stack position saved or restored, or a frame's address, that isn't U64 or has a value");
                }
                if (kind != BUSTER_TYPED_STACK_RESTORE)
                {
                    tier0_push(&validator, class);
                }
                break;
            }
            default:
            {
                // The binary operations and the compares.
                const uint32_t last = tier0_pop(&validator, i);
                const uint32_t first = tier0_pop(&validator, i);
                const bool compare = kind >= BUSTER_TYPED_EQ && kind <= BUSTER_TYPED_GE;
                const bool shift = kind == BUSTER_TYPED_SHL || kind == BUSTER_TYPED_SHR;
                const bool integer_only = shift || kind == BUSTER_TYPED_MOD || kind == BUSTER_TYPED_AND || kind == BUSTER_TYPED_OR || kind == BUSTER_TYPED_XOR;
                // A compare's operands are alike, and two vectors' stack bytes are too, which a vector's compares (X86
                // entries) don't leave here (#556's review), and two masks' (#179), which no compare takes.
                bool valid = compare ? first == last && class == BUSTER_TYPED_CLASS_I32 && first != BUSTER_TYPED_CLASS_VOID &&
                                           tier0_stack_class(first) != BUSTER_TYPED_CLASS_VECTOR && !tier0_stack_is_mask(first)
                                     : first == class && (shift ? tier0_class_integer(last) : last == class) && class != BUSTER_TYPED_CLASS_VOID;
                valid &= !integer_only || tier0_class_integer(class) || (tier0_class_int128(class) && kind != BUSTER_TYPED_MOD);
                valid &= compare || tier0_class_bytes(class) >= 4;
                // A front end divides 128-bit integers through its runtime's functions, as clang's code does.
                valid &= !tier0_class_int128(class) || (kind != BUSTER_TYPED_DIV && kind != BUSTER_TYPED_MOD);
                if (!valid)
                {
                    tier0_reject(&validator, i, "a binary operation's operands");
                }
                (void)operand;
                tier0_push(&validator, class);
                break;
            }
            }
        }
        // The end, reached by falling off the last entry or by a jump to it (seen[count]), is a statement's start: no
        // values may be left there either way.
        if (validator.check.error == TIER0_OK && ((validator.reachable && validator.depth != 0) || (seen[count] != 0 && validator.saved_depths[count] != 0)))
        {
            tier0_reject(&validator, count, "values left at the function's end");
        }
        if (validator.check.error == TIER0_OK && (validator.reachable || seen[count] != 0) && aggregate_result)
        {
            // Neither the last entry's fallthrough nor a jump to the end leaves rax the address a RETURN does.
            tier0_reject(&validator, count, "a function returning an aggregate that reaches its end");
        }
        if (validator.check.error == TIER0_OK && validator.reachable)
        {
            tier0_arrive(&validator, hashes, seen, count, count);
        }
    }
    scratch_end(scratch);
    return validator.check;
}

// The lanes of a 64-entry block from `first` that hold entries (0 <= first + lane < count).
static __mmask64 tier0_lanes(int64_t first, uint32_t count)
{
    const int64_t low = first < 0 ? -first : 0;
    const int64_t high = (int64_t)count - first;
    uint64_t mask = 0;
    if (high > low)
    {
        const uint64_t below_high = high >= 64 ? ~0ull : (1ull << high) - 1;
        const uint64_t below_low = low >= 64 ? ~0ull : (1ull << low) - 1;
        mask = below_high & ~below_low;
    }
    return (__mmask64)mask;
}

// 64 bytes of a column from entry `first`, zero outside the entries (no lane outside them is read).
static __m512i tier0_bytes_at(const uint8_t* column, int64_t first, uint32_t count)
{
    return _mm512_maskz_loadu_epi8(tier0_lanes(first, count), (const void*)((uintptr_t)column + (uintptr_t)first));
}

// A table lookup per byte: vpermb from a 64-byte table.
static __m512i tier0_lookup(const uint8_t* table, __m512i index)
{
    return _mm512_permutexvar_epi8(index, _mm512_load_si512(table));
}

// A byte vector's lanes shifted back by `back` (lane j holds lane j - back), the block before's last lanes first.
static __m512i tier0_shift_back(__m512i current, __m512i previous, uint32_t back)
{
    const __m512i index = _mm512_add_epi8(_mm512_set_epi8(63, 62, 61, 60, 59, 58, 57, 56, 55, 54, 53, 52, 51, 50, 49, 48, 47, 46, 45, 44, 43, 42, 41, 40, 39,
                                                          38, 37, 36, 35, 34, 33, 32, 31, 30, 29, 28, 27, 26, 25, 24, 23, 22, 21, 20, 19, 18, 17, 16, 15,
                                                          14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0),
                                          _mm512_set1_epi8((char)(64 - back)));
    return _mm512_permutex2var_epi8(previous, index, current);
}

// A segments byte's mark of a volatile access (#3310), above the segment's two bits: tier0_segments_strip sets it, and
// Tier 0's tier0_apply_segments takes the segment from the low bits alone.
#define BUSTER_TIER0_ACCESS_VOLATILE_MARK 4u

// A function with segment overrides (#1447, Tier0Function.segments) or volatile accesses (#3310, Tier0Function.volatiles),
// out of line: its values without them, in a copy of its values column (`values`), and each entry's override
// (`segments`), from a LOAD's, STORE's, SET's, ATOMIC_RMW's or ATOMIC_CAS's value; a COPY's volatile mark goes too.
// Another kind's value is its own whole (a constant's top bits are its own).
static void tier0_segments_strip(const Tier0Function* function, uint64_t* values, uint8_t* segments)
{
    for (uint32_t i = 0; i < function->count; i += 1)
    {
        const uint8_t kind = function->kinds[i];
        const uint64_t value = function->values[i];
        const uint32_t segment = (uint32_t)(value >> BUSTER_TYPED_ACCESS_SEGMENT_SHIFT);
        const bool access = kind == BUSTER_TYPED_LOAD || kind == BUSTER_TYPED_STORE || kind == BUSTER_TYPED_SET || kind == BUSTER_TYPED_ATOMIC_RMW ||
                            kind == BUSTER_TYPED_ATOMIC_CAS;
        const bool marked = kind == BUSTER_TYPED_LOAD || kind == BUSTER_TYPED_STORE || kind == BUSTER_TYPED_SET || kind == BUSTER_TYPED_COPY;
        values[i] = access ? value & ~(BUSTER_TYPED_ACCESS_SEGMENT | BUSTER_TYPED_ACCESS_VOLATILE) : marked ? value & ~BUSTER_TYPED_ACCESS_VOLATILE : value;
        segments[i] = (access ? (uint8_t)segment : 0) | (marked && (value & BUSTER_TYPED_ACCESS_VOLATILE) != 0 ? BUSTER_TIER0_ACCESS_VOLATILE_MARK : 0);
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// Validation's vector path (#569)
//
// tier0_validate_scalar's rules 64 entries at a time in byte lanes, as Tier 0's passes read the stream: the depth before
// each entry is the prefix sum of the entries' effects (what each pushes less what it pops, by table, a call's from its
// operands), and the stack holds the values those entries pushed. An operand's class is its producer's, the entry that
// pushed it: the nearest one before the operand's reader whose floor (its depth after its own pops) is at or below the
// operand's place, found by a nearest-smaller-value search over the block's floors (tier0_scan_previous), or for a value
// from an earlier block the carried stack's, which holds each place's class and producer. The rules are then compares
// of those classes and the entries' own against masks of classes by kind, the values against bounds by kind, and the
// locals' and calls' rules against tables of the function's.
//
// That stack is tier0_validate_scalar's wherever control arrives at a target with the stack the prefix sums give the
// target, which the vector path checks: a forward arrival's depth, the producer of the value just below what it may
// differ in (so that every value below it is the same one) and the class of the value a JUMP_VALUE brings, against every
// other arrival's and the target's own; a backward arrival only with nothing on the stack; and code that no path reaches
// before a target (after a jump or a return) at depth 0, where the scalar validator starts again. Under those checks the
// two stacks are the same at every entry, so that the vector path takes a stream only where the scalar validator takes
// it (tier0_validate_test.c checks that on every stream the tests make, and on every short one), and leaves every other
// one to it, which gives the verdict and the rule: a stream that breaks a rule, and one the vector path doesn't decide: a
// function with vectors, a block whose pops come to more than BUSTER_TIER0_SCAN_POPS, a depth past BUSTER_TIER0_SCAN_DEPTH
// at a block's start, or an arrival the rules above don't take (a backward one with values on the stack, or a target
// whose arrivals bring values from different producers, which the scalar validator compares by their classes).

// The vector path's limits, past which it leaves a function to the scalar validator: the values a block's entries pop,
// so that its depths relative to its start stay in a byte (from -BUSTER_TIER0_SCAN_POPS to 64), and the depth at a
// block's start, so that the carried stack's classes are a register's 64 bytes, a place each (a block reads them there,
// and stores into memory would stall the next block's reads of them), and every depth is below 129.
#define BUSTER_TIER0_SCAN_POPS 100
#define BUSTER_TIER0_SCAN_DEPTH 64
// The carried stack's producers, which the arrivals' checks read a place at a time: 64 below place 0 (no value:
// BUSTER_TIER0_SCAN_NONE), the places, and room past them for a block's values stored whole.
#define BUSTER_TIER0_SCAN_STACK (64 + 2 * BUSTER_TIER0_SCAN_DEPTH)
#define BUSTER_TIER0_SCAN_NONE 0xffffffffu
// A target that no forward arrival has reached yet (tier0_validate_accepts' `expected`).
#define BUSTER_TIER0_SCAN_UNREACHED 0xff

// Per kind, what an entry pops (bits 0 and 1: a call's are its operands', and a RETURN of nothing pops nothing), whether
// it pushes a value of its class (a call only with a class), and whether its value must be nonzero (PTR_ADD's size).
#define BUSTER_TIER0_SCAN_PUSH 0x04
#define BUSTER_TIER0_SCAN_NONZERO 0x08
static const uint8_t tier0_scan_shapes[BUSTER_TYPED_KIND_LIMIT] __attribute__((aligned(64))) = {
    [BUSTER_TYPED_CONST] = BUSTER_TIER0_SCAN_PUSH,
    [BUSTER_TYPED_LOCAL] = BUSTER_TIER0_SCAN_PUSH,
    [BUSTER_TYPED_LOCAL_ADDRESS] = BUSTER_TIER0_SCAN_PUSH,
    [BUSTER_TYPED_GLOBAL] = BUSTER_TIER0_SCAN_PUSH,
    [BUSTER_TYPED_GLOBAL_ADDRESS] = BUSTER_TIER0_SCAN_PUSH,
    [BUSTER_TYPED_DUP] = BUSTER_TIER0_SCAN_PUSH,
    [BUSTER_TYPED_NEG] = 1 | BUSTER_TIER0_SCAN_PUSH,
    [BUSTER_TYPED_NOT] = 1 | BUSTER_TIER0_SCAN_PUSH,
    [BUSTER_TYPED_CONVERT] = 1 | BUSTER_TIER0_SCAN_PUSH,
    [BUSTER_TYPED_LOAD] = 1 | BUSTER_TIER0_SCAN_PUSH,
    [BUSTER_TYPED_ADD] = 2 | BUSTER_TIER0_SCAN_PUSH,
    [BUSTER_TYPED_SUB] = 2 | BUSTER_TIER0_SCAN_PUSH,
    [BUSTER_TYPED_MUL] = 2 | BUSTER_TIER0_SCAN_PUSH,
    [BUSTER_TYPED_DIV] = 2 | BUSTER_TIER0_SCAN_PUSH,
    [BUSTER_TYPED_MOD] = 2 | BUSTER_TIER0_SCAN_PUSH,
    [BUSTER_TYPED_AND] = 2 | BUSTER_TIER0_SCAN_PUSH,
    [BUSTER_TYPED_OR] = 2 | BUSTER_TIER0_SCAN_PUSH,
    [BUSTER_TYPED_XOR] = 2 | BUSTER_TIER0_SCAN_PUSH,
    [BUSTER_TYPED_SHL] = 2 | BUSTER_TIER0_SCAN_PUSH,
    [BUSTER_TYPED_SHR] = 2 | BUSTER_TIER0_SCAN_PUSH,
    [BUSTER_TYPED_PTR_ADD] = 2 | BUSTER_TIER0_SCAN_PUSH | BUSTER_TIER0_SCAN_NONZERO,
    [BUSTER_TYPED_EQ] = 2 | BUSTER_TIER0_SCAN_PUSH,
    [BUSTER_TYPED_NE] = 2 | BUSTER_TIER0_SCAN_PUSH,
    [BUSTER_TYPED_LT] = 2 | BUSTER_TIER0_SCAN_PUSH,
    [BUSTER_TYPED_LE] = 2 | BUSTER_TIER0_SCAN_PUSH,
    [BUSTER_TYPED_GT] = 2 | BUSTER_TIER0_SCAN_PUSH,
    [BUSTER_TYPED_GE] = 2 | BUSTER_TIER0_SCAN_PUSH,
    [BUSTER_TYPED_STORE] = 2 | BUSTER_TIER0_SCAN_PUSH,
    [BUSTER_TYPED_SET] = 2,
    [BUSTER_TYPED_STORE_LOCAL] = 1 | BUSTER_TIER0_SCAN_PUSH,
    [BUSTER_TYPED_SET_LOCAL] = 1,
    [BUSTER_TYPED_STORE_GLOBAL] = 1 | BUSTER_TIER0_SCAN_PUSH,
    [BUSTER_TYPED_SET_GLOBAL] = 1,
    [BUSTER_TYPED_CALL] = BUSTER_TIER0_SCAN_PUSH,
    [BUSTER_TYPED_DISCARD] = 1,
    [BUSTER_TYPED_BRANCH_FALSE] = 1,
    [BUSTER_TYPED_BRANCH_TRUE] = 1,
    [BUSTER_TYPED_JUMP] = 0,
    [BUSTER_TYPED_JUMP_VALUE] = 1,
    [BUSTER_TYPED_RETURN] = 1,
    [BUSTER_TYPED_COPY] = 2,
    [BUSTER_TYPED_ALLOCA] = 1 | BUSTER_TIER0_SCAN_PUSH,
    [BUSTER_TYPED_STACK_SAVE] = BUSTER_TIER0_SCAN_PUSH,
    [BUSTER_TYPED_STACK_RESTORE] = 1,
    [BUSTER_TYPED_JUMP_INDIRECT] = 1,
    [BUSTER_TYPED_FRAME_ADDRESS] = BUSTER_TIER0_SCAN_PUSH,
};

// Per kind, the bounds of its value (tier0_validate_accepts' table of them, the function's): none; a local, a call, a
// target (an entry or the end), a symbol (nonzero, of 32 bits, inside the access column when there is one); a copy's
// bytes; zero; and, for a long double's constant (a CONST of F80, by its class), an index into x87_constants.
#define BUSTER_TIER0_BOUND_NONE 0
#define BUSTER_TIER0_BOUND_LOCAL 1
#define BUSTER_TIER0_BOUND_CALL 2
#define BUSTER_TIER0_BOUND_TARGET 3
#define BUSTER_TIER0_BOUND_SYMBOL 4
#define BUSTER_TIER0_BOUND_COPY 5
#define BUSTER_TIER0_BOUND_ZERO 6
#define BUSTER_TIER0_BOUND_X87 7
static const uint8_t tier0_scan_bounds[BUSTER_TYPED_KIND_LIMIT] __attribute__((aligned(64))) = {
    [BUSTER_TYPED_LOCAL] = BUSTER_TIER0_BOUND_LOCAL,
    [BUSTER_TYPED_LOCAL_ADDRESS] = BUSTER_TIER0_BOUND_LOCAL,
    [BUSTER_TYPED_GLOBAL] = BUSTER_TIER0_BOUND_SYMBOL,
    [BUSTER_TYPED_GLOBAL_ADDRESS] = BUSTER_TIER0_BOUND_SYMBOL,
    [BUSTER_TYPED_STORE_LOCAL] = BUSTER_TIER0_BOUND_LOCAL,
    [BUSTER_TYPED_SET_LOCAL] = BUSTER_TIER0_BOUND_LOCAL,
    [BUSTER_TYPED_STORE_GLOBAL] = BUSTER_TIER0_BOUND_SYMBOL,
    [BUSTER_TYPED_SET_GLOBAL] = BUSTER_TIER0_BOUND_SYMBOL,
    [BUSTER_TYPED_CALL] = BUSTER_TIER0_BOUND_CALL,
    [BUSTER_TYPED_BRANCH_FALSE] = BUSTER_TIER0_BOUND_TARGET,
    [BUSTER_TYPED_BRANCH_TRUE] = BUSTER_TIER0_BOUND_TARGET,
    [BUSTER_TYPED_JUMP] = BUSTER_TIER0_BOUND_TARGET,
    [BUSTER_TYPED_JUMP_VALUE] = BUSTER_TIER0_BOUND_TARGET,
    [BUSTER_TYPED_COPY] = BUSTER_TIER0_BOUND_COPY,
    [BUSTER_TYPED_ALLOCA] = BUSTER_TIER0_BOUND_ZERO,
    [BUSTER_TYPED_STACK_SAVE] = BUSTER_TIER0_BOUND_ZERO,
    [BUSTER_TYPED_STACK_RESTORE] = BUSTER_TIER0_BOUND_ZERO,
    [BUSTER_TYPED_JUMP_INDIRECT] = BUSTER_TIER0_BOUND_ZERO,
    [BUSTER_TYPED_FRAME_ADDRESS] = BUSTER_TIER0_BOUND_ZERO,
};

// Per kind, its operands' rules: it reads the class of its top operand (TOP: one it pops, or DUP's) and of the one below
// (SECOND), each in its kind's mask of classes (tier0_scan_top, tier0_scan_second), or the entry's own (TOP_SELF,
// SECOND_SELF), or the top's (COMPARE, the second's), or in CONVERT's mask by the entry's class (CONVERT, the top's); the
// top's class is the entry before's (LAST, tier0_last_mismatch's rule; not for a RETURN of nothing); and nothing is left
// under its operands (FLOOR).
#define BUSTER_TIER0_RULE_TOP 0x01
#define BUSTER_TIER0_RULE_SECOND 0x02
#define BUSTER_TIER0_RULE_LAST 0x04
#define BUSTER_TIER0_RULE_TOP_SELF 0x08
#define BUSTER_TIER0_RULE_SECOND_SELF 0x10
#define BUSTER_TIER0_RULE_COMPARE 0x20
#define BUSTER_TIER0_RULE_CONVERT 0x40
#define BUSTER_TIER0_RULE_FLOOR 0x80
#define BUSTER_TIER0_RULE_UNARY (BUSTER_TIER0_RULE_TOP | BUSTER_TIER0_RULE_LAST | BUSTER_TIER0_RULE_TOP_SELF)
#define BUSTER_TIER0_RULE_BINARY (BUSTER_TIER0_RULE_TOP | BUSTER_TIER0_RULE_SECOND | BUSTER_TIER0_RULE_LAST | BUSTER_TIER0_RULE_SECOND_SELF)
static const uint8_t tier0_scan_rules[BUSTER_TYPED_KIND_LIMIT] __attribute__((aligned(64))) = {
    [BUSTER_TYPED_DUP] = BUSTER_TIER0_RULE_TOP | BUSTER_TIER0_RULE_TOP_SELF,
    [BUSTER_TYPED_NEG] = BUSTER_TIER0_RULE_UNARY,
    [BUSTER_TYPED_NOT] = BUSTER_TIER0_RULE_UNARY,
    [BUSTER_TYPED_CONVERT] = BUSTER_TIER0_RULE_TOP | BUSTER_TIER0_RULE_LAST | BUSTER_TIER0_RULE_CONVERT,
    [BUSTER_TYPED_LOAD] = BUSTER_TIER0_RULE_TOP | BUSTER_TIER0_RULE_LAST,
    [BUSTER_TYPED_ADD] = BUSTER_TIER0_RULE_BINARY | BUSTER_TIER0_RULE_TOP_SELF,
    [BUSTER_TYPED_SUB] = BUSTER_TIER0_RULE_BINARY | BUSTER_TIER0_RULE_TOP_SELF,
    [BUSTER_TYPED_MUL] = BUSTER_TIER0_RULE_BINARY | BUSTER_TIER0_RULE_TOP_SELF,
    [BUSTER_TYPED_DIV] = BUSTER_TIER0_RULE_BINARY | BUSTER_TIER0_RULE_TOP_SELF,
    [BUSTER_TYPED_MOD] = BUSTER_TIER0_RULE_BINARY | BUSTER_TIER0_RULE_TOP_SELF,
    [BUSTER_TYPED_AND] = BUSTER_TIER0_RULE_BINARY | BUSTER_TIER0_RULE_TOP_SELF,
    [BUSTER_TYPED_OR] = BUSTER_TIER0_RULE_BINARY | BUSTER_TIER0_RULE_TOP_SELF,
    [BUSTER_TYPED_XOR] = BUSTER_TIER0_RULE_BINARY | BUSTER_TIER0_RULE_TOP_SELF,
    [BUSTER_TYPED_SHL] = BUSTER_TIER0_RULE_BINARY,
    [BUSTER_TYPED_SHR] = BUSTER_TIER0_RULE_BINARY,
    [BUSTER_TYPED_PTR_ADD] = BUSTER_TIER0_RULE_TOP | BUSTER_TIER0_RULE_SECOND | BUSTER_TIER0_RULE_LAST,
    [BUSTER_TYPED_EQ] = BUSTER_TIER0_RULE_TOP | BUSTER_TIER0_RULE_SECOND | BUSTER_TIER0_RULE_LAST | BUSTER_TIER0_RULE_COMPARE,
    [BUSTER_TYPED_NE] = BUSTER_TIER0_RULE_TOP | BUSTER_TIER0_RULE_SECOND | BUSTER_TIER0_RULE_LAST | BUSTER_TIER0_RULE_COMPARE,
    [BUSTER_TYPED_LT] = BUSTER_TIER0_RULE_TOP | BUSTER_TIER0_RULE_SECOND | BUSTER_TIER0_RULE_LAST | BUSTER_TIER0_RULE_COMPARE,
    [BUSTER_TYPED_LE] = BUSTER_TIER0_RULE_TOP | BUSTER_TIER0_RULE_SECOND | BUSTER_TIER0_RULE_LAST | BUSTER_TIER0_RULE_COMPARE,
    [BUSTER_TYPED_GT] = BUSTER_TIER0_RULE_TOP | BUSTER_TIER0_RULE_SECOND | BUSTER_TIER0_RULE_LAST | BUSTER_TIER0_RULE_COMPARE,
    [BUSTER_TYPED_GE] = BUSTER_TIER0_RULE_TOP | BUSTER_TIER0_RULE_SECOND | BUSTER_TIER0_RULE_LAST | BUSTER_TIER0_RULE_COMPARE,
    [BUSTER_TYPED_STORE] = BUSTER_TIER0_RULE_UNARY | BUSTER_TIER0_RULE_SECOND,
    [BUSTER_TYPED_SET] = BUSTER_TIER0_RULE_UNARY | BUSTER_TIER0_RULE_SECOND,
    [BUSTER_TYPED_STORE_LOCAL] = BUSTER_TIER0_RULE_UNARY,
    [BUSTER_TYPED_SET_LOCAL] = BUSTER_TIER0_RULE_UNARY,
    [BUSTER_TYPED_STORE_GLOBAL] = BUSTER_TIER0_RULE_UNARY,
    [BUSTER_TYPED_SET_GLOBAL] = BUSTER_TIER0_RULE_UNARY,
    [BUSTER_TYPED_DISCARD] = BUSTER_TIER0_RULE_UNARY,
    [BUSTER_TYPED_BRANCH_FALSE] = BUSTER_TIER0_RULE_UNARY,
    [BUSTER_TYPED_BRANCH_TRUE] = BUSTER_TIER0_RULE_UNARY,
    [BUSTER_TYPED_JUMP_VALUE] = BUSTER_TIER0_RULE_UNARY,
    [BUSTER_TYPED_RETURN] = BUSTER_TIER0_RULE_UNARY | BUSTER_TIER0_RULE_FLOOR,
    [BUSTER_TYPED_COPY] = BUSTER_TIER0_RULE_TOP | BUSTER_TIER0_RULE_SECOND | BUSTER_TIER0_RULE_LAST,
    [BUSTER_TYPED_ALLOCA] = BUSTER_TIER0_RULE_TOP | BUSTER_TIER0_RULE_LAST,
    [BUSTER_TYPED_STACK_RESTORE] = BUSTER_TIER0_RULE_TOP | BUSTER_TIER0_RULE_LAST,
    [BUSTER_TYPED_JUMP_INDIRECT] = BUSTER_TIER0_RULE_TOP | BUSTER_TIER0_RULE_LAST | BUSTER_TIER0_RULE_FLOOR,
};

// Per kind, what else it takes part in: arrivals at its value (CONTROL), an end to the code falling through after it
// (TRANSFER), a local's classes by the function's table of them (LOCAL; ADDRESS for LOCAL_ADDRESS, whose local's address
// is taken), the access column (GLOBAL), a call's own rules (CALL), and one class for every RETURN (RETURN).
#define BUSTER_TIER0_SIDE_CONTROL 0x01
#define BUSTER_TIER0_SIDE_TRANSFER 0x02
#define BUSTER_TIER0_SIDE_LOCAL 0x04
#define BUSTER_TIER0_SIDE_ADDRESS 0x08
#define BUSTER_TIER0_SIDE_GLOBAL 0x10
#define BUSTER_TIER0_SIDE_CALL 0x20
#define BUSTER_TIER0_SIDE_RETURN 0x40
static const uint8_t tier0_scan_sides[BUSTER_TYPED_KIND_LIMIT] __attribute__((aligned(64))) = {
    [BUSTER_TYPED_LOCAL] = BUSTER_TIER0_SIDE_LOCAL,
    [BUSTER_TYPED_LOCAL_ADDRESS] = BUSTER_TIER0_SIDE_ADDRESS,
    [BUSTER_TYPED_GLOBAL] = BUSTER_TIER0_SIDE_GLOBAL,
    [BUSTER_TYPED_GLOBAL_ADDRESS] = BUSTER_TIER0_SIDE_GLOBAL,
    [BUSTER_TYPED_STORE_LOCAL] = BUSTER_TIER0_SIDE_LOCAL,
    [BUSTER_TYPED_SET_LOCAL] = BUSTER_TIER0_SIDE_LOCAL,
    [BUSTER_TYPED_STORE_GLOBAL] = BUSTER_TIER0_SIDE_GLOBAL,
    [BUSTER_TYPED_SET_GLOBAL] = BUSTER_TIER0_SIDE_GLOBAL,
    [BUSTER_TYPED_CALL] = BUSTER_TIER0_SIDE_CALL,
    [BUSTER_TYPED_BRANCH_FALSE] = BUSTER_TIER0_SIDE_CONTROL,
    [BUSTER_TYPED_BRANCH_TRUE] = BUSTER_TIER0_SIDE_CONTROL,
    [BUSTER_TYPED_JUMP] = BUSTER_TIER0_SIDE_CONTROL | BUSTER_TIER0_SIDE_TRANSFER,
    [BUSTER_TYPED_JUMP_VALUE] = BUSTER_TIER0_SIDE_CONTROL | BUSTER_TIER0_SIDE_TRANSFER,
    [BUSTER_TYPED_RETURN] = BUSTER_TIER0_SIDE_TRANSFER | BUSTER_TIER0_SIDE_RETURN,
    [BUSTER_TYPED_JUMP_INDIRECT] = BUSTER_TIER0_SIDE_TRANSFER,
};

// Masks of classes, a bit per class: every class but the vectors' and the masks' (which the vector path leaves to the
// scalar validator), every one with a value, those without the memory classes, the integers, the widths arithmetic
// takes (4 bytes and more), those division takes (no 128-bit integers), remainder's and the bitwise operations'
// (integers, and the 128-bit ones but for remainder), NOT's, PTR_ADD's index's, and single classes.
#define BUSTER_TIER0_CLASSES_ALL 0x3fff
#define BUSTER_TIER0_CLASSES_VALUES 0x3ffe
#define BUSTER_TIER0_CLASSES_SCALARS 0x07fe
#define BUSTER_TIER0_CLASSES_INTEGERS 0x01fe
#define BUSTER_TIER0_CLASSES_ARITHMETIC 0x3fe0
#define BUSTER_TIER0_CLASSES_DIVISION 0x0fe0
#define BUSTER_TIER0_CLASSES_REMAINDER 0x01e0
#define BUSTER_TIER0_CLASSES_BITWISE 0x31e0
#define BUSTER_TIER0_CLASSES_NOT 0x31fe
#define BUSTER_TIER0_CLASSES_WIDE_INTEGERS 0x0180
#define BUSTER_TIER0_CLASSES_NO_INT128 0x0ffe
#define BUSTER_TIER0_CLASS(class) (1u << (class))
_Static_assert(BUSTER_TYPED_CLASS_VECTOR == 14 && BUSTER_TYPED_CLASS_F80 == 11 && BUSTER_TYPED_CLASS_I128 == 12 && BUSTER_TYPED_CLASS_U128 == 13,
               "the vector path's masks of classes");

// The tables of 16-bit masks of classes below, each as two tables of bytes for vpermb (its masks' low bytes, and their
// high bytes), from one list of entries.
#define BUSTER_TIER0_LOW_BYTE(index, mask) [index] = (uint8_t)((mask) & 0xff),
#define BUSTER_TIER0_HIGH_BYTE(index, mask) [index] = (uint8_t)((mask) >> 8),

// Per kind, the classes an entry may have (the function's tables restrict CALL's and RETURN's further, and a function
// without labels takes no JUMP_INDIRECT); an unknown kind's, NONE's and X86's none.
#define BUSTER_TIER0_SCAN_OWN(entry)                                                                                   \
    entry(BUSTER_TYPED_CONST, BUSTER_TIER0_CLASSES_VALUES)                                                             \
    entry(BUSTER_TYPED_LOCAL, BUSTER_TIER0_CLASSES_VALUES)                                                             \
    entry(BUSTER_TYPED_LOCAL_ADDRESS, BUSTER_TIER0_CLASS(BUSTER_TYPED_CLASS_U64))                                      \
    entry(BUSTER_TYPED_GLOBAL, BUSTER_TIER0_CLASSES_SCALARS)                                                           \
    entry(BUSTER_TYPED_GLOBAL_ADDRESS, BUSTER_TIER0_CLASS(BUSTER_TYPED_CLASS_U64))                                     \
    entry(BUSTER_TYPED_DUP, BUSTER_TIER0_CLASSES_VALUES)                                                               \
    entry(BUSTER_TYPED_NEG, BUSTER_TIER0_CLASSES_VALUES)                                                               \
    entry(BUSTER_TYPED_NOT, BUSTER_TIER0_CLASSES_NOT)                                                                  \
    entry(BUSTER_TYPED_CONVERT, BUSTER_TIER0_CLASSES_VALUES)                                                           \
    entry(BUSTER_TYPED_LOAD, BUSTER_TIER0_CLASSES_VALUES)                                                              \
    entry(BUSTER_TYPED_ADD, BUSTER_TIER0_CLASSES_ARITHMETIC)                                                           \
    entry(BUSTER_TYPED_SUB, BUSTER_TIER0_CLASSES_ARITHMETIC)                                                           \
    entry(BUSTER_TYPED_MUL, BUSTER_TIER0_CLASSES_ARITHMETIC)                                                           \
    entry(BUSTER_TYPED_DIV, BUSTER_TIER0_CLASSES_DIVISION)                                                             \
    entry(BUSTER_TYPED_MOD, BUSTER_TIER0_CLASSES_REMAINDER)                                                            \
    entry(BUSTER_TYPED_AND, BUSTER_TIER0_CLASSES_BITWISE)                                                              \
    entry(BUSTER_TYPED_OR, BUSTER_TIER0_CLASSES_BITWISE)                                                               \
    entry(BUSTER_TYPED_XOR, BUSTER_TIER0_CLASSES_BITWISE)                                                              \
    entry(BUSTER_TYPED_SHL, BUSTER_TIER0_CLASSES_BITWISE)                                                              \
    entry(BUSTER_TYPED_SHR, BUSTER_TIER0_CLASSES_BITWISE)                                                              \
    entry(BUSTER_TYPED_PTR_ADD, BUSTER_TIER0_CLASS(BUSTER_TYPED_CLASS_U64))                                            \
    entry(BUSTER_TYPED_EQ, BUSTER_TIER0_CLASS(BUSTER_TYPED_CLASS_I32))                                                 \
    entry(BUSTER_TYPED_NE, BUSTER_TIER0_CLASS(BUSTER_TYPED_CLASS_I32))                                                 \
    entry(BUSTER_TYPED_LT, BUSTER_TIER0_CLASS(BUSTER_TYPED_CLASS_I32))                                                 \
    entry(BUSTER_TYPED_LE, BUSTER_TIER0_CLASS(BUSTER_TYPED_CLASS_I32))                                                 \
    entry(BUSTER_TYPED_GT, BUSTER_TIER0_CLASS(BUSTER_TYPED_CLASS_I32))                                                 \
    entry(BUSTER_TYPED_GE, BUSTER_TIER0_CLASS(BUSTER_TYPED_CLASS_I32))                                                 \
    entry(BUSTER_TYPED_STORE, BUSTER_TIER0_CLASSES_VALUES)                                                             \
    entry(BUSTER_TYPED_SET, BUSTER_TIER0_CLASSES_VALUES)                                                               \
    entry(BUSTER_TYPED_STORE_LOCAL, BUSTER_TIER0_CLASSES_VALUES)                                                       \
    entry(BUSTER_TYPED_SET_LOCAL, BUSTER_TIER0_CLASSES_VALUES)                                                         \
    entry(BUSTER_TYPED_STORE_GLOBAL, BUSTER_TIER0_CLASSES_SCALARS)                                                     \
    entry(BUSTER_TYPED_SET_GLOBAL, BUSTER_TIER0_CLASSES_SCALARS)                                                       \
    entry(BUSTER_TYPED_CALL, BUSTER_TIER0_CLASSES_ALL)                                                                 \
    entry(BUSTER_TYPED_DISCARD, BUSTER_TIER0_CLASSES_VALUES)                                                           \
    entry(BUSTER_TYPED_BRANCH_FALSE, BUSTER_TIER0_CLASSES_INTEGERS)                                                    \
    entry(BUSTER_TYPED_BRANCH_TRUE, BUSTER_TIER0_CLASSES_INTEGERS)                                                     \
    entry(BUSTER_TYPED_JUMP, BUSTER_TIER0_CLASSES_ALL)                                                                 \
    entry(BUSTER_TYPED_JUMP_VALUE, BUSTER_TIER0_CLASSES_VALUES)                                                        \
    entry(BUSTER_TYPED_RETURN, BUSTER_TIER0_CLASSES_ALL)                                                               \
    entry(BUSTER_TYPED_COPY, BUSTER_TIER0_CLASS(BUSTER_TYPED_CLASS_VOID))                                              \
    entry(BUSTER_TYPED_ALLOCA, BUSTER_TIER0_CLASS(BUSTER_TYPED_CLASS_U64))                                             \
    entry(BUSTER_TYPED_STACK_SAVE, BUSTER_TIER0_CLASS(BUSTER_TYPED_CLASS_U64))                                         \
    entry(BUSTER_TYPED_STACK_RESTORE, BUSTER_TIER0_CLASS(BUSTER_TYPED_CLASS_U64))                                      \
    entry(BUSTER_TYPED_JUMP_INDIRECT, BUSTER_TIER0_CLASS(BUSTER_TYPED_CLASS_U64))                                      \
    entry(BUSTER_TYPED_FRAME_ADDRESS, BUSTER_TIER0_CLASS(BUSTER_TYPED_CLASS_U64))
static const uint8_t tier0_scan_own_low[BUSTER_TYPED_KIND_LIMIT] __attribute__((aligned(64))) = { BUSTER_TIER0_SCAN_OWN(BUSTER_TIER0_LOW_BYTE) };
static const uint8_t tier0_scan_own_high[BUSTER_TYPED_KIND_LIMIT] __attribute__((aligned(64))) = { BUSTER_TIER0_SCAN_OWN(BUSTER_TIER0_HIGH_BYTE) };

// Per kind, the classes its top operand may have, besides TOP_SELF's, COMPARE's and CONVERT's.
#define BUSTER_TIER0_SCAN_TOP(entry)                                                                                   \
    entry(BUSTER_TYPED_LOAD, BUSTER_TIER0_CLASS(BUSTER_TYPED_CLASS_U64))                                               \
    entry(BUSTER_TYPED_SHL, BUSTER_TIER0_CLASSES_INTEGERS)                                                             \
    entry(BUSTER_TYPED_SHR, BUSTER_TIER0_CLASSES_INTEGERS)                                                             \
    entry(BUSTER_TYPED_PTR_ADD, BUSTER_TIER0_CLASSES_WIDE_INTEGERS)                                                    \
    entry(BUSTER_TYPED_EQ, BUSTER_TIER0_CLASSES_VALUES)                                                                \
    entry(BUSTER_TYPED_NE, BUSTER_TIER0_CLASSES_VALUES)                                                                \
    entry(BUSTER_TYPED_LT, BUSTER_TIER0_CLASSES_VALUES)                                                                \
    entry(BUSTER_TYPED_LE, BUSTER_TIER0_CLASSES_VALUES)                                                                \
    entry(BUSTER_TYPED_GT, BUSTER_TIER0_CLASSES_VALUES)                                                                \
    entry(BUSTER_TYPED_GE, BUSTER_TIER0_CLASSES_VALUES)                                                                \
    entry(BUSTER_TYPED_COPY, BUSTER_TIER0_CLASS(BUSTER_TYPED_CLASS_U64))                                               \
    entry(BUSTER_TYPED_ALLOCA, BUSTER_TIER0_CLASS(BUSTER_TYPED_CLASS_U64))                                             \
    entry(BUSTER_TYPED_STACK_RESTORE, BUSTER_TIER0_CLASS(BUSTER_TYPED_CLASS_U64))                                      \
    entry(BUSTER_TYPED_JUMP_INDIRECT, BUSTER_TIER0_CLASS(BUSTER_TYPED_CLASS_U64))
static const uint8_t tier0_scan_top_low[BUSTER_TYPED_KIND_LIMIT] __attribute__((aligned(64))) = { BUSTER_TIER0_SCAN_TOP(BUSTER_TIER0_LOW_BYTE) };
static const uint8_t tier0_scan_top_high[BUSTER_TYPED_KIND_LIMIT] __attribute__((aligned(64))) = { BUSTER_TIER0_SCAN_TOP(BUSTER_TIER0_HIGH_BYTE) };

// Per kind, the classes the operand below its top may have, besides SECOND_SELF's and COMPARE's: an address.
#define BUSTER_TIER0_SCAN_SECOND(entry)                                                                                \
    entry(BUSTER_TYPED_PTR_ADD, BUSTER_TIER0_CLASS(BUSTER_TYPED_CLASS_U64))                                            \
    entry(BUSTER_TYPED_STORE, BUSTER_TIER0_CLASS(BUSTER_TYPED_CLASS_U64))                                              \
    entry(BUSTER_TYPED_SET, BUSTER_TIER0_CLASS(BUSTER_TYPED_CLASS_U64))                                                \
    entry(BUSTER_TYPED_COPY, BUSTER_TIER0_CLASS(BUSTER_TYPED_CLASS_U64))
static const uint8_t tier0_scan_second_low[BUSTER_TYPED_KIND_LIMIT] __attribute__((aligned(64))) = { BUSTER_TIER0_SCAN_SECOND(BUSTER_TIER0_LOW_BYTE) };
static const uint8_t tier0_scan_second_high[BUSTER_TYPED_KIND_LIMIT] __attribute__((aligned(64))) = { BUSTER_TIER0_SCAN_SECOND(BUSTER_TIER0_HIGH_BYTE) };

// Per class (the first 16 bytes of 64, for vpermb), the classes CONVERT to it may take: a 128-bit integer only the
// integers, a floating class no 128-bit integer, an integer every class with a value.
#define BUSTER_TIER0_SCAN_CONVERT(entry)                                                                               \
    entry(BUSTER_TYPED_CLASS_I8, BUSTER_TIER0_CLASSES_VALUES)                                                          \
    entry(BUSTER_TYPED_CLASS_U8, BUSTER_TIER0_CLASSES_VALUES)                                                          \
    entry(BUSTER_TYPED_CLASS_I16, BUSTER_TIER0_CLASSES_VALUES)                                                         \
    entry(BUSTER_TYPED_CLASS_U16, BUSTER_TIER0_CLASSES_VALUES)                                                         \
    entry(BUSTER_TYPED_CLASS_I32, BUSTER_TIER0_CLASSES_VALUES)                                                         \
    entry(BUSTER_TYPED_CLASS_U32, BUSTER_TIER0_CLASSES_VALUES)                                                         \
    entry(BUSTER_TYPED_CLASS_I64, BUSTER_TIER0_CLASSES_VALUES)                                                         \
    entry(BUSTER_TYPED_CLASS_U64, BUSTER_TIER0_CLASSES_VALUES)                                                         \
    entry(BUSTER_TYPED_CLASS_F32, BUSTER_TIER0_CLASSES_NO_INT128)                                                      \
    entry(BUSTER_TYPED_CLASS_F64, BUSTER_TIER0_CLASSES_NO_INT128)                                                      \
    entry(BUSTER_TYPED_CLASS_F80, BUSTER_TIER0_CLASSES_NO_INT128)                                                      \
    entry(BUSTER_TYPED_CLASS_I128, BUSTER_TIER0_CLASSES_NOT)                                                           \
    entry(BUSTER_TYPED_CLASS_U128, BUSTER_TIER0_CLASSES_NOT)
static const uint8_t tier0_scan_convert_low[64] __attribute__((aligned(64))) = { BUSTER_TIER0_SCAN_CONVERT(BUSTER_TIER0_LOW_BYTE) };
static const uint8_t tier0_scan_convert_high[64] __attribute__((aligned(64))) = { BUSTER_TIER0_SCAN_CONVERT(BUSTER_TIER0_HIGH_BYTE) };

// The lanes' own indices, 0 to 63.
static const uint8_t tier0_scan_lane_indices[64] __attribute__((aligned(64))) = {
    0,  1,  2,  3,  4,  5,  6,  7,  8,  9,  10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31,
    32, 33, 34, 35, 36, 37, 38, 39, 40, 41, 42, 43, 44, 45, 46, 47, 48, 49, 50, 51, 52, 53, 54, 55, 56, 57, 58, 59, 60, 61, 62, 63,
};

// Whether each lane's class (below 16) is in its 16-bit mask of classes, whose low and high bytes are `low` and `high`.
static __mmask64 tier0_scan_member(__m512i low, __m512i high, __m512i classes)
{
    const __m512i bits = _mm512_set4_epi32((int)0x80402010, 0x08040201, (int)0x80402010, 0x08040201);
    const __m512i row = _mm512_mask_blend_epi8(_mm512_cmpge_epu8_mask(classes, _mm512_set1_epi8(8)), low, high);
    return _mm512_test_epi8_mask(row, _mm512_shuffle_epi8(bits, classes));
}

// For each lane, the nearest lane before it in the block whose floor is at or below `place` (relative to the block's
// start: where the lane's operand is): that lane, or a byte with bit 7 set where there is none (the operand comes from an
// earlier block). `windows[s]` holds each lane's lowest floor over its last 2^s lanes as a key (the floor with its sign
// bit flipped, so that keys order as unsigned bytes, and 0xff before the block): the parser's doubling search
// (parse_previous_smaller8), with masks.
static __m512i tier0_scan_previous(const __m512i* windows, __m512i place)
{
    const __m512i threshold = _mm512_xor_si512(_mm512_add_epi8(place, _mm512_set1_epi8(1)), _mm512_set1_epi8((char)0x80));
    __m512i lane = _mm512_sub_epi8(_mm512_load_si512(tier0_scan_lane_indices), _mm512_set1_epi8(1));
    for (int32_t s = 5; s >= 0; s -= 1)
    {
        const __mmask64 none = _mm512_cmpge_epu8_mask(_mm512_permutexvar_epi8(lane, windows[s]), threshold);
        lane = _mm512_mask_sub_epi8(lane, none, lane, _mm512_set1_epi8((char)(1 << s)));
    }
    return lane;
}

// A byte vector's lanes shifted ahead by `ahead` (lane j holds lane j + ahead), `fill`'s past the last.
static __m512i tier0_shift_ahead(__m512i current, __m512i fill, uint32_t ahead)
{
    const __m512i index = _mm512_add_epi8(_mm512_load_si512(tier0_scan_lane_indices), _mm512_set1_epi8((char)ahead));
    return _mm512_permutex2var_epi8(current, index, fill);
}

// Each lane's lowest floor among the lanes after it in `kept` (127 where there are none): a lane that pushes keeps its
// value on the stack past them where its own floor is lower.
static __m512i tier0_scan_later_floors(__m512i floors, __mmask64 kept)
{
    const __m512i high = _mm512_set1_epi8(127);
    __m512i lowest = _mm512_mask_mov_epi8(high, kept, floors);
    for (uint32_t step = 1; step < 64; step *= 2)
    {
        lowest = _mm512_min_epi8(lowest, tier0_shift_ahead(lowest, high, step));
    }
    return tier0_shift_ahead(lowest, high, 1);
}

// Quarter q of a byte vector, lanes 16q to 16q + 15.
static __m128i tier0_scan_quarter(__m512i bytes, uint32_t q)
{
    return q == 0 ? _mm512_extracti32x4_epi32(bytes, 0) : q == 1 ? _mm512_extracti32x4_epi32(bytes, 1) : q == 2 ? _mm512_extracti32x4_epi32(bytes, 2)
                                                                                                         : _mm512_extracti32x4_epi32(bytes, 3);
}

// The low bytes of four quarters of dwords, as one byte vector.
static __m512i tier0_scan_bytes(const __m512i* words)
{
    const __m256i low = _mm256_inserti128_si256(_mm256_castsi128_si256(_mm512_cvtepi32_epi8(words[0])), _mm512_cvtepi32_epi8(words[1]), 1);
    const __m256i high = _mm256_inserti128_si256(_mm256_castsi128_si256(_mm512_cvtepi32_epi8(words[2])), _mm512_cvtepi32_epi8(words[3]), 1);
    return _mm512_inserti64x4(_mm512_castsi256_si512(low), high, 1);
}

// The words of `table` at the lanes' indices (the values' low dwords, by quarter) in `lanes`, zero elsewhere, by
// quarter: the lookup of a table too large for vpermi2b, of more than 128 locals or calls.
static void tier0_scan_gather(const uint32_t* table, const __m512i* indices, __mmask64 lanes, __m512i* words)
{
    for (uint32_t q = 0; q < 4; q += 1)
    {
        words[q] = _mm512_mask_i32gather_epi32(_mm512_setzero_si512(), (__mmask16)(lanes >> (16 * q)), indices[q], (const void*)table, 4);
    }
}

// The producer of the value `slot` places below the top before a lane at `depth` (1 for the top): the block's lane the
// search found (`found`, below 64, from the block's `first` entry), or the carried stack's, BUSTER_TIER0_SCAN_NONE below
// the stack's bottom.
static uint32_t tier0_scan_producer(uint32_t first, uint32_t found, uint32_t depth, uint32_t slot, const uint32_t* producers)
{
    return found < 64 ? first + found : producers[64 + (int64_t)depth - slot];
}

// The classes LOCAL, STORE_LOCAL and SET_LOCAL may have on local `local` (tier0_validate_scalar's rule: its own class, or
// for an object every class of its size or less; none for an address-only one), and bit 15 where LOCAL_ADDRESS may take
// its address.
static uint32_t tier0_scan_local(const Tier0Function* function, uint32_t local)
{
    const uint32_t flags = function->local_flags[local];
    uint32_t classes = 0;
    if (tier0_is_object(function, local))
    {
        // By the classes' bytes: 16 for all, then 8 (no memory class), 4 (I8 to U32 and F32), 2 and 1.
        const uint32_t size = function->local_sizes[local];
        classes = size >= 16 ? 0x3ffe : size >= 8 ? 0x07fe : size >= 4 ? 0x027e : size >= 2 ? 0x001e : 0x0006;
    }
    else
    {
        classes = function->local_classes[local] < BUSTER_TYPED_CLASS_VECTOR ? BUSTER_TIER0_CLASS(function->local_classes[local]) : 0;
    }
    classes = (flags & BUSTER_TYPED_LOCAL_ADDRESS_ONLY) == 0 ? classes & BUSTER_TIER0_CLASSES_VALUES : 0;
    return classes | ((flags & BUSTER_TYPED_LOCAL_ADDRESS_TAKEN) != 0 ? 0x8000u : 0);
}

// tier0_scan_local's classes of the 64 locals from `first` (below the count), as their low bytes and their high bytes by
// lane (zero past the locals): for vpermi2b, in registers, where a vector load of bytes just stored one at a time would
// stall. It reads no quarter of 16 past the locals: a masked load of memory past an arena's touched pages takes a slow
// path, though it reads none of it.
static void tier0_scan_locals(const Tier0Function* function, uint32_t first, __m512i* low, __m512i* high)
{
    const uint32_t count = function->local_count;
    const __m512i classes = tier0_bytes_at(function->local_classes, first, count);
    const __m512i flags = tier0_bytes_at(function->local_flags, first, count);
    // An object's size, by its classes' bytes (none, 1, 2, 4, 8 and 16 or more), from the optional sizes' column.
    __m512i sizes[4] = { _mm512_setzero_si512(), _mm512_setzero_si512(), _mm512_setzero_si512(), _mm512_setzero_si512() };
    for (uint32_t q = 0; q < 4 && first + 16 * q < count; q += 1)
    {
        const __mmask16 quarter = (__mmask16)(tier0_lanes(first, count) >> (16 * q));
        const uintptr_t at = (uintptr_t)function->local_sizes + ((uintptr_t)first + 16 * q) * sizeof(uint32_t);
        const __m512i size = function->local_sizes != 0 ? _mm512_maskz_loadu_epi32(quarter, (const void*)at) : _mm512_setzero_si512();
        __m512i step = _mm512_setzero_si512();
        static const uint32_t thresholds[5] = { 1, 2, 4, 8, 16 };
        for (uint32_t t = 0; t < 5; t += 1)
        {
            step = _mm512_mask_add_epi32(step, _mm512_cmpge_epu32_mask(size, _mm512_set1_epi32((int)thresholds[t])), step, _mm512_set1_epi32(1));
        }
        sizes[q] = step;
    }
    const __m512i size = tier0_scan_bytes(sizes);
    // By size: 16 bytes or more, every class; 8, all but the memory classes; 4, I8 to U32 and F32; 2 and 1.
    const __m512i object_low = _mm512_set_epi64(0, 0, 0, 0, 0, 0, 0, 0x0000fefe7e1e0600ll);
    const __m512i object_high = _mm512_set_epi64(0, 0, 0, 0, 0, 0, 0, 0x00003f0702000000ll);
    const __m512i bits = _mm512_set4_epi32((int)0x80402010, 0x08040201, (int)0x80402010, 0x08040201);
    const __m512i bit = _mm512_shuffle_epi8(bits, classes);
    const __mmask64 objects = _mm512_test_epi8_mask(size, size);
    const __mmask64 high_classes = _mm512_cmpge_epu8_mask(classes, _mm512_set1_epi8(8));
    __m512i classes_low = _mm512_mask_blend_epi8(objects, _mm512_maskz_mov_epi8(~high_classes, bit), _mm512_permutexvar_epi8(size, object_low));
    __m512i classes_high = _mm512_mask_blend_epi8(objects, _mm512_maskz_mov_epi8(high_classes, bit), _mm512_permutexvar_epi8(size, object_high));
    // None for an address-only local, every one with a value (no VOID, no vector), and LOCAL_ADDRESS's bit where its
    // address is taken.
    const __mmask64 usable = _mm512_testn_epi8_mask(flags, _mm512_set1_epi8(BUSTER_TYPED_LOCAL_ADDRESS_ONLY));
    classes_low = _mm512_and_si512(_mm512_maskz_mov_epi8(usable, classes_low), _mm512_set1_epi8((char)(BUSTER_TIER0_CLASSES_VALUES & 0xff)));
    classes_high = _mm512_and_si512(_mm512_maskz_mov_epi8(usable, classes_high), _mm512_set1_epi8((char)(BUSTER_TIER0_CLASSES_VALUES >> 8)));
    const __mmask64 taken = _mm512_test_epi8_mask(flags, _mm512_set1_epi8(BUSTER_TYPED_LOCAL_ADDRESS_TAKEN));
    *low = classes_low;
    *high = _mm512_or_si512(classes_high, _mm512_maskz_mov_epi8(taken, _mm512_set1_epi8((char)0x80)));
}

// The classes a CALL may have by each of 8 calls' results (AbiCall.result, a qword a lane), tier0_validate_scalar's
// rules (tier0_x87_parts, tier0_x87_result_valid): with its result in x87 registers, F80 where it is a long double's value
// in st0 and none otherwise; with any other result, every class but a 128-bit integer's and F80.
static __m512i tier0_scan_results(__m512i results)
{
    const __m512i byte = _mm512_set1_epi64(0xff);
    const __m512i none = _mm512_set1_epi64(BUSTER_ABI_REGISTER_NONE);
    _Static_assert(offsetof(AbiReturn, kind) == 0 && offsetof(AbiReturn, flags) == 1 && offsetof(AbiReturn, part_bytes) == 2 && offsetof(AbiReturn, registers) == 3 &&
                       BUSTER_ABI_RESULT_PARTS == 4,
                   "a result's fields in its qword");
    const __mmask8 x87 = _mm512_cmpeq_epi64_mask(_mm512_and_si512(results, byte), _mm512_set1_epi64(BUSTER_ABI_RESULT_REGISTERS)) &
                         _mm512_cmpeq_epi64_mask(_mm512_and_si512(_mm512_srli_epi64(results, 24), byte), _mm512_set1_epi64(BUSTER_ABI_REGISTER_X87));
    const __mmask8 single = _mm512_cmpeq_epi64_mask(_mm512_and_si512(_mm512_srli_epi64(results, 32), byte), none) &
                            _mm512_cmpeq_epi64_mask(_mm512_and_si512(_mm512_srli_epi64(results, 40), byte), none) &
                            _mm512_cmpeq_epi64_mask(_mm512_and_si512(_mm512_srli_epi64(results, 48), byte), none) &
                            _mm512_cmpeq_epi64_mask(_mm512_and_si512(_mm512_srli_epi64(results, 16), byte), _mm512_set1_epi64(16)) &
                            _mm512_testn_epi64_mask(results, _mm512_set1_epi64((int64_t)BUSTER_ABI_FLAG_HIGH << 8));
    const __m512i others = _mm512_set1_epi64(BUSTER_TIER0_CLASSES_ALL & ~(BUSTER_TIER0_CLASS(BUSTER_TYPED_CLASS_I128) | BUSTER_TIER0_CLASS(BUSTER_TYPED_CLASS_U128) |
                                                                          BUSTER_TIER0_CLASS(BUSTER_TYPED_CLASS_F80)));
    return _mm512_mask_mov_epi64(others, x87, _mm512_maskz_mov_epi64(single, _mm512_set1_epi64(BUSTER_TIER0_CLASS(BUSTER_TYPED_CLASS_F80))));
}

// Both qwords of each of the calls from `first` in `lanes` (up to 16), by qword lane, 8 calls a vector: `areas` (each
// call's first: its area's bytes and alignment) and `results` (AbiCall.result), zero past the calls; four calls a load, of
// the loads that hold calls alone.
static void tier0_scan_call_qwords(const AbiCall* calls, uint32_t first, __mmask16 lanes, __m512i* areas, __m512i* results)
{
    _Static_assert(sizeof(AbiCall) == 16 && offsetof(AbiCall, stack_bytes) == 0 && offsetof(AbiCall, stack_alignment_log2) == 4 && offsetof(AbiCall, result) == 8,
                   "a call's area and result in its qwords");
    __m512i parts[4];
    for (uint32_t z = 0; z < 4; z += 1)
    {
        const uint32_t held = ((uint32_t)lanes >> (4 * z)) & 0xf;
        const __mmask8 qwords = (__mmask8)(_pdep_u32(held, 0x55) * 3);
        parts[z] = held != 0 ? _mm512_maskz_loadu_epi64(qwords, (const void*)((uintptr_t)calls + ((uintptr_t)first + 4 * z) * sizeof(AbiCall))) : _mm512_setzero_si512();
    }
    const __m512i even = _mm512_setr_epi64(0, 2, 4, 6, 8, 10, 12, 14);
    const __m512i odd = _mm512_setr_epi64(1, 3, 5, 7, 9, 11, 13, 15);
    areas[0] = _mm512_permutex2var_epi64(parts[0], even, parts[1]);
    areas[1] = _mm512_permutex2var_epi64(parts[2], even, parts[3]);
    results[0] = _mm512_permutex2var_epi64(parts[0], odd, parts[1]);
    results[1] = _mm512_permutex2var_epi64(parts[2], odd, parts[3]);
}

// 16 calls from `first` by dword lane (zero past the calls), tier0_scan_call_words' reading of them.
typedef struct Tier0ScanCallQuarter Tier0ScanCallQuarter;
struct Tier0ScanCallQuarter
{
    __m512i words;
    __m512i bases;
    __m512i firsts;
    __m512i counts;
    // The calls that break their own rules (tier0_calls_valid's): more arguments than BUSTER_TIER0_MAX_CALL_ARGUMENTS, an
    // area aligned past 2^30, a result through a hidden pointer with no object to take it, a result object's rules
    // (tier0_scan_result_objects) or the AVX-512 OpenCL convention's.
    __mmask16 refused;
    __mmask16 lanes;
};

// The calls among 16 with a result object (`taken`) that break its rules (tier0_call_valid's), or whose result the
// lanes don't decide, which leaves the function to the scalar validator. The object is a local with bytes (its size by
// a gather of the calls that name a local), or the function's own hidden pointer's target (BUSTER_TIER0_RESULT_HIDDEN,
// #2684) for a result through a hidden pointer in a function whose own goes through one. A result in registers stores
// its parts' bytes into the object, which has room for them: eightbytes in one or two of the result registers (8 or 16
// bytes), long doubles in st0, or st0 and st1 (16 or 32), or a vector of 16, 32 or 64 bytes whole in xmm0 or xmm1, or
// split across xmm0 and xmm1 or xmm0 to xmm3 (tier0_vector_result_parts), each part its bytes. `results` are the calls'
// AbiReturn qwords.
static __attribute__((noinline)) __mmask16 tier0_scan_result_objects(const Tier0Function* function, __m512i objects, __mmask16 taken, const __m512i* results)
{
    _Static_assert(offsetof(AbiReturn, kind) == 0 && offsetof(AbiReturn, flags) == 1 && offsetof(AbiReturn, part_bytes) == 2 && offsetof(AbiReturn, registers) == 3 &&
                       BUSTER_ABI_RESULT_PARTS == 4,
                   "a result's fields in its qword");
    const __m512i zero = _mm512_setzero_si512();
    const __m512i one = _mm512_set1_epi32(1);
    const __m512i byte = _mm512_set1_epi32(0xff);
    const __m512i none = _mm512_set1_epi32(BUSTER_ABI_REGISTER_NONE);
    const __m512i vector_bit = _mm512_set1_epi32(BUSTER_ABI_REGISTER_VECTOR);
    // Each result's kind, flags, part bytes and first register, and its other registers (and what its callee pops).
    const __m512i low = _mm512_inserti64x4(_mm512_castsi256_si512(_mm512_cvtepi64_epi32(results[0])), _mm512_cvtepi64_epi32(results[1]), 1);
    const __m512i high = _mm512_inserti64x4(_mm512_castsi256_si512(_mm512_cvtepi64_epi32(_mm512_srli_epi64(results[0], 32))), _mm512_cvtepi64_epi32(_mm512_srli_epi64(results[1], 32)), 1);
    const __m512i kinds = _mm512_and_si512(low, byte);
    const __mmask16 hidden = _mm512_cmpeq_epi32_mask(objects, _mm512_set1_epi32((int)BUSTER_TIER0_RESULT_HIDDEN));
    const __m512i locals = _mm512_sub_epi32(objects, one);
    // The hidden object's number is past every local's.
    const __mmask16 named = taken & _mm512_cmplt_epu32_mask(locals, _mm512_set1_epi32((int)function->local_count));
    const __m512i sizes = function->local_sizes != 0 ? _mm512_mask_i32gather_epi32(zero, named, locals, (const void*)function->local_sizes, sizeof(uint32_t)) : zero;
    const __mmask16 object = named & _mm512_test_epi32_mask(sizes, sizes);
    const __mmask16 memory = _mm512_cmpeq_epi32_mask(kinds, _mm512_set1_epi32(BUSTER_ABI_RESULT_MEMORY));
    const __mmask16 ignored = _mm512_cmpeq_epi32_mask(kinds, _mm512_set1_epi32(BUSTER_ABI_RESULT_IGNORE));
    const __mmask16 in_registers = _mm512_cmpeq_epi32_mask(kinds, _mm512_set1_epi32(BUSTER_ABI_RESULT_REGISTERS));
    const __m512i first = _mm512_srli_epi32(low, 24);
    const __m512i second = _mm512_and_si512(high, byte);
    const __mmask16 alone = _mm512_cmpeq_epi32_mask(second, none);
    const __mmask16 two_at_most = _mm512_cmpeq_epi32_mask(_mm512_and_si512(high, _mm512_set1_epi32(0x00ffff00)), _mm512_set1_epi32(0x00ffff00));
    // Each register's bit among the result registers (tier0_register_bit).
    const __mmask16 first_vector = _mm512_test_epi32_mask(first, vector_bit);
    const __mmask16 second_vector = _mm512_test_epi32_mask(second, vector_bit);
    const __m512i first_number = _mm512_mask_add_epi32(first, first_vector, _mm512_and_si512(first, _mm512_set1_epi32(0x1f)), _mm512_set1_epi32(BUSTER_TIER0_XMM(0)));
    const __m512i second_number = _mm512_mask_add_epi32(second, second_vector, _mm512_and_si512(second, _mm512_set1_epi32(0x1f)), _mm512_set1_epi32(BUSTER_TIER0_XMM(0)));
    const __m512i allowed = _mm512_set1_epi32((int)BUSTER_TIER0_RESULT_REGISTERS);
    const __m512i first_bit = _mm512_maskz_and_epi32(_mm512_cmplt_epu32_mask(_mm512_andnot_si512(vector_bit, first), _mm512_set1_epi32(16)), _mm512_sllv_epi32(one, first_number), allowed);
    const __m512i second_bit = _mm512_maskz_and_epi32(_mm512_cmplt_epu32_mask(_mm512_andnot_si512(vector_bit, second), _mm512_set1_epi32(16)), _mm512_sllv_epi32(one, second_number), allowed);
    // Eightbytes: no flags, parts of 8 bytes, in a result register, or in two of them.
    const __mmask16 eightbytes = _mm512_cmpeq_epi32_mask(_mm512_and_si512(low, _mm512_set1_epi32(0x00ffff00)), _mm512_set1_epi32(8 << 16)) & two_at_most &
                                 _mm512_test_epi32_mask(first_bit, first_bit) & (alone | (_mm512_test_epi32_mask(second_bit, second_bit) & _mm512_cmpneq_epi32_mask(first_bit, second_bit)));
    // Long doubles: no flags, parts of 16 bytes, in st0, or in st0 and st1.
    const __mmask16 x87 = _mm512_cmpeq_epi32_mask(_mm512_and_si512(low, _mm512_set1_epi32((int)0xffffff00)), _mm512_set1_epi32((BUSTER_ABI_REGISTER_X87 << 24) | (16 << 16))) & two_at_most &
                          (alone | _mm512_cmpeq_epi32_mask(second, _mm512_set1_epi32(BUSTER_ABI_REGISTER_X87 | 1)));
    // A vector: no flags, parts of 16, 32 or 64 bytes, in a vector result register whole, or split across xmm0 and
    // xmm1, or xmm0 to xmm3.
    const __m512i part_bytes = _mm512_and_si512(_mm512_srli_epi32(low, 16), byte);
    const __mmask16 vector_parts = _mm512_testn_epi32_mask(low, _mm512_set1_epi32(0xff00)) &
                                   (_mm512_cmpeq_epi32_mask(part_bytes, _mm512_set1_epi32(16)) | _mm512_cmpeq_epi32_mask(part_bytes, _mm512_set1_epi32(32)) |
                                    _mm512_cmpeq_epi32_mask(part_bytes, _mm512_set1_epi32(64)));
    const __m512i others = _mm512_and_si512(high, _mm512_set1_epi32(0x00ffffff));
    const __mmask16 from_xmm0 = _mm512_cmpeq_epi32_mask(first, vector_bit);
    const __mmask16 whole = vector_parts & two_at_most & alone & first_vector & _mm512_test_epi32_mask(first_bit, first_bit);
    const __mmask16 halves = vector_parts & from_xmm0 &
                             _mm512_cmpeq_epi32_mask(others, _mm512_set1_epi32((BUSTER_ABI_REGISTER_VECTOR | 1) | BUSTER_ABI_REGISTER_NONE << 8 | BUSTER_ABI_REGISTER_NONE << 16));
    const __mmask16 quarters = vector_parts & from_xmm0 &
                               _mm512_cmpeq_epi32_mask(others, _mm512_set1_epi32((BUSTER_ABI_REGISTER_VECTOR | 1) | (BUSTER_ABI_REGISTER_VECTOR | 2) << 8 | (BUSTER_ABI_REGISTER_VECTOR | 3) << 16));
    // The bytes the call stores (tier0_result_extent), within the object's rounded up to 8: more than the extent less 8.
    const __m512i parts = _mm512_mask_blend_epi32(alone, _mm512_set1_epi32(16), _mm512_set1_epi32(8));
    __m512i extent = _mm512_mask_slli_epi32(parts, x87, parts, 1);
    extent = _mm512_mask_mov_epi32(extent, whole, part_bytes);
    extent = _mm512_mask_slli_epi32(extent, halves, part_bytes, 1);
    extent = _mm512_mask_slli_epi32(extent, quarters, part_bytes, 2);
    const __mmask16 stored = in_registers & (eightbytes | x87 | whole | halves | quarters) & _mm512_cmpgt_epu32_mask(sizes, _mm512_sub_epi32(extent, _mm512_set1_epi32(8)));
    // The function's own result through a hidden pointer has no size and has the pointer's parameter (tier0_scan_frame_valid).
    const bool own = function->result.kind == BUSTER_ABI_RESULT_MEMORY && function->hidden_size != 0 && function->hidden_alignment <= BUSTER_TIER0_MAX_OBJECT_ALIGNMENT_LOG2;
    return taken & (__mmask16)~((object & (memory | ignored | stored)) | (hidden & memory & (own ? 0xffffu : 0u)));
}

// The words of the 16 calls from `first` (below the count), by dword lane (zero past the calls): each call's operands
// (its arguments, and an indirect call's callee) in bits 0 to 7, the classes a CALL of it may have in bits 8 to 23
// (VOID alone where an object takes its result, tier0_scan_results' otherwise) and whether it is indirect in bit 24; its
// base, where its operands' classes start in the arguments' column: its first argument's, one before for an indirect
// call, whose first operand, its callee, the column doesn't hold; its first argument and its count. It reads no call
// past the count.
static Tier0ScanCallQuarter tier0_scan_call_words(const Tier0Function* function, uint32_t first)
{
    Tier0ScanCallQuarter quarter;
    const __mmask16 lanes = (__mmask16)tier0_lanes(first, function->call_count);
    const __m512i one = _mm512_set1_epi32(1);
    const __m512i counts = _mm512_maskz_loadu_epi32(lanes, (const void*)((uintptr_t)function->call_argument_counts + (uintptr_t)first * sizeof(uint32_t)));
    const __m512i targets = _mm512_maskz_loadu_epi32(lanes, (const void*)((uintptr_t)function->call_targets + (uintptr_t)first * sizeof(SymbolId)));
    const __m512i firsts = _mm512_maskz_loadu_epi32(lanes, (const void*)((uintptr_t)function->call_first + (uintptr_t)first * sizeof(uint32_t)));
    _Static_assert(sizeof(SymbolId) == 4, "a call's target is a dword");
    const __mmask16 indirect = lanes & _mm512_testn_epi32_mask(targets, targets);
    __m512i areas[2];
    __m512i halves[2];
    tier0_scan_call_qwords(function->calls, first, lanes, areas, halves);
    __m512i results = _mm512_inserti64x4(_mm512_castsi256_si512(_mm512_cvtepi64_epi32(tier0_scan_results(halves[0]))), _mm512_cvtepi64_epi32(tier0_scan_results(halves[1])), 1);
    __m512i objects = _mm512_setzero_si512();
    __mmask16 taken = 0;
    if (function->call_result_objects != 0)
    {
        objects = _mm512_maskz_loadu_epi32(lanes, (const void*)((uintptr_t)function->call_result_objects + (uintptr_t)first * sizeof(uint32_t)));
        taken = _mm512_test_epi32_mask(objects, objects);
        results = _mm512_mask_mov_epi32(results, taken, _mm512_set1_epi32(BUSTER_TIER0_CLASS(BUSTER_TYPED_CLASS_VOID)));
    }
    // Each call's alignment and result kind, from its two qwords' low bytes (the alignment's byte shifted down first).
    const __m512i alignments = _mm512_inserti64x4(_mm512_castsi256_si512(_mm512_cvtepi64_epi32(_mm512_srli_epi64(areas[0], 32))), _mm512_cvtepi64_epi32(_mm512_srli_epi64(areas[1], 32)), 1);
    const __m512i kinds = _mm512_inserti64x4(_mm512_castsi256_si512(_mm512_cvtepi64_epi32(halves[0])), _mm512_cvtepi64_epi32(halves[1]), 1);
    const __m512i byte = _mm512_set1_epi32(0xff);
    quarter.refused = lanes & (_mm512_cmpgt_epu32_mask(counts, _mm512_set1_epi32(BUSTER_TIER0_MAX_CALL_ARGUMENTS)) |
                               _mm512_cmpgt_epu32_mask(_mm512_and_si512(alignments, byte), _mm512_set1_epi32(BUSTER_TIER0_MAX_OBJECT_ALIGNMENT_LOG2)) |
                               (_mm512_cmpeq_epi32_mask(_mm512_and_si512(kinds, byte), _mm512_set1_epi32(BUSTER_ABI_RESULT_MEMORY)) & ~taken));
    if (taken != 0)
    {
        quarter.refused |= tier0_scan_result_objects(function, objects, taken, halves);
    }
    // A call by the AVX-512 OpenCL convention (#3880's): one of the function's, of a callee, not an asm body's row.
    if (__builtin_expect(function->call_avx512_ocl != 0, 0))
    {
        const __m512i conventions = _mm512_maskz_loadu_epi32(lanes, (const void*)((uintptr_t)function->call_avx512_ocl + (uintptr_t)first * sizeof(uint32_t)));
        const __m512i bodies = function->call_asm != 0 ? _mm512_maskz_loadu_epi32(lanes, (const void*)((uintptr_t)function->call_asm + (uintptr_t)first * sizeof(uint32_t))) : _mm512_setzero_si512();
        quarter.refused |= _mm512_test_epi32_mask(conventions, conventions) &
                           (_mm512_test_epi32_mask(bodies, bodies) | _mm512_cmpgt_epu32_mask(conventions, _mm512_set1_epi32((int)function->call_avx512_ocl_count)));
    }
    const __m512i popped = _mm512_inserti64x4(_mm512_castsi256_si512(_mm512_cvtepi64_epi32(_mm512_srli_epi64(halves[0], 56))),
                                            _mm512_cvtepi64_epi32(_mm512_srli_epi64(halves[1], 56)), 1);
    const __mmask16 asynchronous = lanes & _mm512_test_epi32_mask(popped, popped);
    if (asynchronous != 0)
    {
        const __m512i bytes = _mm512_inserti64x4(_mm512_castsi256_si512(_mm512_cvtepi64_epi32(areas[0])), _mm512_cvtepi64_epi32(areas[1]), 1);
        const __m512i slots = _mm512_or_si512(_mm512_srli_epi32(_mm512_add_epi32(bytes, _mm512_set1_epi32(BUSTER_ABI_SLOT_BYTES - 1)), BUSTER_ABI_SLOT_LOG2), one);
        const __mmask16 variadic = _mm_test_epi8_mask(_mm_maskz_loadu_epi8(lanes, function->call_variadic + first), _mm_set1_epi8(1));
        const __mmask16 tail = function->call_tails != 0 ? _mm_test_epi8_mask(_mm_maskz_loadu_epi8(lanes, function->call_tails + first), _mm_set1_epi8(-1)) : 0;
        const __mmask16 different_pop = tail & _mm512_cmpneq_epi32_mask(popped, _mm512_set1_epi32(function->result.callee_pop_slots));
        const bool kept = function->asynchronous_calls && (function->context_call_registers & BUSTER_TIER0_CONTEXT_REGISTERS) == BUSTER_TIER0_CONTEXT_REGISTERS;
        quarter.refused |= asynchronous & (kept ? _mm512_cmpneq_epi32_mask(popped, slots) | variadic | different_pop : 0xffffu);
    }
    const __m512i operands = _mm512_mask_add_epi32(counts, indirect, counts, one);
    const __m512i words = _mm512_or_si512(_mm512_or_si512(operands, _mm512_slli_epi32(results, 8)), _mm512_maskz_mov_epi32(indirect, _mm512_set1_epi32(1 << 24)));
    quarter.words = _mm512_maskz_mov_epi32(lanes, words);
    quarter.bases = _mm512_mask_sub_epi32(firsts, indirect, firsts, one);
    quarter.firsts = firsts;
    quarter.counts = counts;
    quarter.lanes = lanes;
    return quarter;
}

// The 64 calls from `first` (below the count) by byte lane, from their words (tier0_scan_call_words), for vpermi2b: their
// operands, the low and high bytes of the classes a CALL of each may have, whether each is indirect (0xff) and the low
// bytes of their bases (where the function has 128 arguments or fewer, the whole base).
typedef struct Tier0ScanCalls Tier0ScanCalls;
struct Tier0ScanCalls
{
    __m512i operands;
    __m512i results_low;
    __m512i results_high;
    __m512i indirect;
    __m512i bases;
};

// The tables of 64 calls from the four quarters of their words and bases (zero past the calls).
static Tier0ScanCalls tier0_scan_calls(const __m512i* words, const __m512i* bases)
{
    __m512i shifted[4];
    Tier0ScanCalls calls;
    calls.operands = tier0_scan_bytes(words);
    calls.bases = tier0_scan_bytes(bases);
    for (uint32_t q = 0; q < 4; q += 1)
    {
        shifted[q] = _mm512_srli_epi32(words[q], 8);
    }
    calls.results_low = tier0_scan_bytes(shifted);
    for (uint32_t q = 0; q < 4; q += 1)
    {
        shifted[q] = _mm512_srli_epi32(words[q], 16);
    }
    calls.results_high = tier0_scan_bytes(shifted);
    for (uint32_t q = 0; q < 4; q += 1)
    {
        shifted[q] = _mm512_srli_epi32(words[q], 24);
    }
    calls.indirect = _mm512_movm_epi8(_mm512_test_epi8_mask(tier0_scan_bytes(shifted), tier0_scan_bytes(shifted)));
    return calls;
}

// The classes call `call`'s operands must have on the stack, from the first pushed (an indirect call's callee, U64, then
// its arguments), by lane, and their count, into `count`.
static __m512i tier0_scan_call_operands(const Tier0Function* function, uint32_t call, uint32_t* count)
{
    const uint32_t arguments = function->call_argument_counts[call];
    const bool indirect = function->call_targets[call] == 0;
    const uintptr_t classes = (uintptr_t)function->argument_classes + function->call_first[call];
    const __m512i given = _mm512_maskz_loadu_epi8(_bzhi_u64(~0ull, arguments), (const void*)classes);
    *count = arguments + (indirect ? 1 : 0);
    return _mm512_mask_blend_epi8(indirect ? ~(__mmask64)0 : 0, given, tier0_shift_back(given, _mm512_set1_epi8(BUSTER_TYPED_CLASS_U64), 1));
}

// The locals' rules of tier0_frame_input_valid and tier0_validate_tables, 64 at a time: flags of the roles alone, a
// volatile one's address taken (#3310), an address-only local a U64 past the parameters with its address taken and one
// role, a va_list's or, in a function with an incoming variadic area, its register save area's or its overflow area's;
// an object an address-taken VOID one aligned to 2^30 at most, the objects' bytes (each one's rounded up to 16 and,
// aligned past 16, its alignment less 16) within BUSTER_TIER0_MAX_OBJECT_BYTES; any other one of a value's class but a
// memory class's or a vector's.
static bool tier0_scan_locals_valid(const Tier0Function* function)
{
    const uint32_t count = function->local_count;
    const bool incoming = function->incoming_variadic != 0;
    bool valid = !(function->local_sizes != 0 && function->local_alignments == 0);
    __m512i object_bytes = _mm512_setzero_si512();
    for (uint32_t first = 0; valid && first < count; first += 64)
    {
        const __mmask64 lanes = tier0_lanes(first, count);
        const __m512i classes = tier0_bytes_at(function->local_classes, first, count);
        const __m512i flags = tier0_bytes_at(function->local_flags, first, count);
        const __mmask64 parameters = tier0_lanes(first, function->parameter_count);
        const __mmask64 roles = _mm512_test_epi8_mask(flags, _mm512_set1_epi8(BUSTER_TYPED_LOCAL_ADDRESS_ONLY));
        const __mmask64 taken = _mm512_test_epi8_mask(flags, _mm512_set1_epi8(BUSTER_TYPED_LOCAL_ADDRESS_TAKEN));
        const __mmask64 volatiles = _mm512_test_epi8_mask(flags, _mm512_set1_epi8(BUSTER_TYPED_LOCAL_VOLATILE));
        __mmask64 refused = _mm512_test_epi8_mask(flags, _mm512_set1_epi8((char)~(BUSTER_TYPED_LOCAL_ADDRESS_TAKEN | BUSTER_TYPED_LOCAL_ADDRESS_ONLY | BUSTER_TYPED_LOCAL_VOLATILE))) |
                            (volatiles & ~taken);
        // One role: a role's bits and the same less one share none.
        const __m512i role = _mm512_and_si512(flags, _mm512_set1_epi8(BUSTER_TYPED_LOCAL_ADDRESS_ONLY));
        const __mmask64 other_role = incoming ? _mm512_test_epi8_mask(role, _mm512_sub_epi8(role, _mm512_set1_epi8(1))) : _mm512_cmpneq_epi8_mask(role, _mm512_set1_epi8(BUSTER_TYPED_LOCAL_VA_LIST));
        refused |= roles & (other_role | _mm512_cmpneq_epi8_mask(classes, _mm512_set1_epi8(BUSTER_TYPED_CLASS_U64)) | ~taken | parameters);
        // The objects, and their bytes, in 64-bit lanes.
        __mmask64 objects = 0;
        const __m512i alignments = function->local_alignments != 0 ? tier0_bytes_at(function->local_alignments, first, count) : _mm512_setzero_si512();
        for (uint32_t e = 0; function->local_sizes != 0 && e < 8 && first + 8 * e < count; e += 1)
        {
            const __mmask8 eighth = (__mmask8)(lanes >> (8 * e));
            const uintptr_t at = (uintptr_t)function->local_sizes + ((uintptr_t)first + 8 * e) * sizeof(uint32_t);
            const __m512i size = _mm512_cvtepu32_epi64(_mm256_maskz_loadu_epi32(eighth, (const void*)at));
            const __m512i log2 = _mm512_cvtepu8_epi64(_mm512_castsi512_si128(_mm512_permutexvar_epi8(_mm512_add_epi8(_mm512_load_si512(tier0_scan_lane_indices), _mm512_set1_epi8((char)(8 * e))), alignments)));
            const __mmask8 present = _mm512_test_epi64_mask(size, size);
            const __m512i rounded = _mm512_and_si512(_mm512_add_epi64(size, _mm512_set1_epi64(15)), _mm512_set1_epi64(~15ll));
            const __m512i slack = _mm512_maskz_sub_epi64(_mm512_cmpgt_epu64_mask(log2, _mm512_set1_epi64(BUSTER_TIER0_FRAME_ALIGNMENT_LOG2)),
                                                         _mm512_sllv_epi64(_mm512_set1_epi64(1), log2), _mm512_set1_epi64(16));
            object_bytes = _mm512_add_epi64(object_bytes, _mm512_maskz_add_epi64(present, rounded, slack));
            objects |= (__mmask64)present << (8 * e);
        }
        refused |= objects & (_mm512_cmpneq_epi8_mask(classes, _mm512_setzero_si512()) | ~taken |
                              _mm512_cmpgt_epu8_mask(alignments, _mm512_set1_epi8(BUSTER_TIER0_MAX_OBJECT_ALIGNMENT_LOG2)));
        refused |= ~objects & (_mm512_cmpeq_epi8_mask(classes, _mm512_setzero_si512()) | _mm512_cmpgt_epu8_mask(classes, _mm512_set1_epi8(BUSTER_TYPED_CLASS_F64)));
        valid = (refused & lanes) == 0;
    }
    return valid && (uint64_t)_mm512_reduce_add_epi64(object_bytes) <= BUSTER_TIER0_MAX_OBJECT_BYTES;
}

// The calls in their order, 16 at a time: their words and bases (tier0_scan_call_words) into `words` and `bases` where
// they are given (room for call_count + 16 each), and for vpermi2b into `tables` (each half of 64) where there are 128
// calls or fewer; and the calls' own rules (tier0_scan_call_words' `refused`) and their arguments within the column.
static bool tier0_scan_call_pass(const Tier0Function* function, Tier0ScanCalls* tables, uint32_t* words, uint32_t* bases)
{
    const uint32_t call_count = function->call_count;
    const __m512i zero = _mm512_setzero_si512();
    const __m512i arguments = _mm512_set1_epi32((int)function->argument_count);
    __m512i half_words[4] = {
        zero,
        zero,
        zero,
        zero,
    };
    __m512i half_bases[4] = {
        zero,
        zero,
        zero,
        zero,
    };
    bool valid = true;
    for (uint32_t c = 0; valid && c < call_count; c += 16)
    {
        const Tier0ScanCallQuarter quarter = tier0_scan_call_words(function, c);
        const __mmask16 within = _mm512_cmple_epu32_mask(quarter.firsts, arguments) & _mm512_cmple_epu32_mask(quarter.counts, _mm512_sub_epi32(arguments, quarter.firsts));
        valid = (quarter.refused | (quarter.lanes & ~within)) == 0;
        if (words != 0)
        {
            _mm512_storeu_si512((void*)(words + c), quarter.words);
            _mm512_storeu_si512((void*)(bases + c), quarter.bases);
        }
        half_words[(c >> 4) & 3] = quarter.words;
        half_bases[(c >> 4) & 3] = quarter.bases;
        if (call_count <= 128 && (((c >> 4) & 3) == 3 || c + 16 >= call_count))
        {
            tables[c >> 6] = tier0_scan_calls(half_words, half_bases);
            for (uint32_t q = 0; q < 4; q += 1)
            {
                half_words[q] = zero;
                half_bases[q] = zero;
            }
        }
    }
    return valid;
}

// A call's arguments or a function's parameters, 8 at a time, by tier0_place_valid's rules and tier0_validate_tables':
// `count` locations at `locations_at`, their classes' bytes at `classes_at` and, with `records`, their aggregates'
// sizes at `sizes_at` (dwords, 0 for a value; no column, values alone), inside `area` bytes of stack, each register
// one of `allowed` that no other place takes, nor `taken` before them.
//
// A value is ignored (an argument alone), in a register of its kind, or in an 8-byte slot (a packed i32's 4), an
// argument of long double's class in a 16-byte one at a multiple of 16; an argument's class is a value's (not VOID, not
// a 128-bit integer's or a vector's). An aggregate, with no flags, is ignored, on the stack whole at a multiple of 8,
// its bytes rounded up to 8, or in registers as eightbytes (tier0_parts_valid): one of the argument registers (for 8
// bytes, a context register the call keeps too), and past 8 bytes a second one, or of 17 to 64 bytes in one vector
// register whole; an argument's is of 64 KB at most, its class U64 (its address), and no asm body's row passes one. An
// aggregate with flags, or of any other kind (an eightbyte alone, a split one, a prefix, a payload, Swift's), is not
// decided here: it is refused, which leaves the function to the scalar validator.
//
// With `parameters`, `reach` gets the end of the last stack slot they take (tier0_incoming_bytes).
static inline __attribute__((always_inline)) bool tier0_scan_places(uintptr_t locations_at, uintptr_t classes_at, uintptr_t sizes_at, uint32_t count, uint64_t area, uint32_t allowed,
                                                                   uint64_t taken, bool body, bool records, bool parameters, uint64_t* reach)
{
    const __m512i zero = _mm512_setzero_si512();
    const __m512i low_dwords = _mm512_set1_epi64(0xffffffffll);
    const __m512i byte = _mm512_set1_epi64(0xff);
    const __m512i stack_bytes = _mm512_set1_epi64((int64_t)area);
    __m512i reached = zero;
    bool valid = true;
    for (uint32_t a = 0; valid && a < count; a += 8)
    {
        const __mmask8 lanes = (__mmask8)_bzhi_u32(0xff, count - a);
        const __m512i locations = _mm512_maskz_loadu_epi64(lanes, (const void*)(locations_at + (uintptr_t)a * sizeof(AbiLocation)));
        const __m512i classes = _mm512_cvtepu8_epi64(_mm_maskz_loadu_epi8((__mmask16)lanes, (const void*)(classes_at + a)));
        _Static_assert(sizeof(AbiLocation) == 8 && offsetof(AbiLocation, registers) == 4 && offsetof(AbiLocation, kind) == 6 && offsetof(AbiLocation, flags) == 7,
                       "a location's fields in its qword");
        const __m512i offset = _mm512_and_si512(locations, low_dwords);
        const __m512i reg = _mm512_and_si512(_mm512_srli_epi64(locations, 32), byte);
        const __m512i kind = _mm512_and_si512(_mm512_srli_epi64(locations, 48), byte);
        const __mmask8 registers = lanes & _mm512_cmpeq_epi64_mask(kind, _mm512_set1_epi64(BUSTER_ABI_LOCATION_REGISTERS));
        const __mmask8 stack = _mm512_cmpeq_epi64_mask(kind, _mm512_set1_epi64(BUSTER_ABI_LOCATION_STACK));
        const __mmask8 ignored = _mm512_cmpeq_epi64_mask(kind, _mm512_set1_epi64(BUSTER_ABI_LOCATION_IGNORE));
        // A register's bit (tier0_register_bit): a vector one's from BUSTER_TIER0_XMM(0), of the registers allowed.
        const __m512i permitted = _mm512_set1_epi64(allowed);
        const __mmask8 vector = _mm512_test_epi64_mask(reg, _mm512_set1_epi64(BUSTER_ABI_REGISTER_VECTOR));
        const __m512i number = _mm512_mask_add_epi64(reg, vector, _mm512_and_si512(reg, _mm512_set1_epi64(0x1f)), _mm512_set1_epi64(BUSTER_TIER0_XMM(0)));
        const __m512i bit = _mm512_and_si512(_mm512_sllv_epi64(_mm512_set1_epi64(1), number), permitted);
        const __mmask8 argument_register = _mm512_cmplt_epu64_mask(_mm512_andnot_si512(_mm512_set1_epi64(BUSTER_ABI_REGISTER_VECTOR), reg), _mm512_set1_epi64(16)) &
                                           _mm512_test_epi64_mask(bit, bit);
        // A packed i32's slot is 4 bytes; a prefix's flags are its bytes, not flags (abi_location_flags).
        const __m512i packing = _mm512_set1_epi64((int64_t)((uint64_t)(BUSTER_ABI_FLAG_PACKED_I32 | BUSTER_ABI_FLAG_PREFIX) << 56));
        const __mmask8 packed = _mm512_cmpeq_epi64_mask(_mm512_and_si512(locations, packing), _mm512_set1_epi64((int64_t)((uint64_t)BUSTER_ABI_FLAG_PACKED_I32 << 56)));
        const __m512i bytes = _mm512_mask_blend_epi64(packed, _mm512_set1_epi64(BUSTER_ABI_SLOT_BYTES), _mm512_set1_epi64(4));
        const __mmask8 slot = _mm512_testn_epi64_mask(offset, _mm512_sub_epi64(bytes, _mm512_set1_epi64(1))) &
                              _mm512_cmple_epu64_mask(_mm512_add_epi64(offset, bytes), stack_bytes);
        const __mmask8 placed = (parameters ? 0 : ignored) | (registers & argument_register) | (stack & slot);
        const __mmask8 floating = _mm512_cmpeq_epi64_mask(classes, _mm512_set1_epi64(BUSTER_TYPED_CLASS_F32)) | _mm512_cmpeq_epi64_mask(classes, _mm512_set1_epi64(BUSTER_TYPED_CLASS_F64));
        __mmask8 refused = ~placed | (registers & (floating ^ vector));
        if (!parameters)
        {
            const __mmask8 x87 = _mm512_cmpeq_epi64_mask(classes, _mm512_set1_epi64(BUSTER_TYPED_CLASS_F80));
            const __mmask8 x87_placed = stack & _mm512_testn_epi64_mask(offset, _mm512_set1_epi64(15)) &
                                        _mm512_cmple_epu64_mask(_mm512_add_epi64(offset, _mm512_set1_epi64(16)), stack_bytes);
            refused |= (x87 & ~x87_placed) | _mm512_cmpeq_epi64_mask(classes, zero) | _mm512_cmpgt_epu64_mask(classes, _mm512_set1_epi64(BUSTER_TYPED_CLASS_F80));
        }
        __m512i end = _mm512_add_epi64(offset, bytes);
        if (records)
        {
            const __m512i sizes = sizes_at != 0 ? _mm512_cvtepu32_epi64(_mm256_maskz_loadu_epi32(lanes, (const void*)(sizes_at + (uintptr_t)a * sizeof(uint32_t)))) : zero;
            const __mmask8 aggregate = _mm512_test_epi64_mask(sizes, sizes);
            const __mmask8 no_flags = _mm512_testn_epi64_mask(locations, _mm512_set1_epi64((int64_t)(UINT64_C(0xff) << 56)));
            // The second register, as the first.
            const __m512i other = _mm512_and_si512(_mm512_srli_epi64(locations, 40), byte);
            const __mmask8 alone = _mm512_cmpeq_epi64_mask(other, _mm512_set1_epi64(BUSTER_ABI_REGISTER_NONE));
            const __mmask8 other_vector = _mm512_test_epi64_mask(other, _mm512_set1_epi64(BUSTER_ABI_REGISTER_VECTOR));
            const __m512i other_number = _mm512_mask_add_epi64(other, other_vector, _mm512_and_si512(other, _mm512_set1_epi64(0x1f)), _mm512_set1_epi64(BUSTER_TIER0_XMM(0)));
            const __m512i other_bit = _mm512_and_si512(_mm512_sllv_epi64(_mm512_set1_epi64(1), other_number), permitted);
            // An aggregate's registers: the argument registers, and for one of 8 bytes the context registers allowed.
            const __m512i eight = _mm512_set1_epi64(BUSTER_ABI_SLOT_BYTES);
            const __m512i argument_registers = _mm512_set1_epi64(BUSTER_TIER0_ARGUMENT_REGISTERS);
            const __m512i parts = _mm512_mask_or_epi64(argument_registers, _mm512_cmpeq_epi64_mask(sizes, eight), argument_registers, _mm512_set1_epi64(allowed & BUSTER_TIER0_CONTEXT_REGISTERS));
            const __mmask8 first_part = argument_register & _mm512_test_epi64_mask(bit, parts);
            const __mmask8 second_part = _mm512_cmplt_epu64_mask(_mm512_andnot_si512(_mm512_set1_epi64(BUSTER_ABI_REGISTER_VECTOR), other), _mm512_set1_epi64(16)) &
                                         _mm512_test_epi64_mask(other_bit, parts) & _mm512_cmpgt_epu64_mask(sizes, eight);
            const __mmask8 wide = _mm512_cmple_epu64_mask(sizes, _mm512_set1_epi64(64)) & vector & alone;
            const __mmask8 parted = registers & first_part & (_mm512_cmple_epu64_mask(sizes, _mm512_set1_epi64(BUSTER_ABI_REGISTER_BYTES)) | wide) & (alone | second_part);
            const __m512i rounded = _mm512_andnot_si512(_mm512_set1_epi64(BUSTER_ABI_SLOT_BYTES - 1), _mm512_add_epi64(sizes, _mm512_set1_epi64(BUSTER_ABI_SLOT_BYTES - 1)));
            const __mmask8 whole = stack & _mm512_testn_epi64_mask(offset, _mm512_set1_epi64(BUSTER_ABI_SLOT_BYTES - 1)) & _mm512_cmple_epu64_mask(_mm512_add_epi64(offset, rounded), stack_bytes);
            __mmask8 passed = no_flags & (ignored | parted | whole);
            if (!parameters)
            {
                passed &= _mm512_cmple_epu64_mask(sizes, _mm512_set1_epi64(BUSTER_TIER0_MAX_ARGUMENT_BYTES)) & _mm512_cmpeq_epi64_mask(classes, _mm512_set1_epi64(BUSTER_TYPED_CLASS_U64));
                passed = body ? 0 : passed;
            }
            refused = (__mmask8)((refused & ~aggregate) | (aggregate & ~passed));
            // No register two places take: no two of these lanes' registers, two a lane (vpconflictd of their numbers by
            // dword, the lanes without one distinct and past them; one place's two the same are a conflict too), and
            // none an earlier vector's took (`taken`).
            const __mmask8 pair = aggregate & registers & ~alone;
            const __m512i bits = _mm512_or_si512(_mm512_maskz_mov_epi64(registers, bit), _mm512_maskz_mov_epi64(pair, other_bit));
            const __m512i first_keys = _mm512_mask_mov_epi64(_mm512_setr_epi64(64, 66, 68, 70, 72, 74, 76, 78), registers, number);
            const __m512i second_keys = _mm512_mask_mov_epi64(_mm512_setr_epi64(65, 67, 69, 71, 73, 75, 77, 79), pair, other_number);
            const __m512i conflicts = _mm512_conflict_epi32(_mm512_or_si512(first_keys, _mm512_slli_epi64(second_keys, 32)));
            refused |= registers & (_mm512_test_epi64_mask(conflicts, conflicts) | _mm512_test_epi64_mask(bits, _mm512_set1_epi64((int64_t)taken)));
            taken |= (uint64_t)_mm512_reduce_or_epi64(bits);
            end = _mm512_mask_add_epi64(end, aggregate, offset, rounded);
        }
        else
        {
            // No register two places take: no two of these lanes with one (vpconflictq of the registers' numbers, the
            // other lanes' distinct and past them), and none an earlier vector's took (`taken`).
            const __m512i keys = _mm512_mask_mov_epi64(_mm512_setr_epi64(64, 65, 66, 67, 68, 69, 70, 71), registers, number);
            const __m512i conflicts = _mm512_conflict_epi64(keys);
            refused |= registers & (_mm512_test_epi64_mask(conflicts, conflicts) | _mm512_test_epi64_mask(bit, _mm512_set1_epi64((int64_t)taken)));
            taken |= count > 8 ? (uint64_t)_mm512_mask_reduce_or_epi64(registers, bit) : 0;
        }
        if (parameters)
        {
            reached = _mm512_mask_max_epu64(reached, stack & lanes, reached, end);
        }
        valid = (refused & lanes) == 0;
    }
    if (parameters)
    {
        *reach = (uint64_t)_mm512_reduce_max_epu64(reached);
    }
    return valid;
}

// One call's arguments, values alone (a function without aggregates' sizes or result objects), each register one of
// `allowed`.
static inline __attribute__((always_inline)) bool tier0_scan_call_arguments(const Tier0Function* function, uint32_t c, uint32_t allowed)
{
    const uint32_t first = function->call_first[c];
    return tier0_scan_places((uintptr_t)function->argument_locations + (uintptr_t)first * sizeof(AbiLocation), (uintptr_t)function->argument_classes + first, 0,
                             function->call_argument_counts[c], function->calls[c].stack_bytes, allowed, 0, false, false, false, 0);
}

// The arguments of a function with aggregates' sizes or result objects, a call at a time: as tier0_scan_places has them
// with the sizes, and no argument in the register of a result's hidden pointer (rdi, or Swift's rax), which the call
// takes for its object's address.
static __attribute__((noinline)) bool tier0_scan_record_arguments(const Tier0Function* function, uint32_t callee_registers, uint32_t body_registers)
{
    const uint32_t* bodies = function->call_asm;
    const uintptr_t sizes = (uintptr_t)function->argument_sizes;
    bool valid = true;
    for (uint32_t c = 0; valid && c < function->call_count; c += 1)
    {
        const bool body = bodies != 0 && bodies[c] != 0;
        const uint32_t first = function->call_first[c];
        const AbiReturn result = function->calls[c].result;
        const uint64_t hidden = result.kind == BUSTER_ABI_RESULT_MEMORY ? UINT64_C(1) << abi_hidden_register(result) : 0;
        valid = tier0_scan_places((uintptr_t)function->argument_locations + (uintptr_t)first * sizeof(AbiLocation), (uintptr_t)function->argument_classes + first,
                                  sizes != 0 ? sizes + (uintptr_t)first * sizeof(uint32_t) : 0, function->call_argument_counts[c], function->calls[c].stack_bytes,
                                  body ? body_registers : callee_registers, hidden, body, true, false, 0);
    }
    return valid;
}

// The arguments' rules (tier0_calls_valid's and tier0_validate_tables'), a call at a time and its arguments 8 at a time
// (tier0_scan_places), of calls within the column (tier0_scan_call_pass). An asm body's row (#1839,
// Tier0Function.call_asm) has its arguments in the registers its template finds them in: any general register but rsp,
// and xmm0 to xmm15, as tier0_call_valid has them. A function without asm bodies, as nearly every one is, has its own
// loop, which reads no row's body; one with aggregates among its calls has its own too (tier0_scan_record_arguments).
static bool tier0_scan_arguments(const Tier0Function* function)
{
    const uint32_t callee_registers = BUSTER_TIER0_ARGUMENT_REGISTERS | (function->context_call_registers & BUSTER_TIER0_FIXED_ARGUMENT_REGISTERS);
    const uint32_t body_registers = (0xffffu & ~(1u << X86_REGISTER_RSP)) | BUSTER_TIER0_XMM_ALL;
    const uint32_t* bodies = function->call_asm;
    bool valid = true;
    if (function->argument_sizes != 0 || function->call_result_objects != 0)
    {
        valid = tier0_scan_record_arguments(function, callee_registers, body_registers);
    }
    else if (bodies == 0)
    {
        for (uint32_t c = 0; valid && c < function->call_count; c += 1)
        {
            valid = tier0_scan_call_arguments(function, c, callee_registers);
        }
    }
    else
    {
        for (uint32_t c = 0; valid && c < function->call_count; c += 1)
        {
            valid = tier0_scan_call_arguments(function, c, bodies[c] != 0 ? body_registers : callee_registers);
        }
    }
    return valid;
}

// The parameters' places (tier0_parameters_valid's and tier0_validate_tables' rules), 8 at a time (tier0_scan_places):
// each inside the incoming area (a variadic function's, else all of int32) in its own register, a value in one of its
// kind or in a slot, an object as an aggregate is placed; a Swift indirect result's pointer in rax.
// `reach` gets where the highest slot ends. Out of line: a function without parameters doesn't come here.
static __attribute__((noinline)) bool tier0_scan_parameter_places(const Tier0Function* function, uint64_t* reach)
{
    const AbiCall* incoming = function->incoming_variadic;
    const uint64_t area = incoming != 0 ? incoming->stack_bytes : INT32_MAX;
    // rax too where a Swift indirect result's pointer arrives in it: parameter 0's then (tier0_scan_frame_valid), so no
    // other parameter's, each register being one parameter's.
    const uint32_t hidden = abi_hidden_register(function->result) == BUSTER_ABI_RAX ? 1u << BUSTER_ABI_RAX : 0;
    const uint32_t allowed = BUSTER_TIER0_ARGUMENT_REGISTERS | BUSTER_TIER0_FIXED_ARGUMENT_REGISTERS | hidden;
    bool valid = false;
    if (function->local_sizes != 0)
    {
        valid = tier0_scan_places((uintptr_t)function->parameters, (uintptr_t)function->local_classes, (uintptr_t)function->local_sizes, function->parameter_count, area, allowed, 0, false,
                                  true, true, reach);
    }
    else
    {
        valid = tier0_scan_places((uintptr_t)function->parameters, (uintptr_t)function->local_classes, 0, function->parameter_count, area, allowed, 0, false, false, true, reach);
    }
    return valid;
}

// The parameters' rules: their places (tier0_scan_parameter_places); the Swift error parameter an address-taken U64 in
// r12; and what a Swift asynchronous function pops, its parameters' slots.
static inline __attribute__((always_inline)) bool tier0_scan_parameters(const Tier0Function* function)
{
    const AbiReturn result = function->result;
    const uint32_t error = function->swift_error_parameter;
    uint64_t reach = 0;
    bool valid = function->parameter_count == 0 || tier0_scan_parameter_places(function, &reach);
    if (valid && error != 0)
    {
        valid = error <= function->parameter_count && function->local_classes[error - 1] == BUSTER_TYPED_CLASS_U64 &&
                (function->local_flags[error - 1] & BUSTER_TYPED_LOCAL_ADDRESS_TAKEN) != 0 && function->parameters[error - 1].kind == BUSTER_ABI_LOCATION_REGISTERS &&
                function->parameters[error - 1].registers[0] == BUSTER_ABI_R12;
    }
    return valid && (result.callee_pop_slots == 0 || (function->incoming_variadic == 0 && result.callee_pop_slots == abi_swift_callee_pop_slots(reach)));
}

// The frame's own fields, a function's once (tier0_frame_input_valid's, tier0_aggregates_valid's and
// tier0_validate_tables'): the registers its calls keep, its guard and its report's symbol, the incoming variadic
// area's counts and alignment, the registers it preserves, its vectors' transport, its own aggregate result (in
// registers, or through a hidden pointer that parameter 0 brings: a U64 in the pointer's register) and long double's
// (one in st0, in a function with x87), and long double's constants. A function with vectors' constants, operations'
// rows or calls by the AVX-512 OpenCL convention among its tables is the scalar validator's.
static bool tier0_scan_frame_valid(const Tier0Function* function)
{
    const AbiCall* incoming = function->incoming_variadic;
    const AbiReturn result = function->result;
    const uint32_t parts = tier0_x87_parts(result);
    // A frame that preserves nothing and serves no interrupt has no preserving metadata to check.
    const uint32_t keeps = function->preserve_general | function->preserve_vectors | function->preserve_vector_bytes | function->preserve_mask_bytes | function->interrupt;
    bool valid = (function->context_call_registers & ~BUSTER_TIER0_FIXED_ARGUMENT_REGISTERS) == 0 && function->stack_protector <= BUSTER_TIER0_GUARD_EXEMPT &&
                 (function->stack_protector != BUSTER_TIER0_GUARD_ON || function->stack_check_fail != 0) &&
                 (function->vector_bytes == 0 || tier0_vector_bytes_valid(function->vector_bytes)) && function->vector_constant_count == 0 && function->operation_count == 0 &&
                 (keeps == 0 || tier0_preserve_valid(function));
    if (incoming != 0)
    {
        valid = valid && incoming->integer_registers <= BUSTER_ABI_INTEGER_ARGUMENTS && incoming->vector_registers <= BUSTER_ABI_VECTOR_ARGUMENTS &&
                incoming->stack_alignment_log2 >= BUSTER_ABI_STACK_ALIGNMENT_LOG2 && incoming->stack_alignment_log2 <= BUSTER_TIER0_MAX_OBJECT_ALIGNMENT_LOG2 &&
                incoming->stack_bytes % BUSTER_ABI_SLOT_BYTES == 0 && incoming->stack_bytes <= INT32_MAX;
    }
    if (function->result_size != 0)
    {
        valid = valid && tier0_aggregate_result_valid(result, function->result_size);
    }
    else if (result.kind == BUSTER_ABI_RESULT_MEMORY)
    {
        valid = valid && function->parameter_count != 0 && !tier0_is_object(function, 0) && function->local_classes[0] == BUSTER_TYPED_CLASS_U64 &&
                function->parameters[0].kind == BUSTER_ABI_LOCATION_REGISTERS && function->parameters[0].registers[0] == abi_hidden_register(result);
    }
    else
    {
        valid = valid && (parts == 0 || (parts == 1 && tier0_x87_result_valid(result, 0))) && (parts == 0 || function->x87);
    }
    return valid && (function->x87_constant_count == 0 || function->x87_constants != 0);
}

// tier0_validate_scalar's checks of the frame and the tables (tier0_frame_input_valid, tier0_calls_valid,
// tier0_parameters_valid and tier0_validate_tables): the frame's own fields (tier0_scan_frame_valid), the locals 64 at a
// time (tier0_scan_locals_valid), the calls 16 at a time (tier0_scan_call_pass), each one's arguments and the
// parameters 8 at a time (tier0_scan_arguments, tier0_scan_parameters), and the asm bodies' own check where it has
// them (tier0_asm_bodies_valid); and the calls' tables for the blocks (tier0_scan_call_pass: `tables`, or `call_words`
// and `call_bases`). What these don't decide (an aggregate's location with flags or of a kind past the stack's, a
// result into an object by other parts than eightbytes, long doubles or a vector's, vectors' constants and operations)
// they refuse, which leaves the function to the scalar validator. Out of line, and named with what it calls out of
// line in the start order (cmake/BusterStartOrder.txt): inline, the tables took 1.06 of their time on the 9700X over
// sqlite3.c, Lua and musl, and in .text, 17 MB from the vector path, 1.05.
static __attribute__((noinline)) bool tier0_scan_tables(const Tier0Function* function, Tier0ScanCalls* tables, uint32_t* call_words, uint32_t* call_bases)
{
    return function->local_count <= BUSTER_TIER0_MAX_LOCALS && function->parameter_count <= function->local_count && tier0_scan_frame_valid(function) && tier0_scan_locals_valid(function) &&
           tier0_scan_call_pass(function, tables, call_words, call_bases) && tier0_scan_arguments(function) && tier0_scan_parameters(function) && tier0_asm_bodies_valid(function);
}

// The 64 dwords of `words` (four quarters of 16) at byte positions `positions` below 64, for the 16 lanes of quarter
// `q`: a permute of the four quarters by each position's bit 5.
static __m512i tier0_scan_dwords_at(const __m512i* words, __m512i positions, uint32_t q)
{
    const __m512i at = _mm512_cvtepu8_epi32(tier0_scan_quarter(positions, q));
    const __m512i low = _mm512_permutex2var_epi32(words[0], at, words[1]);
    const __m512i high = _mm512_permutex2var_epi32(words[2], at, words[3]);
    return _mm512_mask_blend_epi32(_mm512_test_epi32_mask(at, _mm512_set1_epi32(32)), low, high);
}

// For each lane, the first lane after it in the block whose floor is at or below `place`, as a byte from 1 to 127, 64 or
// more where none is (the value at the place outlives the block): the doubling search of tier0_scan_previous, ahead.
// `ahead[s]` holds each lane's lowest floor over its next 2^s lanes from itself as a key (tier0_scan_previous'), and
// 0xff past the block.
static __m512i tier0_scan_next(const __m512i* ahead, __m512i place)
{
    const __m512i threshold = _mm512_xor_si512(_mm512_add_epi8(place, _mm512_set1_epi8(1)), _mm512_set1_epi8((char)0x80));
    const __m512i past = _mm512_set1_epi8((char)0xff);
    __m512i lane = _mm512_add_epi8(_mm512_load_si512(tier0_scan_lane_indices), _mm512_set1_epi8(1));
    for (int32_t s = 5; s >= 0; s -= 1)
    {
        const __mmask64 none = _mm512_cmpge_epu8_mask(_mm512_permutex2var_epi8(ahead[s], lane, past), threshold);
        lane = _mm512_mask_add_epi8(lane, none, lane, _mm512_set1_epi8((char)(1 << s)));
    }
    return lane;
}

// A byte lane of a vector, through a register: a scalar load of a vector just stored would wait for the store.
static uint32_t tier0_scan_lane(__m512i bytes, uint32_t lane)
{
    return (uint32_t)(uint8_t)_mm_cvtsi128_si32(_mm512_castsi512_si128(_mm512_permutexvar_epi8(_mm512_set1_epi8((char)lane), bytes)));
}

// A block's first pass (tier0_validate_accepts), which its second reads: what needs nothing of the blocks before it.
#define BUSTER_TIER0_SCAN_GROUP 16
typedef struct Tier0ScanBlock Tier0ScanBlock;
struct Tier0ScanBlock
{
    // The values' low dwords, by quarter.
    __m512i words[4];
    // Each lane's depth before it and its floor, relative to the block's start, the lowest place it reads, its kind's
    // rules, its producers (bit 7 for the carried stack's) and their classes where the block has them.
    __m512i before;
    __m512i floors;
    __m512i lowest;
    __m512i rules;
    __m512i first;
    __m512i second;
    __m512i top;
    __m512i under;
    // The short calls' operands' classes (with 128 calls and arguments or fewer), the long calls' consumers, their
    // operands' places, and each lane's lowest place the lanes before it reached (in a block with long calls).
    __m512i operand_first;
    __m512i operand_second;
    __m512i consumers;
    __m512i places;
    __m512i reached;
    __mmask64 refused;
    __mmask64 pushes;
    __mmask64 returns;
    __mmask64 empty_returns;
    __mmask64 tops;
    __mmask64 short_calls;
    __mmask64 one_operand;
    __mmask64 indirect_calls;
    __mmask64 long_calls;
    __mmask64 fed;
    __mmask64 callees;
    __mmask64 carried_calls;
    __mmask64 controls;
    __mmask64 globals;
    __mmask64 left;
    // The depth the block's entries change (the last one's after it) and the lowest place it reaches (0 or below).
    int32_t effect;
    int32_t reach;
};

// The vector path: whether it takes the function's stream, which is then one tier0_validate_scalar takes too. False
// leaves the function to the scalar validator, for the verdict and the rule.
static __attribute__((noinline)) bool tier0_validate_accepts(const Tier0Function* function)
{
    const uint32_t count = function->count;
    const uint32_t local_count = function->local_count;
    const uint32_t call_count = function->call_count;
    // A function with vectors, masks or tail calls is the scalar validator's (its TAIL_CALL entries are refused below too),
    // as is one with cleanup landing pads (#4701), whose exception-object entries the scan's tables don't classify.
    bool valid = !function->vectors && !function->masks && !function->eh_pads && function->call_tails == 0 && count <= BUSTER_TIER0_MAX_ENTRIES && (function->label_count == 0 || function->label_entries != 0) &&
                 tier0_jump_tables_valid(function);
    Scratch scratch = scratch_begin(0);
    const bool few_locals = local_count <= 128;
    const bool few_calls = call_count <= 128;
    // Where the calls and their arguments are 128 or fewer each, a call's operands' classes come from registers
    // (vpermi2b); otherwise from the calls' words and bases and the arguments' classes by dword, by gathers.
    const bool few_operands = few_calls && function->argument_count <= 128;
    // The scratch columns, from one push, each at a multiple of 64 bytes: per entry, the depth before it (and room for a
    // block's store past the last); per entry and the end, the depth the forward arrivals there bring (UNREACHED before
    // the first, stored 64 bytes at a time) and what else they bring (written where the depth is): the producer just below
    // what they may differ in, whether they bring a value (a JUMP_VALUE's) and its class; the targets of the arrivals
    // that bring nothing but depth 0, the most of them (statements'), in the blocks' order, which the end checks against
    // the targets' depths at once (and room for a block's quarter stored whole); and past 128 locals, calls or arguments,
    // their words for the gathers (tier0_scan_local's, the calls' words and bases, the arguments' classes).
    const uint64_t depth_bytes = ((uint64_t)count + 64 + 63) & ~63ull;
    const uint64_t expected_bytes = ((uint64_t)count + 65 + 63) & ~63ull;
    const uint64_t arrival_bytes = (((uint64_t)count + 1) * sizeof(uint64_t) + 63) & ~63ull;
    const uint64_t zero_bytes = (((uint64_t)count + 16) * sizeof(uint32_t) + 63) & ~63ull;
    const uint64_t local_bytes = few_locals ? 0 : ((uint64_t)local_count * sizeof(uint32_t) + 63) & ~63ull;
    const uint64_t call_bytes = few_operands ? 0 : (((uint64_t)call_count + 16) * sizeof(uint32_t) + 63) & ~63ull;
    const uint64_t argument_bytes = few_operands ? 0 : (((uint64_t)function->argument_count + 16) * sizeof(uint32_t) + 63) & ~63ull;
    const uint64_t block_bytes = ((uint64_t)BUSTER_TIER0_SCAN_GROUP * sizeof(Tier0ScanBlock) + 63) & ~63ull;
    uint8_t* room = valid ? (uint8_t*)arena_push(scratch.arena, depth_bytes + expected_bytes + arrival_bytes + zero_bytes + local_bytes + 2 * call_bytes + argument_bytes + block_bytes, 64)
                          : 0;
    valid = valid && room != 0;
    // Carved by address, so that a stream refused before the push (no room, a null base) forms no pointer from null;
    // nothing reads them unless `valid`.
    const uintptr_t expected_at = (uintptr_t)room + depth_bytes;
    const uintptr_t arrivals_at = expected_at + expected_bytes;
    const uintptr_t zero_at = arrivals_at + arrival_bytes;
    const uintptr_t locals_at = zero_at + zero_bytes;
    const uintptr_t calls_at = locals_at + local_bytes;
    const uintptr_t bases_at = calls_at + call_bytes;
    const uintptr_t arguments_at = bases_at + call_bytes;
    const uintptr_t blocks_at = arguments_at + argument_bytes;
    uint8_t* depths = room;
    uint8_t* expected = (uint8_t*)expected_at;
    uint64_t* arrivals = (uint64_t*)arrivals_at;
    uint32_t* zero_targets = (uint32_t*)zero_at;
    uint32_t* local_words = (uint32_t*)locals_at;
    uint32_t* call_words = (uint32_t*)calls_at;
    uint32_t* call_bases = (uint32_t*)bases_at;
    uint32_t* argument_words = (uint32_t*)arguments_at;
    Tier0ScanBlock* blocks = (Tier0ScanBlock*)blocks_at;

    // The locals' classes and the calls' tables (tier0_scan_calls) for vpermi2b where there are 128 or fewer (each
    // table's two halves), and their words for the gathers otherwise; the arguments' classes likewise.
    __m512i local_low[2] = { _mm512_setzero_si512(), _mm512_setzero_si512() };
    __m512i local_high[2] = { _mm512_setzero_si512(), _mm512_setzero_si512() };
    const __m512i zero = _mm512_setzero_si512();
    Tier0ScanCalls call_tables[2] = {
        {
            .operands = zero,
            .results_low = zero,
            .results_high = zero,
            .indirect = zero,
            .bases = zero,
        },
        {
            .operands = zero,
            .results_low = zero,
            .results_high = zero,
            .indirect = zero,
            .bases = zero,
        },
    };
    __m512i argument_tables[2] = {
        zero,
        zero,
    };
    for (uint32_t h = 0; valid && h < 2 && few_locals && 64 * h < local_count; h += 1)
    {
        tier0_scan_locals(function, 64 * h, &local_low[h], &local_high[h]);
    }
    for (uint32_t h = 0; valid && h < 2 && function->argument_count <= 128 && 64 * h < function->argument_count; h += 1)
    {
        argument_tables[h] = tier0_bytes_at(function->argument_classes, 64 * h, function->argument_count);
    }
    for (uint32_t a = 0; valid && !few_operands && a < function->argument_count; a += 16)
    {
        const __mmask16 quarter = (__mmask16)tier0_lanes(a, function->argument_count);
        _mm512_storeu_si512(argument_words + a, _mm512_cvtepu8_epi32(_mm_maskz_loadu_epi8(quarter, (const void*)((uintptr_t)function->argument_classes + a))));
    }
    // What tier0_validate_scalar checks before the stream: the frame, the calls, the parameters and the tables; and the
    // calls' tables.
    valid = valid && tier0_scan_tables(function, call_tables, few_operands ? 0 : call_words, call_bases);
    for (uint32_t l = 0; valid && !few_locals && l < local_count; l += 1)
    {
        local_words[l] = tier0_scan_local(function, l);
    }
    uint32_t zero_count = 0;
    // The values' bounds, by BUSTER_TIER0_BOUND_* (an empty range where there is nothing to name: [1, 0]), built in
    // registers: a vector load of words just stored one at a time would stall.
    _Static_assert(BUSTER_TIER0_BOUND_NONE == 0 && BUSTER_TIER0_BOUND_LOCAL == 1 && BUSTER_TIER0_BOUND_CALL == 2 && BUSTER_TIER0_BOUND_TARGET == 3 &&
                       BUSTER_TIER0_BOUND_SYMBOL == 4 && BUSTER_TIER0_BOUND_COPY == 5 && BUSTER_TIER0_BOUND_ZERO == 6 && BUSTER_TIER0_BOUND_X87 == 7,
                   "the bounds' order in their vectors");
    const uint32_t x87_count = function->x87_constant_count;
    const uint32_t symbol_limit = function->symbol_access == 0 ? UINT32_MAX : function->symbol_count == 0 ? 0 : function->symbol_count - 1;
    const __m512i minimum = _mm512_set_epi32(0, 0, 0, 0, 0, 0, 0, 0, x87_count == 0 ? 1 : 0, 0, 1, 1, 0, call_count == 0 ? 1 : 0, local_count == 0 ? 1 : 0, 0);
    const __m512i maximum = _mm512_set_epi32(0, 0, 0, 0, 0, 0, 0, 0, (int)(x87_count == 0 ? 0 : x87_count - 1), 0, (int)BUSTER_TIER0_MAX_COPY_VALUE, (int)symbol_limit,
                                             (int)count, (int)(call_count == 0 ? 0 : call_count - 1), (int)(local_count == 0 ? 0 : local_count - 1), (int)UINT32_MAX);
    // Every kind's classes with the function's: long double's and the 128-bit integers' only where it has them; RETURN's
    // the address of an aggregate's bytes (U64) where the function returns one, no 128-bit integer, and F80 exactly where
    // it returns a long double's value in st0; JUMP_INDIRECT's none without labels.
    const uint32_t allowed = BUSTER_TIER0_CLASSES_ALL & ~(function->x87 ? 0 : BUSTER_TIER0_CLASS(BUSTER_TYPED_CLASS_F80)) &
                             ~(function->int128 ? 0 : BUSTER_TIER0_CLASS(BUSTER_TYPED_CLASS_I128) | BUSTER_TIER0_CLASS(BUSTER_TYPED_CLASS_U128));
    const bool aggregate = function->result_size != 0 || function->result.kind == BUSTER_ABI_RESULT_MEMORY;
    uint32_t returned = (aggregate ? BUSTER_TIER0_CLASS(BUSTER_TYPED_CLASS_U64) : BUSTER_TIER0_CLASSES_ALL) &
                        ~(BUSTER_TIER0_CLASS(BUSTER_TYPED_CLASS_I128) | BUSTER_TIER0_CLASS(BUSTER_TYPED_CLASS_U128));
    returned &= tier0_x87_returns(function) ? BUSTER_TIER0_CLASS(BUSTER_TYPED_CLASS_F80) : ~BUSTER_TIER0_CLASS(BUSTER_TYPED_CLASS_F80);
    returned &= allowed;
    const uint32_t indirect = function->label_count != 0 ? BUSTER_TIER0_CLASS(BUSTER_TYPED_CLASS_U64) : 0;
    __m512i own_low = _mm512_and_si512(_mm512_load_si512(tier0_scan_own_low), _mm512_set1_epi8((char)(allowed & 0xff)));
    __m512i own_high = _mm512_and_si512(_mm512_load_si512(tier0_scan_own_high), _mm512_set1_epi8((char)(allowed >> 8)));
    own_low = _mm512_mask_mov_epi8(own_low, (__mmask64)1 << BUSTER_TYPED_RETURN, _mm512_set1_epi8((char)(returned & 0xff)));
    own_high = _mm512_mask_mov_epi8(own_high, (__mmask64)1 << BUSTER_TYPED_RETURN, _mm512_set1_epi8((char)(returned >> 8)));
    own_low = _mm512_mask_mov_epi8(own_low, (__mmask64)1 << BUSTER_TYPED_JUMP_INDIRECT, _mm512_set1_epi8((char)(indirect & 0xff)));
    own_high = _mm512_mask_mov_epi8(own_high, (__mmask64)1 << BUSTER_TYPED_JUMP_INDIRECT, _mm512_set1_epi8((char)(indirect >> 8)));
    if (valid)
    {
        for (uint64_t i = 0; i < expected_bytes; i += 64)
        {
            _mm512_store_si512((void*)(expected + i), _mm512_set1_epi8((char)BUSTER_TIER0_SCAN_UNREACHED));
        }
    }
    // The labels JUMP_INDIRECT may go to: arrivals with nothing on the stack, before the first entry.
    for (uint32_t k = 0; valid && k < function->label_count; k += 1)
    {
        const uint32_t target = function->label_entries[k];
        valid = target <= count;
        if (valid)
        {
            expected[target] = 0;
            arrivals[target] = BUSTER_TIER0_SCAN_NONE;
        }
    }
    // The carried stack: each place's class, by lane from place 0, and its producer, from place 0 at index 64.
    __m512i carried = _mm512_setzero_si512();
    uint32_t stack_producers[BUSTER_TIER0_SCAN_STACK] __attribute__((aligned(64)));
    for (uint32_t p = 0; p < 64; p += 16)
    {
        _mm512_store_si512((void*)(stack_producers + p), _mm512_set1_epi32((int)BUSTER_TIER0_SCAN_NONE));
    }
    const __m512i one = _mm512_set1_epi8(1);
    const __m512i lane_indices = _mm512_load_si512(tier0_scan_lane_indices);
    const __m512i even = _mm512_set_epi32(30, 28, 26, 24, 22, 20, 18, 16, 14, 12, 10, 8, 6, 4, 2, 0);
    const __m512i odd = _mm512_add_epi32(even, _mm512_set1_epi32(1));
    uint32_t base = 0;
    uint32_t previous_kind = BUSTER_TYPED_NONE;
    uint32_t previous_class = BUSTER_TYPED_CLASS_VOID;
    uint32_t return_class = BUSTER_TIER0_SCAN_UNREACHED;
    // The blocks, BUSTER_TIER0_SCAN_GROUP at a time in two passes. The first takes each block's work that needs nothing of
    // the blocks before it: its loads, the values' bounds, its depths relative to its start, the producers its lanes find
    // in it and their classes, and the rules that don't read the stack's operands; every block of the group in turn, which
    // no block's result waits on, so that the processor overlaps them (one pass a block was bound by its chain of
    // dependent searches and checks, not by its instructions). The second takes the blocks a block at a time with what the
    // blocks before them leave: the carried stack's operands, the depths from the function's start, the operands' rules,
    // the arrivals and what each block leaves on the stack.
    for (uint32_t group_first = 0; valid && group_first < count; group_first += 64 * BUSTER_TIER0_SCAN_GROUP)
    {
        const uint32_t group_end = count - group_first > 64 * BUSTER_TIER0_SCAN_GROUP ? group_first + 64 * BUSTER_TIER0_SCAN_GROUP : count;
        for (uint32_t first = group_first; first < group_end; first += 64)
        {
            Tier0ScanBlock* block = &blocks[(first - group_first) >> 6];
            const __mmask64 lanes = tier0_lanes(first, count);
            const uint32_t live = count - first < 64 ? count - first : 64;
            const __m512i kinds = tier0_bytes_at(function->kinds, first, count);
            const __m512i classes = tier0_bytes_at(function->classes, first, count);
            // An unknown kind or class, a tail call, an X86 entry and a vector's class: the scalar validator's.
            _Static_assert(BUSTER_TYPED_TAIL_CALL + 1 == BUSTER_TYPED_X86, "a tail call and the vectors' kind are the kinds past the others");
            __mmask64 refused = lanes & (_mm512_cmpeq_epi8_mask(kinds, zero) | _mm512_cmpge_epu8_mask(kinds, _mm512_set1_epi8(BUSTER_TYPED_TAIL_CALL)) |
                                         _mm512_cmpge_epu8_mask(classes, _mm512_set1_epi8(BUSTER_TYPED_CLASS_VECTOR)));
            const __m512i shapes = tier0_lookup(tier0_scan_shapes, kinds);
            const __m512i sides = tier0_lookup(tier0_scan_sides, kinds);
            const __mmask64 x87_constants = _mm512_cmpeq_epi8_mask(kinds, _mm512_set1_epi8(BUSTER_TYPED_CONST)) &
                                            _mm512_cmpeq_epi8_mask(classes, _mm512_set1_epi8(BUSTER_TYPED_CLASS_F80));
            const __m512i bounds = _mm512_mask_mov_epi8(tier0_lookup(tier0_scan_bounds, kinds), x87_constants, _mm512_set1_epi8(BUSTER_TIER0_BOUND_X87));
            // The values, by their low and high dwords in quarters of 16 lanes, against their kinds' bounds; their low bytes
            // index the locals' and the calls' tables. No load of eight past the entries (tier0_scan_locals); a block of 64
            // entries loads them whole.
            __m512i value_words[8];
            if (live == 64)
            {
                for (uint32_t e = 0; e < 8; e += 1)
                {
                    value_words[e] = _mm512_loadu_si512((const void*)((uintptr_t)function->values + ((uintptr_t)first + 8 * e) * sizeof(uint64_t)));
                }
            }
            else
            {
                for (uint32_t e = 0; e < 8; e += 1)
                {
                    const uintptr_t at = (uintptr_t)function->values + ((uintptr_t)first + 8 * e) * sizeof(uint64_t);
                    value_words[e] = first + 8 * e < count ? _mm512_maskz_loadu_epi64((__mmask8)(lanes >> (8 * e)), (const void*)at) : zero;
                }
            }
            __mmask16 inside[4];
            __mmask16 nonzero[4];
            for (uint32_t q = 0; q < 4; q += 1)
            {
                const __m512i a = value_words[2 * q];
                const __m512i b = value_words[2 * q + 1];
                block->words[q] = _mm512_permutex2var_epi32(a, even, b);
                const __m512i high_words = _mm512_permutex2var_epi32(a, odd, b);
                const __m512i bound = _mm512_cvtepu8_epi32(tier0_scan_quarter(bounds, q));
                const __mmask16 small = _kor_mask16(_mm512_testn_epi32_mask(high_words, high_words), _mm512_testn_epi32_mask(bound, bound));
                inside[q] = _mm512_mask_cmple_epu32_mask(_mm512_mask_cmpge_epu32_mask(small, block->words[q], _mm512_permutexvar_epi32(bound, minimum)), block->words[q],
                                                         _mm512_permutexvar_epi32(bound, maximum));
                nonzero[q] = _mm512_test_epi32_mask(_mm512_or_si512(block->words[q], high_words), _mm512_or_si512(block->words[q], high_words));
            }
            const __mmask64 bounded = _mm512_kunpackd(_mm512_kunpackw(inside[3], inside[2]), _mm512_kunpackw(inside[1], inside[0]));
            refused |= lanes & ~bounded;
            const __mmask64 sized = lanes & _mm512_test_epi8_mask(shapes, _mm512_set1_epi8(BUSTER_TIER0_SCAN_NONZERO));
            if (sized != 0)
            {
                refused |= sized & ~_mm512_kunpackd(_mm512_kunpackw(nonzero[3], nonzero[2]), _mm512_kunpackw(nonzero[1], nonzero[0]));
            }
            const __m512i indices = tier0_scan_bytes(block->words);
            // What each entry pops: its kind's, a call's operands, nothing for a RETURN of nothing; and what it pushes: a
            // value of its class, for a call only where it has one.
            const __mmask64 calls = lanes & _mm512_test_epi8_mask(sides, _mm512_set1_epi8(BUSTER_TIER0_SIDE_CALL));
            const __mmask64 returns = lanes & _mm512_test_epi8_mask(sides, _mm512_set1_epi8(BUSTER_TIER0_SIDE_RETURN));
            const __mmask64 empty_returns = returns & _mm512_cmpeq_epi8_mask(classes, zero);
            // Each call's operands, the classes it may have and its operands' base and whether it is indirect, by its lane.
            __m512i operands = zero;
            __m512i results_low = zero;
            __m512i results_high = zero;
            __m512i call_indirect = zero;
            __m512i call_base = zero;
            if (few_calls && calls != 0)
            {
                operands = _mm512_permutex2var_epi8(call_tables[0].operands, indices, call_tables[1].operands);
                results_low = _mm512_permutex2var_epi8(call_tables[0].results_low, indices, call_tables[1].results_low);
                results_high = _mm512_permutex2var_epi8(call_tables[0].results_high, indices, call_tables[1].results_high);
                call_indirect = _mm512_permutex2var_epi8(call_tables[0].indirect, indices, call_tables[1].indirect);
                call_base = _mm512_permutex2var_epi8(call_tables[0].bases, indices, call_tables[1].bases);
            }
            else if (calls != 0)
            {
                __m512i words[4];
                tier0_scan_gather(call_words, block->words, calls & bounded, words);
                operands = tier0_scan_bytes(words);
                for (uint32_t q = 0; q < 4; q += 1)
                {
                    words[q] = _mm512_srli_epi32(words[q], 8);
                }
                results_low = tier0_scan_bytes(words);
                for (uint32_t q = 0; q < 4; q += 1)
                {
                    words[q] = _mm512_srli_epi32(words[q], 8);
                }
                results_high = tier0_scan_bytes(words);
                for (uint32_t q = 0; q < 4; q += 1)
                {
                    words[q] = _mm512_srli_epi32(words[q], 8);
                }
                call_indirect = _mm512_movm_epi8(_mm512_test_epi8_mask(tier0_scan_bytes(words), tier0_scan_bytes(words)));
            }
            // A call's own class, by its result (tier0_validate_scalar's: VOID alone where an object takes it, no 128-bit
            // integer, F80 exactly where it is a long double's value in st0).
            refused |= calls & bounded & ~tier0_scan_member(results_low, results_high, classes);
            // One comparison register holds at most 64 operands. An indirect call with 64 arguments has 65; its
            // complete operand check belongs to the scalar validator rather than dropping the last argument.
            refused |= calls & _mm512_cmpgt_epu8_mask(operands, _mm512_set1_epi8(64));
            __m512i pops = _mm512_and_si512(shapes, _mm512_set1_epi8(3));
            pops = _mm512_mask_mov_epi8(pops, calls, operands);
            pops = _mm512_mask_mov_epi8(pops, empty_returns, zero);
            const __mmask64 pushes = lanes & _mm512_test_epi8_mask(shapes, _mm512_set1_epi8(BUSTER_TIER0_SCAN_PUSH)) & ~(calls & _mm512_cmpeq_epi8_mask(classes, zero));
            // A block whose pops come to more than BUSTER_TIER0_SCAN_POPS: its relative depths leave a byte.
            refused |= (uint64_t)_mm512_reduce_add_epi64(_mm512_sad_epu8(pops, zero)) > BUSTER_TIER0_SCAN_POPS ? lanes | 1 : 0;
            // The depths before and after each entry, relative to the block's start: prefix sums of the effects in six
            // shifted adds, and its floor, the depth after its pops.
            const __m512i effects = _mm512_sub_epi8(_mm512_maskz_mov_epi8(pushes, one), pops);
            __m512i after = effects;
            for (uint32_t step = 1; step < 64; step *= 2)
            {
                after = _mm512_add_epi8(after, tier0_shift_back(after, zero, step));
            }
            const __m512i before = _mm512_sub_epi8(after, effects);
            const __m512i floors = _mm512_sub_epi8(before, pops);
            // The lowest place an entry reads (its floor, or DUP's top), against the stack's bottom in the second pass.
            const __m512i rules = tier0_lookup(tier0_scan_rules, kinds);
            const __mmask64 tops = lanes & _mm512_test_epi8_mask(rules, _mm512_set1_epi8(BUSTER_TIER0_RULE_TOP)) & ~empty_returns;
            block->lowest = _mm512_sub_epi8(before, _mm512_max_epu8(pops, _mm512_maskz_mov_epi8(tops, one)));
            // Each operand's producer in the block: for the top (place before - 1) and the one below it (before - 2), the
            // nearest lane whose floor is at or below the place (bit 7 where the carried stack has it); and its class.
            __m512i windows[6];
            windows[0] = _mm512_xor_si512(floors, _mm512_set1_epi8((char)0x80));
            for (uint32_t s = 1; s < 6; s += 1)
            {
                windows[s] = _mm512_min_epu8(windows[s - 1], tier0_shift_back(windows[s - 1], _mm512_set1_epi8((char)0xff), 1u << (s - 1)));
            }
            block->first = tier0_scan_previous(windows, _mm512_sub_epi8(before, one));
            block->second = tier0_scan_previous(windows, _mm512_sub_epi8(before, _mm512_set1_epi8(2)));
            block->top = _mm512_permutexvar_epi8(block->first, classes);
            block->under = _mm512_permutexvar_epi8(block->second, classes);
            // Each entry's class by its kind's mask (bit 15 for LOCAL_ADDRESS, the local's address taken).
            refused |= lanes & ~tier0_scan_member(_mm512_permutexvar_epi8(kinds, own_low), _mm512_permutexvar_epi8(kinds, own_high), classes);
            // A local's classes by the function's table (the bit LOCAL_ADDRESS tests, 15, where its address is taken).
            const __mmask64 locals = lanes & _mm512_test_epi8_mask(sides, _mm512_set1_epi8(BUSTER_TIER0_SIDE_LOCAL | BUSTER_TIER0_SIDE_ADDRESS));
            __m512i local_classes_low = zero;
            __m512i local_classes_high = zero;
            if (few_locals && locals != 0)
            {
                local_classes_low = _mm512_permutex2var_epi8(local_low[0], indices, local_low[1]);
                local_classes_high = _mm512_permutex2var_epi8(local_high[0], indices, local_high[1]);
            }
            else if (locals != 0)
            {
                __m512i words[4];
                tier0_scan_gather(local_words, block->words, locals & bounded, words);
                local_classes_low = tier0_scan_bytes(words);
                for (uint32_t q = 0; q < 4; q += 1)
                {
                    words[q] = _mm512_srli_epi32(words[q], 8);
                }
                local_classes_high = tier0_scan_bytes(words);
            }
            const __m512i local_bit = _mm512_mask_mov_epi8(classes, _mm512_test_epi8_mask(sides, _mm512_set1_epi8(BUSTER_TIER0_SIDE_ADDRESS)), _mm512_set1_epi8(15));
            refused |= locals & ~tier0_scan_member(local_classes_low, local_classes_high, local_bit);
            // Each call of one or two operands (an indirect call's callee, U64, then its arguments, the first pushed first):
            // the classes its top and the one below must have, from the arguments' column at the call's base (where the
            // function has 128 arguments or fewer; by gathers in the second pass otherwise), which the second pass checks.
            // Calls of more operands take them below.
            const __mmask64 short_calls = calls & bounded & _mm512_test_epi8_mask(operands, operands) & _mm512_cmple_epu8_mask(operands, _mm512_set1_epi8(2));
            const __mmask64 one_operand = short_calls & _mm512_cmpeq_epi8_mask(operands, one);
            const __mmask64 indirect_calls = _mm512_test_epi8_mask(call_indirect, call_indirect);
            block->operand_first = _mm512_mask_mov_epi8(_mm512_permutex2var_epi8(argument_tables[0], call_base, argument_tables[1]), indirect_calls,
                                                        _mm512_set1_epi8(BUSTER_TYPED_CLASS_U64));
            block->operand_second = _mm512_permutex2var_epi8(argument_tables[0], _mm512_add_epi8(call_base, one), argument_tables[1]);
            const __mmask64 long_calls = calls & bounded & _mm512_cmpgt_epu8_mask(operands, _mm512_set1_epi8(2));
            // Their operands that lanes of the block push, in a block that has such a call: each such value's consumer, the
            // first lane after its own whose floor is at or below the value's place, its own floor (tier0_scan_next); where
            // that lane is a call of more than two operands, the value is its operand at the place less the call's floor,
            // whose class the call's table gives: from the arguments' column at the call's base (by gathers in the second
            // pass past 128 calls or arguments), an indirect call's first, its callee, a U64. Such a call that also pops
            // values of earlier blocks (its floor below the lowest place the lanes before it reached) takes them a call at a
            // time in the second pass.
            block->fed = 0;
            block->callees = 0;
            block->consumers = zero;
            block->places = zero;
            block->reached = zero;
            block->carried_calls = 0;
            if (long_calls != 0)
            {
                __m512i reached = _mm512_mask_mov_epi8(_mm512_set1_epi8(127), lanes, floors);
                for (uint32_t step = 1; step < 64; step *= 2)
                {
                    reached = _mm512_min_epi8(reached, tier0_shift_back(reached, _mm512_set1_epi8(127), step));
                }
                block->reached = tier0_shift_back(reached, zero, 1);
                block->carried_calls = long_calls & _mm512_cmplt_epi8_mask(floors, block->reached);
                __m512i ahead[6];
                ahead[0] = _mm512_mask_mov_epi8(_mm512_set1_epi8((char)0xff), lanes, windows[0]);
                for (uint32_t s = 1; s < 6; s += 1)
                {
                    ahead[s] = _mm512_min_epu8(ahead[s - 1], tier0_shift_ahead(ahead[s - 1], _mm512_set1_epi8((char)0xff), 1u << (s - 1)));
                }
                block->consumers = tier0_scan_next(ahead, floors);
                block->fed = pushes & _mm512_test_epi8_mask(_mm512_permutex2var_epi8(_mm512_movm_epi8(long_calls), block->consumers, zero), _mm512_set1_epi8((char)0xff));
                block->places = _mm512_sub_epi8(floors, _mm512_permutexvar_epi8(block->consumers, floors));
                block->callees = block->fed & _mm512_test_epi8_mask(_mm512_permutexvar_epi8(block->consumers, call_indirect), _mm512_set1_epi8((char)0xff)) &
                                 _mm512_cmpeq_epi8_mask(block->places, zero);
                if (few_operands)
                {
                    const __m512i at = _mm512_add_epi8(_mm512_permutexvar_epi8(block->consumers, call_base), block->places);
                    const __m512i wanted = _mm512_mask_mov_epi8(_mm512_permutex2var_epi8(argument_tables[0], at, argument_tables[1]), block->callees,
                                                                _mm512_set1_epi8(BUSTER_TYPED_CLASS_U64));
                    refused |= block->fed & _mm512_cmpneq_epi8_mask(wanted, classes);
                }
            }
            // The values the block leaves on the stack: each lane's that pushes and whose floor is below every later lane's,
            // and the lowest place the block reached (its lanes' lowest floor, or its start).
            block->left = pushes & _mm512_cmplt_epi8_mask(floors, tier0_scan_later_floors(floors, lanes));
            const __m512i lowest_floors = _mm512_min_epi8(_mm512_maskz_mov_epi8(lanes, floors), _mm512_shuffle_i64x2(_mm512_maskz_mov_epi8(lanes, floors), _mm512_maskz_mov_epi8(lanes, floors), 0x4e));
            __m512i lowest_reached = _mm512_min_epi8(lowest_floors, _mm512_shuffle_i64x2(lowest_floors, lowest_floors, 0xb1));
            lowest_reached = _mm512_min_epi8(lowest_reached, _mm512_shuffle_epi32(lowest_reached, (_MM_PERM_ENUM)0x4e));
            lowest_reached = _mm512_min_epi8(lowest_reached, _mm512_shuffle_epi32(lowest_reached, (_MM_PERM_ENUM)0xb1));
            lowest_reached = _mm512_min_epi8(lowest_reached, _mm512_srli_epi32(lowest_reached, 16));
            lowest_reached = _mm512_min_epi8(lowest_reached, _mm512_srli_epi16(lowest_reached, 8));
            block->reach = (int8_t)_mm_cvtsi128_si32(_mm512_castsi512_si128(lowest_reached));
            block->effect = (int8_t)_mm_extract_epi8(_mm512_extracti32x4_epi32(after, 3), 15);
            block->before = before;
            block->floors = floors;
            block->rules = rules;
            block->refused = refused;
            block->pushes = pushes;
            block->returns = returns;
            block->empty_returns = empty_returns;
            block->tops = tops;
            block->short_calls = short_calls;
            block->one_operand = one_operand;
            block->indirect_calls = indirect_calls;
            block->long_calls = long_calls;
            block->controls = lanes & _mm512_test_epi8_mask(sides, _mm512_set1_epi8(BUSTER_TIER0_SIDE_CONTROL)) & bounded;
            block->globals = lanes & _mm512_test_epi8_mask(sides, _mm512_set1_epi8(BUSTER_TIER0_SIDE_GLOBAL)) & bounded;
        }
        for (uint32_t first = group_first; valid && first < group_end; first += 64)
        {
            const Tier0ScanBlock* block = &blocks[(first - group_first) >> 6];
            const __mmask64 lanes = tier0_lanes(first, count);
            const uint32_t live = count - first < 64 ? count - first : 64;
            const __m512i kinds = tier0_bytes_at(function->kinds, first, count);
            const __m512i classes = tier0_bytes_at(function->classes, first, count);
            const __m512i previous_kinds = tier0_shift_back(kinds, _mm512_set1_epi8((char)previous_kind), 1);
            const __m512i previous_classes = tier0_shift_back(classes, _mm512_set1_epi8((char)previous_class), 1);
            const __m512i rules = block->rules;
            const __m512i before = block->before;
            const __m512i floors = block->floors;
            __mmask64 refused = block->refused;
            // An operand the stack doesn't have: the lowest place an entry reads below the stack's bottom.
            refused |= lanes & _mm512_cmplt_epi8_mask(block->lowest, _mm512_set1_epi8((char)-(int32_t)base));
            // The operands' classes: the block's producers', or the carried stack's below the block's start.
            const __m512i top = _mm512_mask_blend_epi8(~_mm512_movepi8_mask(block->first), _mm512_permutexvar_epi8(_mm512_add_epi8(before, _mm512_set1_epi8((char)(base - 1))), carried),
                                                       block->top);
            const __m512i second = _mm512_mask_blend_epi8(~_mm512_movepi8_mask(block->second), _mm512_permutexvar_epi8(_mm512_add_epi8(before, _mm512_set1_epi8((char)(base - 2))), carried),
                                                          block->under);
            // The rules: the top's class, by its kind's mask, its own, or CONVERT's mask by its class; the one below, by
            // its kind's mask, its own or the top's; the top the entry before's (tier0_last_mismatch's); and nothing under a
            // RETURN's or a JUMP_INDIRECT's operand.
            __mmask64 top_fits = tier0_scan_member(tier0_lookup(tier0_scan_top_low, kinds), tier0_lookup(tier0_scan_top_high, kinds), top);
            top_fits |= _mm512_test_epi8_mask(rules, _mm512_set1_epi8(BUSTER_TIER0_RULE_TOP_SELF)) & _mm512_cmpeq_epi8_mask(top, classes);
            top_fits |= _mm512_test_epi8_mask(rules, _mm512_set1_epi8(BUSTER_TIER0_RULE_CONVERT)) &
                        tier0_scan_member(tier0_lookup(tier0_scan_convert_low, classes), tier0_lookup(tier0_scan_convert_high, classes), top);
            refused |= block->tops & ~top_fits;
            __mmask64 second_fits = tier0_scan_member(tier0_lookup(tier0_scan_second_low, kinds), tier0_lookup(tier0_scan_second_high, kinds), second);
            second_fits |= _mm512_test_epi8_mask(rules, _mm512_set1_epi8(BUSTER_TIER0_RULE_SECOND_SELF)) & _mm512_cmpeq_epi8_mask(second, classes);
            second_fits |= _mm512_test_epi8_mask(rules, _mm512_set1_epi8(BUSTER_TIER0_RULE_COMPARE)) & _mm512_cmpeq_epi8_mask(second, top);
            refused |= lanes & _mm512_test_epi8_mask(rules, _mm512_set1_epi8(BUSTER_TIER0_RULE_SECOND)) & ~second_fits;
            refused |= lanes & _mm512_test_epi8_mask(rules, _mm512_set1_epi8(BUSTER_TIER0_RULE_LAST)) & ~block->empty_returns & _mm512_cmpneq_epi8_mask(top, previous_classes);
            const __mmask64 emptied = _mm512_cmpeq_epi8_mask(floors, _mm512_set1_epi8((char)-(int32_t)base));
            refused |= lanes & _mm512_test_epi8_mask(rules, _mm512_set1_epi8((char)BUSTER_TIER0_RULE_FLOOR)) & ~emptied;
            // One class for every RETURN: the first one's.
            const uint32_t first_return = block->returns != 0 ? tier0_scan_lane(classes, (uint32_t)__builtin_ctzll(block->returns)) : return_class;
            return_class = return_class == BUSTER_TIER0_SCAN_UNREACHED ? first_return : return_class;
            refused |= block->returns & _mm512_cmpneq_epi8_mask(classes, _mm512_set1_epi8((char)return_class));
            // The short calls' operands (where the function has 128 calls and arguments or fewer).
            if (few_operands)
            {
                refused |= block->one_operand & _mm512_cmpneq_epi8_mask(top, block->operand_first);
                refused |= (block->short_calls & ~block->one_operand) & (_mm512_cmpneq_epi8_mask(top, block->operand_second) | _mm512_cmpneq_epi8_mask(second, block->operand_first));
            }
            // The lane-at-a-time checks below index the producer stack and shift by classes. Only a block whose
            // kinds, classes, bounds and depths already passed may execute them; malformed byte depths can wrap.
            valid = valid && refused == 0;
            const __m512i depth = _mm512_add_epi8(before, _mm512_set1_epi8((char)base));
            _mm512_storeu_si512(depths + first, depth);
            // The targets the block holds, as forward arrivals from earlier blocks left them: read before this block's own
            // arrivals, which store no target of the block's (a vector load of bytes just stored a byte at a time stalls).
            const __m512i expectations = _mm512_loadu_si512(expected + first);
            // Each arrival's depth (a branch's and a JUMP_VALUE's after its pop, a JUMP_VALUE's with its value) and those
            // that bring nothing to compare but depth 0, a statement's: their targets in `zero_targets`, whose depths the
            // end checks.
            const __mmask64 controls = block->controls;
            const __mmask64 jumps = _mm512_cmpeq_epi8_mask(kinds, _mm512_set1_epi8(BUSTER_TYPED_JUMP));
            const __mmask64 brought_values = _mm512_cmpeq_epi8_mask(kinds, _mm512_set1_epi8(BUSTER_TYPED_JUMP_VALUE));
            const __m512i arrivals_depth = _mm512_add_epi8(_mm512_sub_epi8(depth, _mm512_maskz_mov_epi8(~jumps, one)), _mm512_maskz_mov_epi8(brought_values, one));
            const __mmask64 empty = controls & _mm512_cmpeq_epi8_mask(arrivals_depth, zero);
            for (uint32_t q = 0; q < 4; q += 1)
            {
                const __mmask16 quarter = (__mmask16)(empty >> (16 * q));
                _mm512_storeu_si512(zero_targets + zero_count, _mm512_maskz_compress_epi32(quarter, block->words[q]));
                zero_count += (uint32_t)__builtin_popcount(quarter);
            }
            bool failed = false;
            // The lanes' depths, producers and classes for the checks that take them a lane at a time, the arrivals' that
            // bring values and the calls' that pop earlier blocks' values, where the block has them.
            const __mmask64 far_reached = lanes & _mm512_cmpneq_epi8_mask(expectations, _mm512_set1_epi8((char)BUSTER_TIER0_SCAN_UNREACHED)) &
                                          _mm512_test_epi8_mask(expectations, expectations);
            uint8_t depth_lanes[64] __attribute__((aligned(64)));
            uint8_t kind_lanes[64] __attribute__((aligned(64)));
            uint8_t class_lanes[64] __attribute__((aligned(64)));
            uint8_t first_lanes[64] __attribute__((aligned(64)));
            uint8_t second_lanes[64] __attribute__((aligned(64)));
            uint8_t top_lanes[64] __attribute__((aligned(64)));
            uint8_t reached_lanes[64] __attribute__((aligned(64)));
            if (((controls & ~empty) | far_reached | block->carried_calls) != 0)
            {
                _mm512_store_si512(depth_lanes, depth);
                _mm512_store_si512(kind_lanes, kinds);
                _mm512_store_si512(class_lanes, classes);
                _mm512_store_si512(first_lanes, block->first);
                _mm512_store_si512(second_lanes, block->second);
                _mm512_store_si512(top_lanes, top);
                _mm512_store_si512(reached_lanes, block->reached);
            }
            // The others: forward, the depth, the producer just below what they may differ in (of the top for a JUMP, which
            // pops nothing, and of the one below for a branch's and a JUMP_VALUE's) and the class of the value a
            // JUMP_VALUE brings, against the target's own where the block holds it (`near`), and otherwise against the first
            // forward arrival's, which the target's block checks; backward, the scalar validator's.
            __mmask64 near = 0;
            for (uint64_t pending = controls & ~empty; valid && pending != 0; pending &= pending - 1)
            {
                const uint32_t lane = (uint32_t)__builtin_ctzll(pending);
                const uint32_t entry = first + lane;
                const uint32_t target = (uint32_t)function->values[entry];
                const uint32_t popped = kind_lanes[lane] != BUSTER_TYPED_JUMP ? 1 : 0;
                const uint32_t brings = kind_lanes[lane] == BUSTER_TYPED_JUMP_VALUE ? 1 : 0;
                const uint32_t arrival = depth_lanes[lane] - popped + brings;
                const uint32_t below = tier0_scan_producer(first, (popped != 0 ? second_lanes : first_lanes)[lane], depth_lanes[lane], 1 + popped, stack_producers);
                const uint32_t value_class = brings != 0 ? class_lanes[lane] : 0;
                const bool forward = target > entry;
                const bool inside = forward && target < first + live;
                const uint32_t at = (target - first) & 63;
                const uint32_t at_below = tier0_scan_producer(first, (brings != 0 ? second_lanes : first_lanes)[at], depth_lanes[at], 1 + brings, stack_producers);
                failed |= inside && (depth_lanes[at] != arrival || at_below != below || (brings != 0 && top_lanes[at] != value_class));
                near |= (__mmask64)(inside ? 1 : 0) << at;
                const uint64_t brought = below | (uint64_t)brings << 32 | (uint64_t)value_class << 40;
                const bool far = forward && !inside;
                const uint32_t old = expected[target];
                const bool fresh = old == BUSTER_TIER0_SCAN_UNREACHED;
                // What the first forward arrival there brought, written with its depth (`arrivals` holds nothing elsewhere).
                const uint64_t old_brought = fresh ? 0 : arrivals[target];
                failed |= (far && !fresh && (old != arrival || old_brought != brought)) || !forward;
                expected[target] = (uint8_t)(far && fresh ? arrival : old);
                arrivals[target] = far && fresh ? brought : old_brought;
            }
            // The targets' depths: 0 where an arrival brings nothing else; from earlier blocks' other arrivals, theirs, and
            // the same producer below what they bring and the same value a JUMP_VALUE brings; and code no path reaches
            // before a target, after a jump or a return, at depth 0, where tier0_validate_scalar starts again.
            const __mmask64 arrived = lanes & _mm512_cmpneq_epi8_mask(expectations, _mm512_set1_epi8((char)BUSTER_TIER0_SCAN_UNREACHED));
            refused |= arrived & _mm512_cmpneq_epi8_mask(expectations, depth);
            refused |= lanes & _mm512_test_epi8_mask(tier0_lookup(tier0_scan_sides, previous_kinds), _mm512_set1_epi8(BUSTER_TIER0_SIDE_TRANSFER)) & ~(arrived | near) &
                       _mm512_test_epi8_mask(depth, depth);
            valid = valid && refused == 0 && !failed;
            for (uint64_t pending = far_reached; valid && pending != 0; pending &= pending - 1)
            {
                const uint32_t lane = (uint32_t)__builtin_ctzll(pending);
                const uint64_t brought = arrivals[first + lane];
                const uint32_t brings = (uint32_t)(brought >> 32) & 1;
                const uint32_t below = tier0_scan_producer(first, (brings != 0 ? second_lanes : first_lanes)[lane], depth_lanes[lane], 1 + brings, stack_producers);
                failed |= below != (uint32_t)brought || (brings != 0 && top_lanes[lane] != (uint8_t)(brought >> 40));
            }
            // With more than 128 calls or arguments, the short calls' operands by gathers: each call's base (call_bases),
            // and its operands' classes (argument_words), once the block's kinds, classes, values and depths passed (the
            // gathers' indices are its calls' numbers).
            for (uint32_t q = 0; valid && !few_operands && q < 4; q += 1)
            {
                const __mmask16 quarter = (__mmask16)(block->short_calls >> (16 * q));
                if (quarter != 0)
                {
                    const __mmask16 single = (__mmask16)(block->one_operand >> (16 * q));
                    const __mmask16 indirect = (__mmask16)(block->indirect_calls >> (16 * q));
                    const __m512i bases = _mm512_mask_i32gather_epi32(zero, quarter, block->words[q], (const void*)call_bases, 4);
                    const __m512i operand_first = _mm512_mask_mov_epi32(_mm512_mask_i32gather_epi32(zero, quarter & ~indirect, bases, (const void*)argument_words, 4), indirect,
                                                                        _mm512_set1_epi32(BUSTER_TYPED_CLASS_U64));
                    const __m512i operand_second = _mm512_mask_i32gather_epi32(zero, quarter & ~single, _mm512_add_epi32(bases, _mm512_set1_epi32(1)), (const void*)argument_words, 4);
                    const __m512i top_classes = _mm512_cvtepu8_epi32(tier0_scan_quarter(top, q));
                    const __m512i second_classes = _mm512_cvtepu8_epi32(tier0_scan_quarter(second, q));
                    failed |= _mm512_mask_cmpneq_epi32_mask(single, top_classes, operand_first) != 0;
                    failed |= _mm512_mask_cmpneq_epi32_mask(quarter & ~single, top_classes, operand_second) != 0;
                    failed |= _mm512_mask_cmpneq_epi32_mask(quarter & ~single, second_classes, operand_first) != 0;
                }
            }
            // With more than 128 calls or arguments, the long calls' operands the block's lanes push by gathers, once the
            // block's kinds, classes, values and depths passed (the gathers' indices are theirs).
            for (uint32_t q = 0; valid && !few_operands && q < 4; q += 1)
            {
                const __mmask16 quarter = (__mmask16)(block->fed >> (16 * q));
                if (quarter != 0)
                {
                    const __mmask16 callee = (__mmask16)(block->callees >> (16 * q));
                    const __m512i call = tier0_scan_dwords_at(block->words, block->consumers, q);
                    const __m512i at = _mm512_add_epi32(_mm512_mask_i32gather_epi32(zero, quarter, call, (const void*)call_bases, 4), _mm512_cvtepu8_epi32(tier0_scan_quarter(block->places, q)));
                    const __m512i wanted = _mm512_mask_mov_epi32(_mm512_mask_i32gather_epi32(zero, quarter & ~callee, at, (const void*)argument_words, 4), callee, _mm512_set1_epi32(BUSTER_TYPED_CLASS_U64));
                    failed |= _mm512_mask_cmpneq_epi32_mask(quarter, wanted, _mm512_cvtepu8_epi32(tier0_scan_quarter(classes, q))) != 0;
                }
            }
            // A long call that pops values of earlier blocks: its operands from the carried stack below the lowest place the
            // lanes before it reached and above it the values those lanes left, in order.
            for (uint64_t pending = block->carried_calls; valid && pending != 0; pending &= pending - 1)
            {
                const uint32_t lane = (uint32_t)__builtin_ctzll(pending);
                const uint32_t call = (uint32_t)function->values[first + lane];
                uint32_t count_operands = 0;
                const __m512i wanted = tier0_scan_call_operands(function, call, &count_operands);
                const int32_t at = (int32_t)depth_lanes[lane];
                // Below the stack's bottom (an operand it doesn't have), the call is refused already: its places from 0.
                const int32_t bottom = at >= (int32_t)count_operands ? at - (int32_t)count_operands : 0;
                const int32_t lowest_place = (int32_t)base + (int8_t)reached_lanes[lane];
                const int32_t below = (lowest_place < at ? lowest_place : at) - bottom;
                const uint32_t kept = below > 0 ? (uint32_t)below : 0;
                const __m512i held_below = _mm512_maskz_permutexvar_epi8(_bzhi_u64(~0ull, kept), _mm512_add_epi8(lane_indices, _mm512_set1_epi8((char)bottom)), carried);
                const __mmask64 earlier = _bzhi_u64(~0ull, lane);
                const __m512i held = _mm512_maskz_compress_epi8(block->pushes & earlier & _mm512_cmplt_epi8_mask(floors, tier0_scan_later_floors(floors, earlier)), classes);
                const __m512i inside = _mm512_permutexvar_epi8(_mm512_add_epi8(lane_indices, _mm512_set1_epi8((char)(bottom - lowest_place))), held);
                const __m512i stack = _mm512_mask_blend_epi8(_bzhi_u64(~0ull, kept), inside, held_below);
                failed |= _mm512_mask_cmpneq_epi8_mask(_bzhi_u64(~0ull, count_operands), stack, wanted) != 0;
            }
            // A global entry's symbol's access, where the function has the column.
            if (function->symbol_access != 0)
            {
                for (uint64_t pending = block->globals; pending != 0; pending &= pending - 1)
                {
                    failed |= function->symbol_access[(uint32_t)function->values[first + (uint32_t)__builtin_ctzll(pending)]] >= BUSTER_TIER0_ACCESSES;
                }
            }
            valid = valid && refused == 0 && !failed;
            const uint32_t left_depth = (uint32_t)((int32_t)base + block->effect);
            if (valid && left_depth != 0)
            {
                // The values the block leaves on the stack, onto the carried stack, in order from the lowest place the block
                // reached. An empty stack carries nothing.
                const uint32_t place = base + (uint32_t)block->reach;
                const __m512i left_classes = _mm512_maskz_compress_epi8(block->left, classes);
                carried = _mm512_mask_blend_epi8(~_bzhi_u64(~0ull, place), carried, _mm512_permutexvar_epi8(_mm512_sub_epi8(lane_indices, _mm512_set1_epi8((char)place)), left_classes));
                uint32_t offset = 64 + place;
                for (uint32_t q = 0; q < 4; q += 1)
                {
                    const __mmask16 quarter = (__mmask16)(block->left >> (16 * q));
                    const __m512i producers = _mm512_add_epi32(_mm512_set1_epi32((int)(first + 16 * q)), _mm512_cvtepu8_epi32(tier0_scan_quarter(lane_indices, 0)));
                    _mm512_storeu_si512(stack_producers + offset, _mm512_maskz_compress_epi32(quarter, producers));
                    offset += (uint32_t)__builtin_popcount(quarter);
                }
            }
            if (valid)
            {
                base = left_depth;
                valid = base <= BUSTER_TIER0_SCAN_DEPTH;
                previous_kind = tier0_scan_lane(kinds, live - 1);
                previous_class = tier0_scan_lane(classes, live - 1);
            }
        }
    }
    // The end, where no value is left and a function returning an aggregate never arrives (its RETURNs leave the address
    // the epilogue reads).
    // The targets of the arrivals that bring depth 0 alone at it, 16 at a time: the end, or an entry at depth 0.
    bool ended = false;
    for (uint32_t k = 0; valid && k < zero_count; k += 16)
    {
        // A remaining count past 255 keeps every lane (_bzhi_u32 reads its index's low byte alone).
        const __mmask16 quarter = zero_count - k >= 16 ? (__mmask16)0xffff : (__mmask16)_bzhi_u32(0xffff, zero_count - k);
        const __m512i targets = _mm512_maskz_loadu_epi32(quarter, (const void*)(zero_targets + k));
        const __mmask16 end = quarter & _mm512_cmpeq_epi32_mask(targets, _mm512_set1_epi32((int)count));
        // A dword at each target's depth (depths has 64 bytes past the last entry), its low byte the depth.
        const __m512i at = _mm512_mask_i32gather_epi32(zero, quarter & ~end, targets, (const void*)depths, 1);
        valid = _mm512_mask_test_epi32_mask(quarter & ~end, at, _mm512_set1_epi32(0xff)) == 0;
        ended |= end != 0;
    }
    if (valid)
    {
        const bool falls = count == 0 || (tier0_scan_sides[function->kinds[count - 1]] & BUSTER_TIER0_SIDE_TRANSFER) == 0;
        const bool jumped = expected[count] != BUSTER_TIER0_SCAN_UNREACHED || ended;
        valid = base == 0 && (expected[count] == BUSTER_TIER0_SCAN_UNREACHED || expected[count] == 0) && !(aggregate && (falls || jumped));
    }
    scratch_end(scratch);
    return valid;
}

// tier0_validate's body, for a function without segment overrides: the vector path, and the scalar validator for the
// verdict and the rule of a stream it doesn't take (#3394: every function, small ones too, takes the vector path first).
static Tier0Check tier0_validate_entries(const Tier0Function* function)
{
    Tier0Check check;
    memset(&check, 0, sizeof(check));
    if (!tier0_validate_accepts(function))
    {
        check = tier0_validate_scalar_entries(function);
    }
    return check;
}

// tier0_validate of a function with segment overrides (#1447,
// Tier0Function.segments), out of line: its overrides (tier0_segments_strip), then its stripped copy on the path's own
// passes.
static __attribute__((noinline)) Tier0Check tier0_validate_segments(const Tier0Function* function)
{
    Tier0Check check;
    memset(&check, 0, sizeof(check));
    Scratch scratch = scratch_begin(0);
    uint64_t* values = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint64_t, (uint64_t)function->count + 1);
    uint8_t* segments = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint8_t, (uint64_t)function->count + 1);
    if (values == 0 || segments == 0)
    {
        check.error = TIER0_ERROR_MEMORY;
    }
    else
    {
        tier0_segments_strip(function, values, segments);
        Tier0Function stripped = *function;
        stripped.values = values;
        stripped.segments = false;
        stripped.volatiles = false;
        check = tier0_validate_entries(&stripped);
    }
    scratch_end(scratch);
    return check;
}

static Tier0Check tier0_validate(const Tier0Function* function)
{
    return __builtin_expect(function->segments || function->volatiles, 0) ? tier0_validate_segments(function) : tier0_validate_entries(function);
}

// ---------------------------------------------------------------------------------------------------------------------
// What the stream's other consumers share with Tier 0 (#5003): the IR lowering (ir_lower.c), the interpreter, the C
// lowering and Tier 1 read these of a stream as Tier 0's code generation does.

// Whether an integer class is signed.
static bool tier0_class_signed(uint32_t class)
{
    return class == BUSTER_TYPED_CLASS_I8 || class == BUSTER_TYPED_CLASS_I16 || class == BUSTER_TYPED_CLASS_I32 || class == BUSTER_TYPED_CLASS_I64;
}

// Which stack a class's values live on: 0 for none (VOID), 1 for the integer stack, 2 for the floating one.
// The stack a class's values take: 1 the integer one (and the memory classes' and vectors', in their slots), 2 the
// floating one, and 0 none: VOID's, and a mask's (#179), whose stack is its own (Tier0Entries.mask_depths).
static uint32_t tier0_stack(uint32_t class)
{
    return tier0_class_floating(class) ? 2 : class == BUSTER_TYPED_CLASS_VOID || class == BUSTER_TYPED_CLASS_MASK ? 0 : 1;
}

// Whether the function keeps registers for its caller past System V's callee-saved ones (Tier0Function.preserve_general).
static bool tier0_preserving(const Tier0Function* function)
{
    return function->preserve_general != 0 || function->preserve_vectors != 0 || function->preserve_mask_bytes != 0;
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

// A COPY's `value` (typed_stream.h): whether it is a move (past BUSTER_TIER0_MAX_COPY_BYTES), a move's `value` of
// `bytes` in pieces of `width` (16, 32 or 64), and its bytes, its pieces' log2 and its pieces' count.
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

// Whether call `call` passes Swift's error register (Tier0Function.context_call_registers' BUSTER_TIER0_SWIFT_ERROR_REGISTER):
// one of its arguments arrives in r12.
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

#endif
