// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Scalar shared-IR execution oracle. Include after ir_validate.c, interpreter.c and interpreter_native.c. Values preserve
// exact two-word payloads; frames, slots, phi snapshots and arguments live in the caller's arena. Calls never use
// the host call stack. All phis read the predecessor state before any destination phi is written. Native calls are
// the explicit host boundary. No execution-speed claim is made for this deliberately scalar reference consumer.
// Execution verifies whole-function structure and reachable SSA dominance, then diagnoses undefined dynamic uses.
// Unreachable uses impose no cross-block dominance requirement. Checked memory honors promised alignment; volatile transfers are ordered
// byte accesses, including exactly ten bytes for f80. Input/program views and native extension slices outlive execution.
// Scalar payload helpers live in interpreter_value.c, shared with the typed front without IR lowering.
// Layout: symbol lookup; frame preparation; scalar operations; ir_interpret.

// A function and its symbol; `labels`, the producer's symbols of its labels in IrFunction.labels' order (label_count of
// them), or null for a function whose labels' addresses nothing takes. A label's address is its labels entry's, which
// only br_indirect reads. A call with by-value aggregates' ABI records (#131) passes each aggregate as a copy its callee
// owns, and a result through a hidden pointer or from the bytes its callee returns the address of; a variadic definition
// finds its anchors laid out from its call's arguments (#148). An entry with records of its own, or variadic, is refused.
typedef struct IrInterpreterFunction IrInterpreterFunction;
struct IrInterpreterFunction
{
    SymbolId symbol;
    const IrFunction* function;
    const SymbolId* labels;
};

typedef struct IrInterpreterProgram IrInterpreterProgram;
struct IrInterpreterProgram
{
    const IrInterpreterFunction* functions;
    uint32_t function_count;
    const InterpreterBinding* bindings;
    uint32_t binding_count;
    const InterpreterNativeBinding* natives;
    uint32_t native_count;
    // Optional ABI extension slices, one per native binding. Signless IR i8/i16 types cannot encode a C
    // prototype's signedness. Each supplied slice covers the actual arguments and uses AbiExtend values.
    const uint8_t* const* native_extensions;
};

typedef struct IrInterpreterFrame IrInterpreterFrame;
struct IrInterpreterFrame
{
    const IrFunction* function;
    InterpreterValue* values;
    // Only vector definitions have a wide payload. Masks stay in the existing two-word scalar values.
    uint32_t* vector_indices;
    IrSimdValue* vector_values;
    IrSimdValue* vector_phis;
    uint8_t* defined;
    InterpreterValue* arguments;
    uint64_t* slots;
    InterpreterValue* phi_values;
    uint8_t* phi_defined;
    uint64_t arena_mark;
    uint32_t instruction;
    uint32_t block;
    uint32_t destination;
    uint32_t function_index;
    uint32_t value_charge;
    InterpreterStack dynamic;
};

#include "ir_interpreter_simd.c"

static uint32_t ir_interpreter_find_function(const IrInterpreterProgram* program, SymbolId symbol, uint64_t address, bool indirect)
{
    uint32_t result = UINT32_MAX;
    for (uint32_t f = 0; f < program->function_count && result == UINT32_MAX; f += 1)
    {
        const IrInterpreterFunction* binding = &program->functions[f];
        if (indirect ? address == (uintptr_t)binding->function : symbol == binding->symbol)
        {
            result = f;
        }
    }
    return result;
}

// IR pointer and pointer-width integer arguments can carry interpreted-function tokens. Neither is host code;
// refuse them before the host can invoke or retain one as a callback. This is deliberately the same conservative
// scalar boundary as the typed front, not a provenance check of aggregates or memory reachable through pointers.
static bool ir_interpreter_native_arguments(const IrInterpreterProgram* program, const uint16_t* types, const InterpreterValue* arguments, const IrPassed* places, uint32_t count)
{
    bool valid = true;
    for (uint32_t a = 0; valid && a < count; a += 1)
    {
        const uint16_t type = types[a];
        if ((places == 0 || places[a].size == 0) && (type == IR_PTR || type == IR_I64))
        {
            valid = ir_interpreter_find_function(program, 0, arguments[a].low, true) == UINT32_MAX;
        }
    }
    return valid;
}

static const InterpreterNativeBinding* ir_interpreter_find_native(const IrInterpreterProgram* program, SymbolId symbol, uint64_t address, bool indirect)
{
    const InterpreterNativeBinding* result = 0;
    for (uint32_t n = 0; n < program->native_count && result == 0; n += 1)
    {
        const InterpreterNativeBinding* binding = &program->natives[n];
        if (indirect ? address == (uintptr_t)binding->address : symbol == binding->symbol)
        {
            result = binding;
        }
    }
    return result;
}

// The address a symbol names, a function's, a native's, a label's or a data binding's, and whether it names one: returned
// rather than written through a pointer, so that ir_interpret's value stays out of memory (#2758, interpreter_load_value).
typedef struct IrInterpreterAddress IrInterpreterAddress;
struct IrInterpreterAddress
{
    uint64_t address;
    bool found;
};

static IrInterpreterAddress ir_interpreter_symbol_address(const IrInterpreterProgram* program, SymbolId symbol)
{
    const uint32_t function = ir_interpreter_find_function(program, symbol, 0, false);
    const InterpreterNativeBinding* native = ir_interpreter_find_native(program, symbol, 0, false);
    IrInterpreterAddress result = { 0 };
    if (function != UINT32_MAX)
    {
        result.address = (uintptr_t)program->functions[function].function;
        result.found = true;
    }
    else if (native != 0)
    {
        result.address = (uintptr_t)native->address;
        result.found = true;
    }
    else
    {
        for (uint32_t f = 0; f < program->function_count && !result.found; f += 1)
        {
            const IrInterpreterFunction* binding = &program->functions[f];
            for (uint32_t k = 0; binding->labels != 0 && binding->function != 0 && k < binding->function->label_count && !result.found; k += 1)
            {
                if (binding->labels[k] == symbol)
                {
                    result.address = (uintptr_t)&binding->function->labels[k];
                    result.found = true;
                }
            }
        }
        for (uint32_t b = 0; b < program->binding_count && !result.found; b += 1)
        {
            if (program->bindings[b].symbol == symbol)
            {
                result.address = (uintptr_t)program->bindings[b].bytes;
                result.found = true;
            }
        }
    }
    return result;
}

// log2 of the entries of a run's symbols (IrInterpreterSymbol).
#define BUSTER_IR_INTERPRETER_SYMBOLS_LOG2 8u

// What a symbol names in a run's program, which doesn't change while it runs: its address and whether it has one
// (ir_interpreter_symbol_address's), and the function or native a direct call of it reaches (UINT32_MAX and 0 for
// none). A run keeps the symbols its steps named, each at its entry (ir_interpreter_symbol), so that a symbol's
// address or a call's target is the program's search once a run, rather than at every step that names it: a C
// program's lowered IR takes a global's address at each access, and the searches go through every function, native,
// label and binding (#2758).
typedef struct IrInterpreterSymbol IrInterpreterSymbol;
struct IrInterpreterSymbol
{
    // The symbol plus 1, 0 for an entry no symbol has filled.
    uint64_t key;
    uint64_t address;
    const InterpreterNativeBinding* native;
    uint32_t function;
    bool found;
};

// The index of `symbol`'s entry in a run's symbols: its multiplicative hash's top bits, so that a program's consecutive
// symbols spread across the entries.
static uint32_t ir_interpreter_symbol_entry(SymbolId symbol)
{
    return (uint32_t)(symbol * UINT32_C(0x9e3779b9)) >> (32 - BUSTER_IR_INTERPRETER_SYMBOLS_LOG2);
}

// `symbol`'s entry in `symbols` (1 << BUSTER_IR_INTERPRETER_SYMBOLS_LOG2 of them, zeroed at the run's start), filled
// from the program where another symbol, or none, holds it.
static const IrInterpreterSymbol* ir_interpreter_symbol(const IrInterpreterProgram* program, IrInterpreterSymbol* symbols, SymbolId symbol)
{
    IrInterpreterSymbol* entry = &symbols[ir_interpreter_symbol_entry(symbol)];
    const uint64_t key = (uint64_t)symbol + 1;
    if (entry->key != key)
    {
        const uint32_t function = ir_interpreter_find_function(program, symbol, 0, false);
        const IrInterpreterAddress address = ir_interpreter_symbol_address(program, symbol);
        entry->key = key;
        entry->address = address.address;
        entry->native = function == UINT32_MAX ? ir_interpreter_find_native(program, symbol, 0, false) : 0;
        entry->function = function;
        entry->found = address.found;
    }
    return entry;
}

// An instruction as ir_interpret's step reads it (#2758): its operation, type and operands, and what the step would
// otherwise work out from them again at every step. `operands` is ir_value_mask's bits, from the operand tables and
// which optional operands are present; `flags` says whether its type is a vector's and whether it is a scalar load or
// store of one of its frame's slots, which no other registered memory overlaps (BUSTER_IR_INTERPRETER_STEP_SLOT);
// `width` is its value's bits (ir_type_bits', all of them from 128 up), which an operation computes with, or a void
// store's stored value's bits, which size a slot's access.
// Two words read at once, rather than five columns, three compares and two tables, each of whose loads and compares
// a sanitizer's build checks by itself (they were the step's costliest lines under MemorySanitizer), and rather than
// a field at a time, each load of which ThreadSanitizer's build makes a call into its runtime.
typedef struct IrInterpreterStep IrInterpreterStep;
struct IrInterpreterStep
{
    // The operation (bits 0 to 7), its type (8 to 15), `operands` (16 to 18), `flags` (19 to 23), `width` (24 to 31)
    // and its operand a (32 to 63).
    uint64_t head;
    // Its operands b (bits 0 to 31) and c (32 to 63).
    uint64_t tail;
};

#define BUSTER_IR_INTERPRETER_STEP_VECTOR 1u
#define BUSTER_IR_INTERPRETER_STEP_SLOT 2u

// A function's immutable frame requirements, found at its first verification in a run and reused on recursive calls,
// and its instructions' steps, decoded then into `steps` where the run gave the layout an array of its function's
// instruction count (ir_interpret's, which outlives every frame), or none.
typedef struct IrInterpreterLayout IrInterpreterLayout;
struct IrInterpreterLayout
{
    IrInterpreterStep* steps;
    uint32_t max_phis;
    bool verified;
    bool simd;
};

// A verified function's steps (IrInterpreterStep). A load or a void store is a slot's where its address is a
// stack_addr of a slot of the frame's own (no register save or overflow area, which an anchor offsets or a call sizes),
// its bytes, an ordinary scalar's (neither observable nor in a segment, nor a vector's), fit in the slot, and the
// alignment it promises is at most the slot's: the address is then the slot's first byte (the stack_addr's value, which
// dominates the access), aligned as the slot is, and the access lies in the slot's registered memory, writable, that
// ir_interpreter_frame registered for the frame's whole life and that overlaps no other.
static void ir_interpreter_decode(const IrFunction* function, IrInterpreterStep* steps)
{
    const uint32_t count = function->instruction_count;
    for (uint32_t i = 0; i < count; i += 1)
    {
        const uint8_t op = function->op[i];
        const uint8_t type = function->type[i];
        const uint32_t a = function->a[i];
        const uint32_t b = function->b[i];
        const uint32_t c = function->c[i];
        const uint32_t present = (uint32_t)(a != BUSTER_IR_NONE) | (uint32_t)(b != BUSTER_IR_NONE) << 1 | (uint32_t)(c != BUSTER_IR_NONE) << 2;
        uint32_t flags = ir_vector_type(type) ? BUSTER_IR_INTERPRETER_STEP_VECTOR : 0;
        const bool stored = op == IR_STORE && type == IR_VOID && b < count;
        const uint8_t memory_type = stored ? function->type[b] : type;
        const uint32_t bits = ir_type_bits[memory_type];
        const bool access = (op == IR_LOAD || stored) && a < count && function->op[a] == IR_STACK_ADDR && function->a[a] < function->slot_count;
        if (access)
        {
            const IrSlot slot = function->slots[function->a[a]];
            const uint64_t bytes = (bits + 7) / 8;
            const uint32_t alignment_log2 = function->alignment_log2[i];
            const bool plain = (slot.flags & (BUSTER_IR_SLOT_REGISTER_SAVE_AREA | BUSTER_IR_SLOT_OVERFLOW_AREA)) == 0;
            const bool ordinary = (function->flags[i] & (BUSTER_IR_OBSERVABLE | BUSTER_IR_SEGMENT)) == 0 && !ir_vector_type(memory_type);
            const bool aligned = alignment_log2 < 32 && (UINT64_C(1) << alignment_log2) <= slot.alignment;
            flags |= plain && ordinary && aligned && bytes <= slot.size ? BUSTER_IR_INTERPRETER_STEP_SLOT : 0;
        }
        // Three operand bits (a, b, c), all the operand tables have: the flags come past them.
        const uint64_t operands = (ir_operand_table[op] | (ir_optional_table[op] & present)) & 7;
        const uint64_t width = bits < 128 ? bits : 128;
        steps[i].head = (uint64_t)op | (uint64_t)type << 8 | operands << 16 | (uint64_t)flags << 19 | width << 24 | (uint64_t)a << 32;
        steps[i].tail = (uint64_t)b | (uint64_t)c << 32;
    }
}

// In verified IR every phi belongs to a non-entry block's prefix, and every block ends in a terminator. Only a
// block with a phi at the current maximum can raise it. Find its first non-phi in the remaining sorted range.
static uint32_t ir_interpreter_max_phis(const IrFunction* function)
{
    uint32_t max_phis = 0;
    for (uint32_t b = 1; b < function->block_count; b += 1)
    {
        const uint32_t begin = function->block_offsets[b];
        uint32_t end = function->block_offsets[b + 1] - 1;
        if (max_phis < end - begin && function->op[begin + max_phis] == IR_PHI)
        {
            uint32_t first = begin + max_phis + 1;
            while (first < end)
            {
                const uint32_t mid = first + (end - first) / 2;
                if (function->op[mid] == IR_PHI)
                {
                    first = mid + 1;
                }
                else
                {
                    end = mid;
                }
            }
            max_phis = first - begin;
        }
    }
    return max_phis;
}

static IrCheck ir_interpreter_verified(const IrFunction* function, IrInterpreterLayout* layout, Arena* arena)
{
    const IrCheck verified = layout->verified ? ir_check(IR_OK, BUSTER_IR_NONE, 0) : ir_verify_complete(function, arena);
    if (!layout->verified && verified.error == IR_OK)
    {
        layout->max_phis = ir_interpreter_max_phis(function);
        layout->simd = ir_function_has_simd(function);
        layout->verified = true;
        if (layout->steps != 0)
        {
            ir_interpreter_decode(function, layout->steps);
        }
    }
    return verified;
}

// A variadic definition's incoming arguments (#148), named and unnamed, as its call passes them: each one's value (an
// aggregate's the address of its bytes, its place's size nonzero), IR type and place, the bytes of the call's argument
// area and its alignment, rsp's at the call (2^stack_alignment_log2, which a va_arg of an argument aligned past 16 rounds
// its address up to), and a result's hidden pointer, which rdi holds.
typedef struct IrInterpreterIncoming IrInterpreterIncoming;
struct IrInterpreterIncoming
{
    const InterpreterValue* values;
    const uint16_t* types;
    const IrPassed* places;
    uint32_t count;
    uint64_t stack_bytes;
    uint64_t hidden;
    uint8_t stack_alignment_log2;
    bool has_hidden;
};

// The most a call's argument area is aligned to (AbiCall.stack_alignment_log2), Tier 0's and Tier 1's bound: a call
// aligned past it is refused.
#define BUSTER_IR_INTERPRETER_MAX_STACK_ALIGNMENT_LOG2 30u

// An object representation's copy (#131's aggregates by value): `size` bytes from `source` to `destination` and each
// byte's definedness with them, both in registered memory where memory is checked, the destination writable.
static InterpreterStatus ir_interpreter_copy(InterpreterRuntime* runtime, uint64_t destination, uint64_t source, uint64_t size)
{
    InterpreterNativeRange from = {
        0
    };
    InterpreterNativeRange to = {
        0
    };
    const bool ranges = interpreter_native_range(runtime, source, size, false, &from) && interpreter_native_range(runtime, destination, size, true, &to);
    const InterpreterStatus status = ranges ? INTERPRETER_OK : INTERPRETER_MEMORY;
    if (ranges && size != 0)
    {
        memmove((void*)(uintptr_t)destination, (const void*)(uintptr_t)source, size);
        if (to.memory != 0 && to.memory->defined != 0)
        {
            if (from.memory != 0 && from.memory->defined != 0)
            {
                memmove(to.memory->defined + to.offset, from.memory->defined + from.offset, size);
            }
            else
            {
                memset(to.memory->defined + to.offset, 1, size);
            }
        }
    }
    return status;
}

// The anchors of a variadic definition's frame (#148) as its entry finds them: the register save area holding the
// argument registers (rdi to r9, then xmm0 to xmm7's low eightbytes), and the overflow area the call's argument area
// past the named arguments'; each argument's bytes where its place puts them (an aggregate's from its memory), and only
// those bytes defined. INTERPRETER_INVALID for a place outside them.
static InterpreterStatus ir_interpreter_anchors(const IrInterpreterIncoming* incoming, InterpreterRuntime* runtime, const InterpreterNativeArea* area)
{
    InterpreterStatus status = INTERPRETER_OK;
    if (incoming->has_hidden)
    {
        const uint8_t all[8] = { 1, 1, 1, 1, 1, 1, 1, 1 };
        interpreter_native_store(area->registers, area->registers_defined, (const uint8_t*)&incoming->hidden, all, sizeof(incoming->hidden));
    }
    for (uint32_t i = 0; status == INTERPRETER_OK && i < incoming->count; i += 1)
    {
        const IrPassed place = incoming->places[i];
        const uint16_t type = incoming->types[i];
        bool placed = false;
        if (place.size != 0)
        {
            InterpreterNativeRange range = {
                0
            };
            const uint64_t address = incoming->values[i].low;
            placed = interpreter_native_range(runtime, address, place.size, false, &range);
            const uint8_t* defined = range.memory != 0 && range.memory->defined != 0 ? range.memory->defined + range.offset : 0;
            placed = placed && interpreter_native_put(area, place.location, (const uint8_t*)(uintptr_t)address, defined, place.size);
            status = placed ? INTERPRETER_OK : INTERPRETER_MEMORY;
        }
        else
        {
            // A scalar's register or slot: its value's bytes defined, the rest of its 8 (16 for an i128 or a long double)
            // not, as a register's bits past a narrower value aren't.
            const uint32_t value_bytes = (ir_type_bits[type] + 7) / 8;
            uint8_t defined[16] = {
                0
            };
            memset(defined, 1, value_bytes);
            placed = interpreter_native_put(area, place.location, (const uint8_t*)&incoming->values[i], defined, type == IR_I128 || type == IR_F80 ? 16 : 8);
            status = placed ? INTERPRETER_OK : INTERPRETER_INVALID;
        }
    }
    return status;
}

static InterpreterStatus ir_interpreter_frame(IrInterpreterFrame* frame, const IrInterpreterProgram* program, uint32_t function_index, const InterpreterValue* arguments, uint32_t count, const IrInterpreterIncoming* incoming, uint32_t destination, uint32_t owner, const InterpreterOptions* options, uint64_t active_values, uint64_t active_locals, InterpreterRuntime* runtime, IrInterpreterLayout* layout, Arena* arena)
{
    const IrFunction* function = program->functions[function_index].function;
    const uint64_t mark = arena->length;
    const bool check_undefined = runtime->check_undefined;
    InterpreterStatus status = INTERPRETER_OK;
    IrCheck verified = { .error = IR_ERROR_STRUCTURE };
    if (function != 0)
    {
        verified = ir_interpreter_verified(function, layout, arena);
    }
    const bool simd = verified.error == IR_OK && layout->simd;
    if (verified.error == IR_ERROR_MEMORY)
    {
        status = INTERPRETER_RESOURCE;
    }
    else if (verified.error != IR_OK || function->parameter_count != count || (count != 0 && arguments == 0) || function->variadic != (incoming != 0) ||
             (incoming != 0 && incoming->stack_bytes < function->incoming.stack_bytes))
    {
        // A variadic definition's anchors take its call's arguments' places (#148); no other frame takes any.
        status = INTERPRETER_INVALID;
    }
    else if ((simd && !ir_interpreter_simd_supported(function)) || function->asm_body_count != 0)
    {
        // An asm body (#1839) is x86 records too, which the interpreter has no model of.
        status = INTERPRETER_UNSUPPORTED;
    }
    else if ((uint64_t)function->instruction_count + count > UINT32_MAX || active_values + function->instruction_count + count > options->max_values)
    {
        status = INTERPRETER_VALUE_LIMIT;
    }
    else if (active_locals + function->slot_count > options->max_locals)
    {
        status = INTERPRETER_RESOURCE;
    }
    if (status == INTERPRETER_OK)
    {
        // Field by field: a compound literal of the frame was a memset and a copy, calls into a sanitizer's runtime at
        // every call (#2758).
        frame->function = function;
        frame->vector_indices = 0;
        frame->vector_values = 0;
        frame->vector_phis = 0;
        frame->arena_mark = mark;
        frame->instruction = 0;
        frame->block = 0;
        frame->destination = destination;
        frame->function_index = function_index;
        frame->value_charge = function->instruction_count + count;
        frame->dynamic.allocation = 0;
        frame->dynamic.saved = 0;
        frame->dynamic.position = 0;
        // The tail of each frame-owned column holds one block's snapshots, separate from every live instruction.
        const uint64_t values = (uint64_t)function->instruction_count + 1;
        frame->values = BUSTER_ARENA_PUSH_ARRAY(arena, InterpreterValue, values + layout->max_phis);
        frame->defined = BUSTER_ARENA_PUSH_ARRAY(arena, uint8_t, values + layout->max_phis);
        frame->arguments = BUSTER_ARENA_PUSH_ARRAY(arena, InterpreterValue, (uint64_t)count + 1);
        frame->slots = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, (uint64_t)function->slot_count + 1);
        if (frame->values == 0 || frame->defined == 0 || frame->arguments == 0 || frame->slots == 0)
        {
            status = INTERPRETER_RESOURCE;
        }
        else
        {
            frame->phi_values = frame->values + values;
            frame->phi_defined = frame->defined + values;
            // The values and their defined bytes start as the arena left them: the verifier proved every reachable use
            // dominated by its definition, so a frame reads only the values it wrote, and ir_interpret reads an
            // instruction's a and b only where ir_value_mask says they are values. Clearing them cost every call
            // (instruction_count + 1) * 17 bytes, most of a small function's call under a sanitizer (#2758).
            for (uint32_t p = 0; p < count; p += 1)
            {
                frame->arguments[p] = interpreter_value_from_integer(interpreter_value_integer(arguments[p]), function->parameter_types[p]);
            }
        }
        if (status == INTERPRETER_OK && simd)
        {
            status = ir_interpreter_simd_storage(frame, arena);
        }
        // A variadic definition's register save area and overflow area among its slots, for its anchors past the loop: in
        // locals of their own, as the anchors' record, whose address ir_interpreter_anchors takes, would be poisoned at
        // every call where it was declared (#2758).
        uint8_t* save_bytes = 0;
        uint8_t* save_defined = 0;
        uint8_t* overflow_bytes = 0;
        uint8_t* overflow_defined = 0;
        uint64_t overflow_capacity = 0;
        // The slots' bytes and, only when checked, their defined bytes, cleared at once past the loop. An unchecked
        // run still starts with zero payloads, but needs no maps for its stores to maintain (#2758).
        uint8_t* const slots_begin = (uint8_t*)arena->base + arena->length;
        for (uint32_t s = 0; s < function->slot_count && status == INTERPRETER_OK; s += 1)
        {
            // The overflow area: the call's argument area, aligned as rsp is at the call (an argument's offset there,
            // its alignment's multiple, is so its address's), its anchor past the named arguments' bytes, which the
            // frame doesn't hold.
            const IrSlot slot = function->slots[s];
            const bool save = (slot.flags & BUSTER_IR_SLOT_REGISTER_SAVE_AREA) != 0;
            const bool overflow = (slot.flags & BUSTER_IR_SLOT_OVERFLOW_AREA) != 0;
            const uint64_t size = overflow ? incoming->stack_bytes : slot.size;
            const uint64_t named = overflow ? function->incoming.stack_bytes : 0;
            uint8_t* bytes = arena_push(arena, size, overflow ? UINT64_C(1) << incoming->stack_alignment_log2 : slot.alignment);
            uint8_t* defined = check_undefined ? BUSTER_ARENA_PUSH_ARRAY(arena, uint8_t, size) : 0;
            if (bytes == 0 || (check_undefined && defined == 0))
            {
                status = INTERPRETER_RESOURCE;
            }
            else
            {
                frame->slots[s] = (uintptr_t)bytes + named;
                const bool added = interpreter_memory_add(runtime, bytes + named, size - named, defined != 0 ? defined + named : 0, true, owner);
                if (!added)
                {
                    status = INTERPRETER_RESOURCE;
                }
                if (save)
                {
                    save_bytes = bytes;
                    save_defined = defined;
                }
                if (overflow)
                {
                    overflow_bytes = bytes;
                    overflow_defined = defined;
                    overflow_capacity = size;
                }
            }
        }
        if (status == INTERPRETER_OK && function->slot_count != 0)
        {
            memset(slots_begin, 0, (uint64_t)((uint8_t*)arena->base + arena->length - slots_begin));
        }
        if (status == INTERPRETER_OK && incoming != 0)
        {
            InterpreterNativeArea anchors = {
                .registers = save_bytes,
                .registers_defined = save_defined,
                .stack = overflow_bytes,
                .stack_defined = overflow_defined,
                .stack_capacity = overflow_capacity,
            };
            // Anchors the function doesn't have take nothing: their bytes go to scratch the frame releases.
            const uint64_t columns = check_undefined ? 2 : 1;
            const uint64_t save_extent = (uint64_t)BUSTER_ABI_SAVE_AREA_BYTES * columns;
            uint8_t* scratch = arena_push(arena, save_extent + incoming->stack_bytes * columns, 16);
            status = scratch == 0 ? INTERPRETER_RESOURCE : INTERPRETER_OK;
            if (status == INTERPRETER_OK && anchors.registers == 0)
            {
                anchors.registers = scratch;
                anchors.registers_defined = check_undefined ? scratch + BUSTER_ABI_SAVE_AREA_BYTES : 0;
            }
            if (status == INTERPRETER_OK && anchors.stack == 0)
            {
                anchors.stack = scratch + save_extent;
                anchors.stack_defined = check_undefined ? anchors.stack + incoming->stack_bytes : 0;
                anchors.stack_capacity = incoming->stack_bytes;
            }
            if (status == INTERPRETER_OK)
            {
                status = ir_interpreter_anchors(incoming, runtime, &anchors);
            }
        }
    }
    if (status != INTERPRETER_OK)
    {
        interpreter_memory_remove_owner(runtime, owner);
        arena_pop_to(arena, mark);
    }
    return status;
}

// A call that passes a static chain (#148, __builtin_call_with_static_chain's): its argument 0's record in r10, which
// isn't a C parameter. The call is taken without it, its ABI records kept past the chain's (*skipped 1, which the records'
// readers add: the others' sizes, places and extension flags), the chain's value into *chain for a native callee's r10
// (an interpreted one can't read r10), and an undefined chain INTERPRETER_UNDEFINED where `check_undefined` asks, as an
// argument's is. Any other call is returned as it is, *skipped 0.
static inline __attribute__((always_inline)) IrCall ir_interpreter_unchained(const IrFunction* function, IrCall call, const InterpreterValue* values, const uint8_t* defined, bool check_undefined,
                                                                             uint64_t* chain, uint32_t* skipped, InterpreterStatus* status)
{
    const IrAbiCall* records = call.abi != 0 ? &function->abi_calls[call.abi - 1] : 0;
    const AbiLocation first = records != 0 && call.argument_count != 0 ? function->passed[records->passed].location : (AbiLocation){ 0 };
    *skipped = 0;
    if (first.kind == BUSTER_ABI_LOCATION_REGISTERS && first.registers[0] == BUSTER_ABI_R10)
    {
        const uint32_t id = function->extra[call.argument_first];
        *status = check_undefined && defined[id] == 0 ? INTERPRETER_UNDEFINED : *status;
        *chain = values[id].low;
        *skipped = 1;
        call.argument_first += 1;
        call.argument_count -= 1;
        call.parameter_count -= call.parameter_count != 0 ? 1 : 0;
        call.type_first += 1;
    }
    return call;
}

// A call's arguments as its interpreted callee takes them (#131, #148), as both functions' records have them: a named
// aggregate's size alike in each (a callee's IGNOREd one, an empty record's, takes a fresh object of its own, whatever the
// call passes, as no bytes pass), and a result's kind; a hidden pointer, the call's destination, as the callee's parameter
// 0; a result in registers that the call has no room for dropped, as a call that doesn't use it drops it; each named
// aggregate as the address of a copy its frame owns (`owner`), aligned as its place in the call's argument area is; and
// for a variadic definition, which only takes the default argument promotions' types past its named parameters, every
// argument's place, its records' or worked out as LLVM's assignment places a scalar, whose register counts must be its
// incoming frame's, and the argument area's alignment. INTERPRETER_INVALID for a call its callee can't take, or whose
// argument area is aligned past BUSTER_IR_INTERPRETER_MAX_STACK_ALIGNMENT_LOG2.
// Keep argument transfer inside the interpreted call handler (#2758).
static inline __attribute__((always_inline)) InterpreterStatus ir_interpreter_arguments(const IrFunction* function, IrCall call, uint32_t skipped, const IrFunction* target, const InterpreterValue* passed, const uint16_t* types, uint64_t destination, uint32_t owner, InterpreterRuntime* runtime, Arena* arena, InterpreterValue* parameters, IrInterpreterIncoming* incoming)
{
    const IrAbiCall* records = call.abi != 0 ? &function->abi_calls[call.abi - 1] : 0;
    const bool check_undefined = runtime->check_undefined;
    // The arguments' records past a static chain's (ir_interpreter_unchained's `skipped`).
    const uint32_t records_first = records != 0 ? records->passed + skipped : 0;
    const uint32_t own = target->parameter_passed;
    const uint32_t result_size = records != 0 ? records->result_size : 0;
    const bool hidden = own != 0 && target->result_abi.kind == BUSTER_ABI_RESULT_MEMORY;
    const bool registers = own != 0 && target->result_size != 0;
    // A variadic call that takes all its arguments as named (IrCall.parameter_count) is the IR lowered from a typed stream,
    // which doesn't keep which are (#134 runs C programs' IR): its named arguments are its callee's parameters, its first.
    // The rest are unnamed, which a variadic definition's frame reads, and a callee without one (a variadic function that
    // never calls va_start, or a function C calls without a prototype, which passes its arguments as a variadic call
    // does) ignores.
    const bool all_named = call.parameter_count == call.argument_count;
    const uint32_t named = call.variadic && all_named && target->parameter_count >= (uint32_t)hidden ? target->parameter_count - hidden : call.parameter_count;
    // The call's argument area's alignment, rsp's at the call: the records' (or 16 for a call without them, whose stack
    // arguments are scalars), or the callee's incoming frame's where that says more. A stack argument lies there at a
    // multiple of its alignment, which a copy of it must keep.
    const uint8_t call_alignment = records != 0 ? records->call.stack_alignment_log2 : (uint8_t)BUSTER_ABI_STACK_ALIGNMENT_LOG2;
    const uint8_t larger = call_alignment > target->incoming.stack_alignment_log2 ? call_alignment : target->incoming.stack_alignment_log2;
    const uint8_t alignment_log2 = larger > BUSTER_ABI_STACK_ALIGNMENT_LOG2 ? larger : (uint8_t)BUSTER_ABI_STACK_ALIGNMENT_LOG2;
    bool valid = (call.variadic || !target->variadic) && named <= call.argument_count && (call.variadic || named == call.argument_count) &&
                 target->parameter_count == named + hidden && !(hidden && registers) && alignment_log2 <= BUSTER_IR_INTERPRETER_MAX_STACK_ALIGNMENT_LOG2;
    valid = valid && (hidden || registers ? call.result_type == IR_VOID && (result_size != 0 || !hidden) && (result_size == 0 || records->call.result.kind == target->result_abi.kind) &&
                                                (!registers || target->result_type == IR_PTR)
                                          : result_size == 0 && call.result_type == target->result_type);
    valid = valid && (!hidden || target->parameter_types[0] == IR_I64 || target->parameter_types[0] == IR_PTR);
    for (uint32_t p = 0; valid && p < call.argument_count; p += 1)
    {
        const uint32_t size = records != 0 ? function->passed[records_first + p].size : 0;
        const IrPassed parameter = p < named && own != 0 ? target->passed[own - 1 + hidden + p] : (IrPassed){ 0 };
        const uint16_t type = types[p];
        const bool ignored = parameter.size != 0 && parameter.location.kind == BUSTER_ABI_LOCATION_IGNORE;
        valid = p < named ? ignored || (type == target->parameter_types[hidden + p] && size == parameter.size) : size != 0 || (type != IR_F32 && (type < IR_I1 || type > IR_I16));
    }
    InterpreterStatus status = valid ? INTERPRETER_OK : INTERPRETER_INVALID;
    if (status == INTERPRETER_OK && hidden)
    {
        parameters[0] = (InterpreterValue){ .low = destination };
    }
    for (uint32_t p = 0; status == INTERPRETER_OK && p < named; p += 1)
    {
        const IrPassed parameter = own != 0 ? target->passed[own - 1 + hidden + p] : (IrPassed){ 0 };
        parameters[hidden + p].low = passed[p].low;
        parameters[hidden + p].high = passed[p].high;
        if (parameter.size != 0)
        {
            // The callee's copy of the call's bytes, aligned to 64 or as the call's argument area is (a register's
            // aggregate is 16 bytes at most, a stack argument's offset its alignment's multiple); an IGNOREd aggregate's
            // undefined.
            uint8_t* bytes = arena_push(arena, parameter.size, UINT64_C(1) << (alignment_log2 > 6 ? alignment_log2 : 6));
            uint8_t* defined = check_undefined ? BUSTER_ARENA_PUSH_ARRAY(arena, uint8_t, parameter.size) : 0;
            status = bytes == 0 || (check_undefined && defined == 0) ? INTERPRETER_RESOURCE : INTERPRETER_OK;
            if (status == INTERPRETER_OK)
            {
                memset(bytes, 0, parameter.size);
                if (defined != 0)
                {
                    memset(defined, 0, parameter.size);
                }
                status = interpreter_memory_add(runtime, bytes, parameter.size, defined, true, owner) ? INTERPRETER_OK : INTERPRETER_RESOURCE;
            }
            if (status == INTERPRETER_OK && parameter.location.kind != BUSTER_ABI_LOCATION_IGNORE)
            {
                status = ir_interpreter_copy(runtime, (uintptr_t)bytes, passed[p].low, parameter.size);
            }
            parameters[hidden + p] = (InterpreterValue){ .low = (uintptr_t)bytes };
        }
    }
    if (status == INTERPRETER_OK && target->variadic)
    {
        IrPassed* places = records != 0 ? 0 : BUSTER_ARENA_PUSH_ARRAY(arena, IrPassed, (uint64_t)call.argument_count + 1);
        uint32_t integers = 0;
        uint32_t vectors = 0;
        uint64_t stack_bytes = 0;
        uint8_t stack_alignment = BUSTER_ABI_STACK_ALIGNMENT_LOG2;
        status = records != 0 || places != 0 ? INTERPRETER_OK : INTERPRETER_RESOURCE;
        for (uint32_t p = 0; places != 0 && p < call.argument_count; p += 1)
        {
            places[p] = (IrPassed){ .location = interpreter_native_place(types[p], &integers, &vectors, &stack_bytes, &stack_alignment) };
        }
        *incoming = (IrInterpreterIncoming){
            .values = passed,
            .types = types,
            .places = records != 0 ? &function->passed[records_first] : places,
            .count = call.argument_count,
            .stack_bytes = records != 0 ? records->call.stack_bytes : (stack_bytes + 7) & ~7ull,
            .hidden = destination,
            .stack_alignment_log2 = stack_alignment > alignment_log2 ? stack_alignment : alignment_log2,
            .has_hidden = hidden,
        };
        // The named arguments' registers are the incoming frame's, which va_start's offsets count, and every unnamed
        // argument on the stack lies past its stack bytes, in the overflow area.
        uint32_t named_integers = hidden;
        uint32_t named_vectors = 0;
        for (uint32_t p = 0; status == INTERPRETER_OK && p < call.argument_count; p += 1)
        {
            const AbiLocation location = incoming->places[p].location;
            const bool stacked = location.kind == BUSTER_ABI_LOCATION_STACK || location.kind == BUSTER_ABI_LOCATION_SPLIT;
            for (uint32_t r = 0; p < named && r < 2; r += 1)
            {
                const uint8_t reg = location.kind == BUSTER_ABI_LOCATION_REGISTERS || location.kind == BUSTER_ABI_LOCATION_SPLIT ? location.registers[r] : BUSTER_ABI_REGISTER_NONE;
                named_vectors += reg != BUSTER_ABI_REGISTER_NONE && reg >= BUSTER_ABI_REGISTER_VECTOR;
                named_integers += reg != BUSTER_ABI_REGISTER_NONE && reg < BUSTER_ABI_REGISTER_VECTOR;
            }
            status = p >= named && stacked && location.stack_offset < target->incoming.stack_bytes ? INTERPRETER_INVALID : INTERPRETER_OK;
        }
        status = status == INTERPRETER_OK && (named_integers != target->incoming.integer_registers || named_vectors != target->incoming.vector_registers || incoming->stack_bytes < target->incoming.stack_bytes) ? INTERPRETER_INVALID : status;
    }
    return status;
}

static inline __attribute__((always_inline)) InterpreterStatus ir_interpreter_enter_block(IrInterpreterFrame* frame, uint32_t block, uint32_t predecessor, uint64_t max_steps, uint64_t* steps,
                                                                                         bool check_undefined)
{
    const IrFunction* function = frame->function;
    const uint32_t begin = function->block_offsets[block];
    const uint32_t end = function->block_offsets[block + 1];
    uint32_t phi_end = begin;
    uint32_t vector_phi = 0;
    InterpreterStatus status = INTERPRETER_OK;
    while (phi_end < end && function->op[phi_end] == IR_PHI && status == INTERPRETER_OK)
    {
        if (*steps == max_steps)
        {
            status = INTERPRETER_STEP_LIMIT;
        }
        else
        {
            *steps += 1;
            const uint32_t first = function->a[phi_end];
            const uint32_t count = function->b[phi_end];
            uint32_t source = BUSTER_IR_NONE;
            // The scan reads a pair at a time and keeps the last match: clang's vector form loads 16 or 32 words at once and
            // masks the lanes past the phi's pairs, but MSan charges the whole loaded vector, so its report was a read of
            // the arena's undefined pages, not a value the scan uses. The trip count is a predecessor count; keep it scalar.
#pragma clang loop vectorize(disable) interleave(disable) unroll(disable)
            for (uint32_t p = 0; p < count; p += 1)
            {
                if (function->extra[first + p * 2] == predecessor)
                {
                    source = function->extra[first + p * 2 + 1];
                }
            }
            if (source == BUSTER_IR_NONE)
            {
                status = INTERPRETER_INVALID;
            }
            else
            {
                // A value's two words, each by itself: a sanitizer's build makes a copy of the whole 16-byte value,
                // memory to memory, a call into its runtime at every phi (#2758).
                frame->phi_values[phi_end - begin].low = frame->values[source].low;
                frame->phi_values[phi_end - begin].high = frame->values[source].high;
                if (ir_vector_type(function->type[phi_end]))
                {
                    frame->vector_phis[vector_phi++] = frame->vector_values[frame->vector_indices[source]];
                }
                // A defined byte only a checked run reads (ir_interpret's step's reason).
                if (check_undefined)
                {
                    frame->phi_defined[phi_end - begin] = frame->defined[source];
                }
            }
            phi_end += 1;
        }
    }
    if (status == INTERPRETER_OK)
    {
        vector_phi = 0;
        for (uint32_t p = begin; p < phi_end; p += 1)
        {
            frame->values[p].low = frame->phi_values[p - begin].low;
            frame->values[p].high = frame->phi_values[p - begin].high;
            if (ir_vector_type(function->type[p]))
            {
                frame->vector_values[frame->vector_indices[p]] = frame->vector_phis[vector_phi++];
            }
            if (check_undefined)
            {
                frame->defined[p] = frame->phi_defined[p - begin];
            }
        }
        frame->block = block;
        frame->instruction = phi_end;
    }
    return status;
}

// An intrinsic's value (#141), of an I32's or an I64's operands (ir.c's rule) as the x86 instructions give it: mulhu
// an I64's alone, the product of two 64-bit values fitting 128 bits; pdep and pext bit by bit along the mask; bzhi's
// index and bextr's start and length their control's low byte and second byte, an index or a length past the width
// keeping every bit and a start past it none; the bit operations (#1374) ir_intrinsic_bits's, and the signed overflows
// (#1385) ir_intrinsic_overflow's.
static unsigned __int128 ir_interpreter_intrinsic(uint32_t operation, uint32_t bits, uint64_t a, uint64_t b)
{
    const uint64_t all = bits == 64 ? UINT64_MAX : (UINT64_C(1) << bits) - 1;
    unsigned __int128 result = 0;
    switch (operation)
    {
        case BUSTER_IR_INTRINSIC_MULHU: result = ((unsigned __int128)a * b) >> 64; break;
        case BUSTER_IR_INTRINSIC_PDEP:
        case BUSTER_IR_INTRINSIC_PEXT:
        {
            uint64_t value = 0;
            uint32_t k = 0;
            for (uint32_t bit = 0; bit < bits; bit += 1)
            {
                if (((b >> bit) & 1) != 0)
                {
                    if (operation == BUSTER_IR_INTRINSIC_PDEP)
                    {
                        value |= ((a >> k) & 1) << bit;
                    }
                    else
                    {
                        value |= ((a >> bit) & 1) << k;
                    }
                    k += 1;
                }
            }
            result = value;
        } break;
        case BUSTER_IR_INTRINSIC_BZHI:
        {
            const uint32_t index = (uint32_t)(b & 0xff);
            result = index >= bits ? a & all : a & ((UINT64_C(1) << index) - 1);
        } break;
        case BUSTER_IR_INTRINSIC_BEXTR:
        {
            const uint32_t start = (uint32_t)(b & 0xff);
            const uint32_t length = (uint32_t)((b >> 8) & 0xff);
            const uint64_t field = start >= bits ? 0 : (a & all) >> start;
            result = length >= bits ? field : field & ((UINT64_C(1) << length) - 1);
        } break;
        case BUSTER_IR_INTRINSIC_TZCNT:
        case BUSTER_IR_INTRINSIC_BSF:
        case BUSTER_IR_INTRINSIC_LZCNT:
        case BUSTER_IR_INTRINSIC_BSR:
        case BUSTER_IR_INTRINSIC_POPCNT:
        case BUSTER_IR_INTRINSIC_BSWAP: result = ir_intrinsic_bits(operation, bits, a); break;
        case BUSTER_IR_INTRINSIC_SADDO:
        case BUSTER_IR_INTRINSIC_SSUBO:
        case BUSTER_IR_INTRINSIC_SMULO: result = ir_intrinsic_overflow(operation, bits, a, b); break;
        default: break;
    }
    return result;
}

// The type of an operation's operand a, where a is a value (IR_VOID where it isn't).
static uint8_t ir_interpreter_operand_type(const IrFunction* function, uint32_t a)
{
    return a < function->instruction_count ? function->type[a] : IR_VOID;
}

// A scalar operation's value, returned rather than written through a pointer so that ir_interpret's value stays out of
// memory (#2758, interpreter_load_value), and its status in *status_out: the operation `op` of type `type`, whose bits
// (ir_type_bits') are `bits`, operands a and c and their values av and bv, as ir_interpret's step has loaded them.
// Inlined into the step, whose status it writes, so that the status stays out of memory too; the operand's type is
// looked up only where the case needs it. An integer result is returned as its 128 bits, unmasked: the step masks the
// value it stores to its type's bits, as it does every value (its width, #2758).
static inline __attribute__((always_inline)) InterpreterValue ir_interpreter_operation(const IrFunction* function, uint8_t op, uint8_t type, uint32_t bits, uint32_t operand,
                                                                                     uint32_t selector, InterpreterValue av, InterpreterValue bv, InterpreterStatus* status_out)
{
    const unsigned __int128 left = interpreter_value_integer(av);
    const unsigned __int128 right = interpreter_value_integer(bv);
    unsigned __int128 result = 0;
    bool raw_result = true;
    InterpreterStatus status = INTERPRETER_OK;
    InterpreterValue value = { 0 };
    switch (op)
    {
    case IR_COPY:
    case IR_BITCAST:
    case IR_TRUNC:
    case IR_ZEXT:
    case IR_INTTOPTR:
    case IR_PTRTOINT:
        result = left;
        break;
    case IR_SEXT:
        result = (unsigned __int128)interpreter_value_signed(av, ir_interpreter_operand_type(function, operand));
        break;
    case IR_ADD: result = left + right; break;
    case IR_SUB: result = left - right; break;
    case IR_MUL: result = left * right; break;
    case IR_INTRINSIC: result = ir_interpreter_intrinsic(selector, bits, (uint64_t)left, (uint64_t)right); break;
    case IR_AND: result = left & right; break;
    case IR_OR: result = left | right; break;
    case IR_XOR: result = left ^ right; break;
    case IR_NEG: result = 0 - left; break;
    case IR_NOT: result = ~left; break;
    case IR_UDIV:
    case IR_UREM:
        if (right == 0)
        {
            status = INTERPRETER_ARITHMETIC;
        }
        else
        {
            result = op == IR_UDIV ? left / right : left % right;
        }
        break;
    case IR_SDIV:
    case IR_SREM:
    {
        const __int128 signed_left = interpreter_value_signed(av, type);
        const __int128 signed_right = interpreter_value_signed(bv, type);
        const unsigned __int128 minimum = (unsigned __int128)1 << (bits - 1);
        if (signed_right == 0 || (left == minimum && signed_right == -1))
        {
            status = INTERPRETER_ARITHMETIC;
        }
        else
        {
            result = (unsigned __int128)(op == IR_SDIV ? signed_left / signed_right : signed_left % signed_right);
        }
        break;
    }
    case IR_SHL:
    case IR_LSHR:
    case IR_ASHR:
        if (right >= bits)
        {
            status = INTERPRETER_ARITHMETIC;
        }
        else if (op == IR_SHL)
        {
            result = left << (uint32_t)right;
        }
        else if (op == IR_LSHR)
        {
            result = left >> (uint32_t)right;
        }
        else
        {
            result = (unsigned __int128)(interpreter_value_signed(av, type) >> (uint32_t)right);
        }
        break;
    case IR_ICMP:
    {
        // The operands' signed values only for the signed predicates, which alone read them.
        const uint8_t at = ir_interpreter_operand_type(function, operand);
        switch (selector)
        {
        case IR_EQ: result = left == right; break;
        case IR_NE: result = left != right; break;
        case IR_LT: result = interpreter_value_signed(av, at) < interpreter_value_signed(bv, at); break;
        case IR_LE: result = interpreter_value_signed(av, at) <= interpreter_value_signed(bv, at); break;
        case IR_GT: result = interpreter_value_signed(av, at) > interpreter_value_signed(bv, at); break;
        case IR_GE: result = interpreter_value_signed(av, at) >= interpreter_value_signed(bv, at); break;
        case IR_ULT: result = left < right; break;
        case IR_ULE: result = left <= right; break;
        case IR_UGT: result = left > right; break;
        case IR_UGE: result = left >= right; break;
        default: status = INTERPRETER_INVALID; break;
        }
        break;
    }
    case IR_FNEG:
        result = left ^ ((unsigned __int128)1 << (bits - 1));
        break;
    case IR_FADD:
    case IR_FSUB:
    case IR_FMUL:
    case IR_FDIV:
    {
        const long double a = interpreter_value_float(av, type);
        const long double b = interpreter_value_float(bv, type);
        long double number = 0;
        if (type == IR_F32)
        {
            const float x = (float)a;
            const float y = (float)b;
            float z = 0;
            switch (op)
            {
            case IR_FADD: z = x + y; break;
            case IR_FSUB: z = x - y; break;
            case IR_FMUL: z = x * y; break;
            default: z = x / y; break;
            }
            number = z;
        }
        else if (type == IR_F64)
        {
            const double x = (double)a;
            const double y = (double)b;
            double z = 0;
            switch (op)
            {
            case IR_FADD: z = x + y; break;
            case IR_FSUB: z = x - y; break;
            case IR_FMUL: z = x * y; break;
            default: z = x / y; break;
            }
            number = z;
        }
        else
        {
            switch (op)
            {
            case IR_FADD: number = a + b; break;
            case IR_FSUB: number = a - b; break;
            case IR_FMUL: number = a * b; break;
            default: number = a / b; break;
            }
        }
        value = interpreter_value_float_value(number, type);
        raw_result = false;
        break;
    }
    case IR_FCMP:
    {
        const uint8_t at = ir_interpreter_operand_type(function, operand);
        const long double a = interpreter_value_float(av, at);
        const long double b = interpreter_value_float(bv, at);
        switch (selector)
        {
        case IR_EQ: result = a == b; break;
        case IR_NE: result = a != b; break;
        case IR_LT: result = a < b; break;
        case IR_LE: result = a <= b; break;
        case IR_GT: result = a > b; break;
        case IR_GE: result = a >= b; break;
        default: status = INTERPRETER_INVALID; break;
        }
        break;
    }
    case IR_FTRUNC:
    case IR_FEXT:
        value = interpreter_value_float_value(interpreter_value_float(av, ir_interpreter_operand_type(function, operand)), type);
        raw_result = false;
        break;
    case IR_SITOFP:
    case IR_UITOFP:
    {
        // Cast directly to the destination precision: routing i128 through x87 first can double-round.
        const __int128 signed_value = interpreter_value_signed(av, ir_interpreter_operand_type(function, operand));
        long double number = 0;
        if (type == IR_F32)
        {
            number = op == IR_SITOFP ? (float)signed_value : (float)left;
        }
        else if (type == IR_F64)
        {
            number = op == IR_SITOFP ? (double)signed_value : (double)left;
        }
        else
        {
            number = op == IR_SITOFP ? (long double)signed_value : (long double)left;
        }
        value = interpreter_value_float_value(number, type);
        raw_result = false;
        break;
    }
    case IR_FPTOSI:
    case IR_FPTOUI:
    {
        // Through a local of the case's own: result's address taken would keep it in memory, poisoned at each step the
        // operation is inlined into (#2758).
        unsigned __int128 converted = 0;
        status = interpreter_value_float_integer(av, ir_interpreter_operand_type(function, operand), type, op == IR_FPTOSI, &converted);
        result = converted;
        break;
    }
    default:
        status = INTERPRETER_INVALID;
        break;
    }
    if (status == INTERPRETER_OK && raw_result)
    {
        value.low = (uint64_t)result;
        value.high = (uint64_t)(result >> 64);
    }
    *status_out = status;
    return value;
}

// Whether instruction i reads an undefined value, which only a run with check_undefined asks (#2758: a run without it,
// as test-ssa-source's forms are, works none of this out at its steps). `value_operands` is its ir_value_mask, and av and
// bv its a and b where that has them. The operand table describes value operands, not metadata. Select and phi consume
// only their chosen incoming value; dead undef alternatives remain legal. COPY can carry undef until a semantic use.
static bool ir_interpreter_reads_undefined(const IrInterpreterFrame* frame, uint32_t i, uint32_t value_operands, InterpreterValue av, InterpreterValue bv)
{
    const IrFunction* function = frame->function;
    const uint8_t op = function->op[i];
    const uint8_t type = function->type[i];
    const uint32_t a = function->a[i];
    const uint32_t b = function->b[i];
    const uint32_t c = function->c[i];
    uint8_t operands = (uint8_t)value_operands;
    if (op == IR_RET && a != BUSTER_IR_NONE)
    {
        operands = 1;
    }
    else if (op == IR_SELECT)
    {
        operands = 1;
    }
    else if (op == IR_VSELECT)
    {
        // High mask bits outside the vector's lanes do not select a lane. An entirely inactive input may
        // remain undefined, just as the unchosen input of scalar select may remain undefined.
        const uint32_t count = ir_lane_count(type, function->flags[i]);
        const uint64_t lanes = count >= 64 ? UINT64_MAX : (UINT64_C(1) << count) - 1;
        operands = 1 | ((av.low & lanes) != 0 ? 2 : 0) | ((av.low & lanes) != lanes ? 4 : 0);
    }
    else if (op == IR_COPY || op == IR_BITCAST)
    {
        operands = 0;
    }
    else if (op == IR_ATOMIC_RMW && c != BUSTER_IR_NONE)
    {
        // A compare-exchange's desired value (#1059), which it uses whether or not it stores it.
        operands = 7;
    }
    else if (op == IR_MASKED_LOAD)
    {
        // A masked load's passthrough (#1840) is read only where some lane's bit is clear, as a vselect's.
        const uint32_t count = ir_lane_count(type, function->flags[i]);
        const uint64_t lanes = count >= 64 ? UINT64_MAX : (UINT64_C(1) << count) - 1;
        operands = 3 | ((bv.low & lanes) != lanes ? 4 : 0);
    }
    else if (ir_ternary_instruction(function, i))
    {
        // A ternary intrinsic's third operand (#1840), from the extra array.
        operands = 7;
    }
    bool undefined = false;
    for (uint32_t p = 0; !undefined && p < 3; p += 1)
    {
        const uint32_t id = p == 0 ? a : p == 1 ? b : ir_value_third(function, i) != BUSTER_IR_NONE ? ir_value_third(function, i) : c;
        undefined = (operands & (1u << p)) != 0 && frame->defined[id] == 0;
    }
    undefined = undefined || (op == IR_ADDRESS && b != BUSTER_IR_NONE && frame->defined[b] == 0);
    // A scatter's stored vector and mask (#1840), its extra values.
    for (uint32_t k = 0; op == IR_SCATTER && !undefined && k < 2; k += 1)
    {
        undefined = frame->defined[ir_extra_value(function, i, k)] == 0;
    }
    return undefined;
}

static __attribute__((unused)) InterpreterResult ir_interpret(const IrInterpreterProgram* program, SymbolId entry, const InterpreterValue* arguments, uint32_t argument_count, const InterpreterOptions* requested_options, Arena* arena)
{
    InterpreterResult result = {
        .status = INTERPRETER_INVALID,
        .function = UINT32_MAX,
        .entry = BUSTER_IR_NONE,
    };
    const InterpreterOptions defaults = interpreter_default_options();
    const InterpreterOptions* options = requested_options == 0 ? &defaults : requested_options;
    const uint64_t mark = arena->length;
    IrInterpreterFrame* frames = 0;
    IrInterpreterLayout* layouts = 0;
    IrInterpreterSymbol* symbols = 0;
    InterpreterRuntime runtime = {
        .memory_capacity = options->max_memories,
        .check_memory = options->check_memory,
        .check_undefined = options->check_undefined,
    };
    uint32_t depth = 0;
    uint64_t active_values = 0;
    uint64_t active_locals = 0;
    if (program != 0 && interpreter_mappings_valid(program->functions, program->function_count, sizeof(IrInterpreterFunction), program->bindings, program->binding_count, program->natives, program->native_count))
    {
        frames = BUSTER_ARENA_PUSH_ARRAY(arena, IrInterpreterFrame, options->max_frames);
        runtime.memories = BUSTER_ARENA_PUSH_ARRAY(arena, InterpreterMemory, options->max_memories);
        layouts = BUSTER_ARENA_PUSH_ARRAY(arena, IrInterpreterLayout, program->function_count);
        symbols = BUSTER_ARENA_PUSH_ARRAY(arena, IrInterpreterSymbol, UINT64_C(1) << BUSTER_IR_INTERPRETER_SYMBOLS_LOG2);
        result.status = options->max_frames == 0 || options->max_frames == UINT32_MAX ? INTERPRETER_FRAME_LIMIT
                        : frames == 0 || runtime.memories == 0 || layouts == 0 || symbols == 0 ? INTERPRETER_RESOURCE
                                                                                                : INTERPRETER_OK;
        // Every function's steps, decoded at its first verification (ir_interpreter_decode), in one array the frames'
        // storage comes after, so that a return, which pops a frame's, keeps them for the run.
        uint64_t step_count = 0;
        for (uint32_t f = 0; f < program->function_count; f += 1)
        {
            const IrFunction* function = program->functions[f].function;
            step_count += function != 0 ? function->instruction_count : 0;
        }
        IrInterpreterStep* steps = BUSTER_ARENA_PUSH_ARRAY(arena, IrInterpreterStep, step_count + 1);
        result.status = result.status == INTERPRETER_OK && steps == 0 ? INTERPRETER_RESOURCE : result.status;
        if (layouts != 0)
        {
            memset(layouts, 0, (uint64_t)program->function_count * sizeof(*layouts));
            uint64_t first_step = 0;
            for (uint32_t f = 0; steps != 0 && f < program->function_count; f += 1)
            {
                const IrFunction* function = program->functions[f].function;
                layouts[f].steps = steps + first_step;
                first_step += function != 0 ? function->instruction_count : 0;
            }
        }
        if (symbols != 0)
        {
            memset(symbols, 0, sizeof(IrInterpreterSymbol) << BUSTER_IR_INTERPRETER_SYMBOLS_LOG2);
        }
    }
    for (uint32_t b = 0; result.status == INTERPRETER_OK && b < program->binding_count; b += 1)
    {
        const InterpreterBinding binding = program->bindings[b];
        const bool added = interpreter_memory_add(&runtime, binding.bytes, binding.size, 0, binding.writable, 0);
        if (!added)
        {
            result.status = INTERPRETER_RESOURCE;
        }
    }
    if (result.status == INTERPRETER_OK)
    {
        const uint32_t first = ir_interpreter_find_function(program, entry, 0, false);
        if (first == UINT32_MAX)
        {
            result.status = INTERPRETER_SYMBOL;
        }
        else
        {
            result.function = first;
            // An entry has no call whose records would place its aggregates (#131).
            const IrFunction* function = program->functions[first].function;
            result.status = function != 0 && function->parameter_passed != 0 ? INTERPRETER_INVALID
                                                                             : ir_interpreter_frame(&frames[0], program, first, arguments, argument_count, 0, BUSTER_IR_NONE, 1, options, 0, 0, &runtime, &layouts[first], arena);
            if (result.status == INTERPRETER_OK)
            {
                depth = 1;
                active_values = frames[0].value_charge;
                active_locals = frames[0].function->slot_count;
            }
        }
    }
    // A vector result's lanes, cleared at each step of a frame with vectors (ir_interpreter_simd_storage's), the only
    // frames that read them: declared for the whole run, as a sanitizer's build poisons and clears at every step a local
    // of a step's own that it keeps in memory, as it keeps part of this one (#2758).
    IrSimdValue wide_value = { 0 };
    // The run's status and steps, and the options its steps read, in locals whose addresses no function takes, so that
    // the step loop keeps them in registers rather than in memory, where a sanitizer's build instruments each access
    // (#2758): the helpers that write them are inlined (ir_interpreter_operation, ir_interpreter_enter_block,
    // ir_interpreter_unchained).
    InterpreterStatus status = result.status;
    uint64_t steps = 0;
    const uint64_t max_steps = options->max_steps;
    const bool check_memory = options->check_memory;
    const bool check_undefined = options->check_undefined;
    // A call's incoming arguments for a variadic callee's frame (ir_interpreter_arguments fills it for one), whose address
    // its helpers take: declared for the whole run, as wide_value is.
    IrInterpreterIncoming incoming = { 0 };
    // The current frame and what its steps read of it (its next instruction, its function's columns, its values and their
    // defined bytes), in locals kept between steps and loaded again only when the frame changes, at a call or a return
    // (frame_depth, the depth they were loaded at), rather than loaded from memory at every step, where a sanitizer's
    // build instruments each load (#2758). A call stores its frame's next instruction back before its callee's frame,
    // and a block's entry, which sets it (ir_interpreter_enter_block), is read back.
    uint32_t frame_depth = 0;
    IrInterpreterFrame* frame = 0;
    const IrFunction* function = 0;
    uint32_t next = 0;
    uint32_t function_index = 0;
    uint32_t instruction_count = 0;
    const IrInterpreterStep* decoded = 0;
    InterpreterValue* values = 0;
    uint8_t* defined_values = 0;
    bool vectors = false;
    // The step's function and instruction, the result's where the run stops: in locals rather than in the result, which
    // the caller's memory holds, so that a step stores neither (#2758).
    uint32_t result_function = result.function;
    uint32_t result_entry = result.entry;
    while (status == INTERPRETER_OK && depth != 0)
    {
        if (frame_depth != depth)
        {
            frame_depth = depth;
            frame = &frames[depth - 1];
            function = frame->function;
            next = frame->instruction;
            function_index = frame->function_index;
            instruction_count = function->instruction_count;
            decoded = layouts[function_index].steps;
            values = frame->values;
            defined_values = frame->defined;
            vectors = frame->vector_values != 0;
        }
        const uint32_t i = next;
        result_function = function_index;
        result_entry = i;
        if (instruction_count == 0)
        {
            result.value = (InterpreterValue){ 0 };
            const uint32_t destination = frame->destination;
            const uint64_t frame_mark = frame->arena_mark;
            active_values -= frame->value_charge;
            active_locals -= function->slot_count;
            interpreter_memory_remove_owner(&runtime, depth);
            depth -= 1;
            arena_pop_to(arena, frame_mark);
            if (depth != 0)
            {
                frames[depth - 1].values[destination] = result.value;
                if (check_undefined)
                {
                    frames[depth - 1].defined[destination] = 1;
                }
            }
        }
        else if (steps == max_steps)
        {
            status = INTERPRETER_STEP_LIMIT;
        }
        else if (i >= instruction_count)
        {
            status = INTERPRETER_INVALID;
        }
        else
        {
            steps += 1;
            next = i + 1;
            const uint64_t head = decoded[i].head;
            const uint64_t tail = decoded[i].tail;
            const uint8_t op = (uint8_t)head;
            const uint8_t type = (uint8_t)(head >> 8);
            const uint32_t a = (uint32_t)(head >> 32);
            const uint32_t b = (uint32_t)tail;
            const uint32_t c = (uint32_t)(tail >> 32);
            const uint32_t step_flags = (uint32_t)(head >> 19) & 0x1f;
            const uint32_t width = (uint32_t)(head >> 24) & 0xff;
            // Its a and b where the operand table has them as values, 0 where they are metadata (a constant's index, a
            // call's symbol): a frame's values the frame hasn't written are the arena's leftovers (ir_interpreter_frame).
            // The mask is ir_value_mask's, decoded with the step (ir_interpreter_decode), which has the operand table's
            // bits already. The table's row read again by `op` is what makes MemorySanitizer check op's shadow here, at
            // an address, before any of the switches' compares of op: past that check its optimizations know the
            // shadow clean, and drop the shadow arithmetic of each compare that it otherwise computes (#2758).
            const uint32_t value_operands = ((uint32_t)(head >> 16) & 7) | (uint32_t)ir_operand_table[op];
            const InterpreterValue av = (value_operands & 1) != 0 ? values[a] : (InterpreterValue){ 0 };
            const InterpreterValue bv = (value_operands & 2) != 0 ? values[b] : (InterpreterValue){ 0 };
            // The mask of its type's bits for the value it stores, loaded here by the type, as op's row above: the load's
            // address is where MemorySanitizer checks the type's shadow, before the step's compares of the type (#2758).
            // Masked inline where the step stores the value, rather than in interpreter_value_from_integer, a call at
            // every step in an AddressSanitizer build.
            const InterpreterValue mask = interpreter_value_masks[type];
            InterpreterValue value = { 0 };
            if (vectors)
            {
                wide_value = (IrSimdValue){ 0 };
            }
            bool store_value = type != IR_VOID;
            bool defined = true;
            if (check_undefined && ir_interpreter_reads_undefined(frame, i, value_operands, av, bv))
            {
                status = INTERPRETER_UNDEFINED;
            }
            if (status == INTERPRETER_OK)
            {
                switch (op)
                {
                case IR_CONST:
                    value.low = function->constants[a].low;
                    value.high = function->constants[a].high;
                    break;
                case IR_VCONST:
                    wide_value = function->vector_constants[a];
                    break;
                case IR_UNDEF:
                    defined = false;
                    break;
                case IR_PARAM:
                    value = frame->arguments[a];
                    break;
                case IR_COPY:
                case IR_BITCAST:
                    if (ir_vector_type(type) || ir_vector_type(function->type[a]))
                    {
                        wide_value = ir_interpreter_simd_value(frame, a);
                        value.low = wide_value.words[0];
                        value.high = wide_value.words[1];
                    }
                    else
                    {
                        value = av;
                    }
                    defined = !check_undefined || frame->defined[a] != 0;
                    break;
                case IR_SELECT:
                {
                    const uint32_t selected = av.low != 0 ? b : c;
                    value = frame->values[selected];
                    if (ir_vector_type(type))
                    {
                        wide_value = ir_interpreter_simd_value(frame, selected);
                    }
                    defined = !check_undefined || frame->defined[selected] != 0;
                    break;
                }
                case IR_FMA:
                {
                    // A vector's lanes (#2806) are the model's; a scalar is one rounding, the first NaN of a, b and c.
                    if (ir_vector_type(type))
                    {
                        IrSimdValue lanes = { 0 };
                        status = ir_interpreter_simd_operation(frame, i, &lanes);
                        wide_value = lanes;
                        value.low = lanes.words[0];
                    }
                    else
                    {
                        const uint64_t third = c < function->instruction_count ? frame->values[c].low : 0;
                        value.low = ir_fma_bits(type, av.low, bv.low, third);
                    }
                    break;
                }
                case IR_STACK_ADDR:
                    value.low = frame->slots[a];
                    break;
                case IR_LIFETIME:
                    // A slot's lifetime marker reads and writes nothing: each slot has bytes of its own here.
                    break;
                case IR_FENCE:
                    // One thread's accesses in program order, as this interpreter runs them, are what any fence orders
                    // them into (#1059): nothing to do. It is no model of other threads' views of memory.
                    break;
                case IR_ATOMIC_RMW:
                {
                    // An atomic read/modify/write (#1059), as one thread runs it: its object's old value read, the operand
                    // (an exchange), the sum (an addition), or, where the old value's bytes are the operand's, the desired
                    // value (a compare-exchange; the old value written back where they aren't, as x86's cmpxchg writes it),
                    // written, a byte at a time through volatile accesses as an atomic load's and store's are here, the old
                    // value the result. With memory checks, its address is refused where its declared alignment isn't,
                    // whatever its bytes hold; then its object is checked as a load's, which reports reading undefined
                    // bytes, before a store's marks them written.
                    const uint32_t bytes = (ir_type_bits[type] + 7) / 8;
                    const uint64_t alignment_mask = (1ull << function->alignment_log2[i]) - 1;
                    status = check_memory && (av.low & alignment_mask) != 0 ? INTERPRETER_MEMORY : interpreter_memory_access(&runtime, av.low, bytes, false);
                    if (status == INTERPRETER_OK)
                    {
                        status = interpreter_memory_access(&runtime, av.low, bytes, true);
                    }
                    if (status == INTERPRETER_OK)
                    {
                        uint64_t old = 0;
                        volatile uint8_t* object = (volatile uint8_t*)(uintptr_t)av.low;
                        for (uint32_t byte = 0; byte < bytes; byte += 1)
                        {
                            old |= (uint64_t)object[byte] << (8 * byte);
                        }
                        const uint32_t operation = function->flags[i] & BUSTER_IR_RMW_OPERATION;
                        const uint64_t mask = bytes < 8 ? (UINT64_C(1) << (8 * bytes)) - 1 : UINT64_MAX;
                        const uint64_t desired = operation == BUSTER_IR_RMW_COMPARE && c < function->instruction_count ? frame->values[c].low : 0;
                        const uint64_t written = operation == BUSTER_IR_RMW_ADD       ? old + bv.low
                                                 : operation == BUSTER_IR_RMW_COMPARE ? ((old ^ bv.low) & mask) == 0 ? desired : old
                                                                                      : bv.low;
                        for (uint32_t byte = 0; byte < bytes; byte += 1)
                        {
                            object[byte] = (uint8_t)(written >> (8 * byte));
                        }
                        value = interpreter_value_from_integer(old, type);
                    }
                } break;
                case IR_ALLOCA:
                {
                    // The address in a local of the case's own, as value's address isn't taken (interpreter_load_value).
                    uint64_t address = 0;
                    status = interpreter_stack_allocate(&frame->dynamic, av.low, depth, &runtime, arena, &address);
                    value.low = address;
                    break;
                }
                case IR_STACK_SAVE:
                {
                    // A frame address (#1847) is a machine frame's, which the interpreter's frames don't have.
                    uint64_t handle = 0;
                    status = function->flags[i] == BUSTER_IR_STACK_SAVE_FRAME ? INTERPRETER_UNSUPPORTED : interpreter_stack_save(&frame->dynamic, &runtime, arena, &handle);
                    value.low = handle;
                    break;
                }
                case IR_STACK_RESTORE:
                    status = interpreter_stack_restore(&frame->dynamic, av.low, &runtime, arena);
                    break;
                case IR_SYMBOL_ADDR:
                {
                    const IrInterpreterSymbol* symbol = ir_interpreter_symbol(program, symbols, a);
                    value.low = symbol->address;
                    status = symbol->found ? status : INTERPRETER_SYMBOL;
                    break;
                }
                case IR_ADDRESS:
                    value.low = av.low + (b == BUSTER_IR_NONE ? 0 : bv.low * function->addresses[c].scale) + (uint64_t)function->addresses[c].offset;
                    break;
                case IR_LOAD:
                case IR_STORE:
                {
                    if ((step_flags & BUSTER_IR_INTERPRETER_STEP_SLOT) != 0 && !check_undefined)
                    {
                        // An access of one of the frame's slots (BUSTER_IR_INTERPRETER_STEP_SLOT): it lies in that slot's
                        // registered memory, writable, which interpreter_memory_access would find, aligned as it promises
                        // and neither observable nor in a segment. Without byte maps to read or mark, the unchecked step
                        // makes it without searching for it or reading those columns, its bytes the width's (#2758); a
                        // load's value is masked where the step stores it, as any value is.
                        const uint32_t bytes = (width + 7) / 8;
                        if (op == IR_LOAD)
                        {
                            value = interpreter_load_value(av.low, bytes, false);
                        }
                        else
                        {
                            interpreter_store_value(av.low, bv, bytes, false);
                        }
                    }
                    else
                    {
                        const uint8_t memory_type = op == IR_LOAD ? type : function->type[b];
                        const uint32_t bytes = (ir_type_bits[memory_type] + 7) / 8;
                        const bool observable = (function->flags[i] & BUSTER_IR_OBSERVABLE) != 0;
                        // An access in a segment (#1447, BUSTER_IR_SEGMENT) is an offset from its base, which the
                        // interpreter doesn't model.
                        status = (function->flags[i] & BUSTER_IR_SEGMENT) != 0 ? INTERPRETER_UNSUPPORTED : interpreter_memory_access(&runtime, av.low, bytes, op == IR_STORE);
                        const uint64_t alignment_mask = (1ull << function->alignment_log2[i]) - 1;
                        if (status == INTERPRETER_OK && check_memory && (av.low & alignment_mask) != 0)
                        {
                            status = INTERPRETER_MEMORY;
                        }
                        if (status == INTERPRETER_OK && ir_vector_type(memory_type))
                        {
                            // A vector's bytes, through lanes of the access's own, past them 0 (a scalar's go by value,
                            // interpreter_load_value's reason); a volatile one's a byte at a time.
                            IrSimdValue lanes = { 0 };
                            uint8_t* own = op == IR_LOAD ? (uint8_t*)lanes.words : (uint8_t*)frame->vector_values[frame->vector_indices[b]].words;
                            uint8_t* memory = (uint8_t*)(uintptr_t)av.low;
                            uint8_t* destination = op == IR_LOAD ? own : memory;
                            const uint8_t* source = op == IR_LOAD ? memory : own;
                            for (uint32_t byte = 0; observable && byte < bytes; byte += 1)
                            {
                                ((volatile uint8_t*)destination)[byte] = ((const volatile uint8_t*)source)[byte];
                            }
                            if (!observable)
                            {
                                memcpy(destination, source, bytes);
                            }
                            wide_value = op == IR_LOAD ? lanes : wide_value;
                        }
                        else if (status == INTERPRETER_OK && op == IR_LOAD)
                        {
                            value = interpreter_value_from_integer(interpreter_value_integer(interpreter_load_value(av.low, bytes, observable)), type);
                        }
                        else if (status == INTERPRETER_OK)
                        {
                            interpreter_store_value(av.low, bv, bytes, observable);
                        }
                    }
                    break;
                }
                case IR_MASKED_LOAD:
                case IR_MASKED_STORE:
                {
                    // A masked access (#1840): each lane whose mask bit is set accessed, its bytes alone, and a lane whose
                    // bit is clear never, so that a masked-off lane past a binding's end is no fault. A load's other
                    // lanes are its passthrough's. Its alignment is checked as a whole access's, whatever its mask.
                    const bool store = op == IR_MASKED_STORE;
                    const uint32_t vector = store ? b : c;
                    const uint32_t mask = store ? c : b;
                    const uint32_t vector_type = function->type[vector];
                    const uint32_t count = ir_lane_count(vector_type, function->flags[i]);
                    const uint32_t size = count != 0 ? ir_type_bits[vector_type] / 8 / count : 0;
                    const uint64_t bits = frame->values[mask].low;
                    const uint64_t alignment_mask = (1ull << function->alignment_log2[i]) - 1;
                    IrSimdValue lanes = ir_interpreter_simd_value(frame, vector);
                    status = count == 0 ? INTERPRETER_INVALID : check_memory && (av.low & alignment_mask) != 0 ? INTERPRETER_MEMORY : INTERPRETER_OK;
                    for (uint32_t lane = 0; status == INTERPRETER_OK && lane < count; lane += 1)
                    {
                        if ((bits >> lane & 1) != 0)
                        {
                            const uint64_t address = av.low + (uint64_t)lane * size;
                            uint8_t* bytes = (uint8_t*)lanes.words + (uint64_t)lane * size;
                            status = interpreter_memory_access(&runtime, address, size, store);
                            if (status == INTERPRETER_OK && store)
                            {
                                memcpy((void*)(uintptr_t)address, bytes, size);
                            }
                            else if (status == INTERPRETER_OK)
                            {
                                memcpy(bytes, (const void*)(uintptr_t)address, size);
                            }
                        }
                    }
                    wide_value = lanes;
                    break;
                }
                case IR_COMPRESS_STORE:
                {
                    // A compressing store (#1840): the lanes whose mask bits are set, one after another from the address in
                    // the lanes' order, each its bytes alone; no other byte is written. Its alignment is checked as a
                    // masked store's.
                    const uint32_t vector_type = function->type[b];
                    const uint32_t count = ir_lane_count(vector_type, function->flags[i]);
                    const uint32_t size = count != 0 ? ir_type_bits[vector_type] / 8 / count : 0;
                    const uint64_t bits = frame->values[c].low;
                    const uint64_t alignment_mask = (1ull << function->alignment_log2[i]) - 1;
                    const IrSimdValue lanes = ir_interpreter_simd_value(frame, b);
                    uint64_t address = av.low;
                    status = count == 0 ? INTERPRETER_INVALID : check_memory && (av.low & alignment_mask) != 0 ? INTERPRETER_MEMORY : INTERPRETER_OK;
                    for (uint32_t lane = 0; status == INTERPRETER_OK && lane < count; lane += 1)
                    {
                        if ((bits >> lane & 1) != 0)
                        {
                            status = interpreter_memory_access(&runtime, address, size, true);
                            if (status == INTERPRETER_OK)
                            {
                                memcpy((void*)(uintptr_t)address, (const uint8_t*)lanes.words + (uint64_t)lane * size, size);
                            }
                            address += size;
                        }
                    }
                    break;
                }
                case IR_GATHER:
                {
                    // A gather (#1840): each lane whose mask bit is set read at the base plus its index element, sign-
                    // extended, times the scale, its bytes alone, and 0 in each other lane, whose address is never read.
                    const uint32_t count = ir_lane_count(type, function->flags[i]);
                    const uint32_t size = count != 0 ? ir_type_bits[type] / 8 / count : 0;
                    const uint32_t index_size = count != 0 ? ir_type_bits[function->type[b]] / 8 / count : 0;
                    const uint64_t bits = frame->values[c].low;
                    const IrSimdValue indices = ir_interpreter_simd_value(frame, b);
                    IrSimdValue lanes = { 0 };
                    status = count == 0 || (index_size != 4 && index_size != 8) ? INTERPRETER_INVALID : INTERPRETER_OK;
                    for (uint32_t lane = 0; status == INTERPRETER_OK && lane < count; lane += 1)
                    {
                        if ((bits >> lane & 1) != 0)
                        {
                            int64_t index = 0;
                            if (index_size == 4)
                            {
                                int32_t element = 0;
                                memcpy(&element, (const uint8_t*)indices.words + (uint64_t)lane * 4, 4);
                                index = element;
                            }
                            else
                            {
                                memcpy(&index, (const uint8_t*)indices.words + (uint64_t)lane * 8, 8);
                            }
                            const uint64_t address = av.low + ((uint64_t)index << function->alignment_log2[i]);
                            status = interpreter_memory_access(&runtime, address, size, false);
                            if (status == INTERPRETER_OK)
                            {
                                memcpy((uint8_t*)lanes.words + (uint64_t)lane * size, (const void*)(uintptr_t)address, size);
                            }
                        }
                    }
                    wide_value = lanes;
                    break;
                }
                case IR_SCATTER:
                {
                    // A scatter (#1840): each lane whose mask bit is set written at the base plus its index element,
                    // sign-extended, times the scale, its bytes alone, in order from lane 0, so that of two lanes at one
                    // address the higher one's bytes stay; a clear lane writes nothing.
                    const uint32_t stored = ir_extra_value(function, i, 0);
                    const uint32_t vector_type = function->type[stored];
                    const uint32_t count = ir_lane_count(vector_type, function->flags[i]);
                    const uint32_t size = count != 0 ? ir_type_bits[vector_type] / 8 / count : 0;
                    const uint32_t index_size = count != 0 ? ir_type_bits[function->type[b]] / 8 / count : 0;
                    const uint64_t bits = frame->values[ir_extra_value(function, i, 1)].low;
                    const IrSimdValue indices = ir_interpreter_simd_value(frame, b);
                    const IrSimdValue lanes = ir_interpreter_simd_value(frame, stored);
                    status = count == 0 || (index_size != 4 && index_size != 8) ? INTERPRETER_INVALID : INTERPRETER_OK;
                    for (uint32_t lane = 0; status == INTERPRETER_OK && lane < count; lane += 1)
                    {
                        if ((bits >> lane & 1) != 0)
                        {
                            int64_t index = 0;
                            if (index_size == 4)
                            {
                                int32_t element = 0;
                                memcpy(&element, (const uint8_t*)indices.words + (uint64_t)lane * 4, 4);
                                index = element;
                            }
                            else
                            {
                                memcpy(&index, (const uint8_t*)indices.words + (uint64_t)lane * 8, 8);
                            }
                            const uint64_t address = av.low + ((uint64_t)index << function->alignment_log2[i]);
                            status = interpreter_memory_access(&runtime, address, size, true);
                            if (status == INTERPRETER_OK)
                            {
                                memcpy((void*)(uintptr_t)address, (const uint8_t*)lanes.words + (uint64_t)lane * size, size);
                            }
                        }
                    }
                    break;
                }
                case IR_CALL:
                case IR_CALL_INDIRECT:
                {
                    // The caller resumes at its next instruction when its callee returns: stored back before any frame of
                    // the callee's.
                    frame->instruction = next;
                    // A static chain (#148, ir_interpreter_unchained): the call without it, its value for a native callee's r10.
                    uint64_t chain = 0;
                    uint32_t skipped = 0;
                    const IrCall call = ir_interpreter_unchained(function, function->calls[b], frame->values, frame->defined, check_undefined, &chain, &skipped, &status);
                    // A direct call's target the run's symbols keep (ir_interpreter_symbol); an indirect one's by its address.
                    const IrInterpreterSymbol* named = op == IR_CALL ? ir_interpreter_symbol(program, symbols, a) : 0;
                    const uint32_t callee = named != 0 ? named->function : ir_interpreter_find_function(program, a, av.low, true);
                    const InterpreterNativeBinding* native = callee != UINT32_MAX ? 0 : named != 0 ? named->native : ir_interpreter_find_native(program, a, av.low, true);
                    // A call with ABI records (#131): an aggregate result's destination is c.
                    const IrAbiCall* records = call.abi != 0 ? &function->abi_calls[call.abi - 1] : 0;
                    const uint32_t result_size = records != 0 ? records->result_size : 0;
                    const uint64_t destination = result_size != 0 ? frame->values[c].low : 0;
                    const uint64_t call_mark = arena->length;
                    bool pushed_frame = false;
                    InterpreterValue* passed = BUSTER_ARENA_PUSH_ARRAY(arena, InterpreterValue, (uint64_t)call.argument_count + 1);
                    InterpreterValue* parameters = BUSTER_ARENA_PUSH_ARRAY(arena, InterpreterValue, (uint64_t)call.argument_count + 2);
                    uint16_t* types = BUSTER_ARENA_PUSH_ARRAY(arena, uint16_t, (uint64_t)call.argument_count + 1);
                    if (passed == 0 || parameters == 0 || types == 0)
                    {
                        status = INTERPRETER_RESOURCE;
                    }
                    else if (result_size != 0 && check_undefined && frame->defined[c] == 0)
                    {
                        status = INTERPRETER_UNDEFINED;
                    }
                    for (uint32_t p = 0; status == INTERPRETER_OK && p < call.argument_count; p += 1)
                    {
                        const uint32_t id = function->extra[call.argument_first + p];
                        // Its two words, each by itself (ir_interpreter_enter_block's reason).
                        passed[p].low = frame->values[id].low;
                        passed[p].high = frame->values[id].high;
                        types[p] = function->type[id];
                        if (check_undefined && frame->defined[id] == 0)
                        {
                            status = INTERPRETER_UNDEFINED;
                        }
                    }
                    if (status == INTERPRETER_OK && callee != UINT32_MAX)
                    {
                        const IrFunction* target = program->functions[callee].function;
                        IrCheck target_check = { .error = IR_ERROR_STRUCTURE };
                        if (target != 0)
                        {
                            target_check = ir_interpreter_verified(target, &layouts[callee], arena);
                        }
                        if (target_check.error == IR_ERROR_MEMORY)
                        {
                            status = INTERPRETER_RESOURCE;
                        }
                        else if (target_check.error != IR_OK)
                        {
                            status = INTERPRETER_INVALID;
                        }
                        if (status == INTERPRETER_OK && depth == options->max_frames)
                        {
                            status = INTERPRETER_FRAME_LIMIT;
                        }
                        if (status == INTERPRETER_OK)
                        {
                            status = ir_interpreter_arguments(function, call, skipped, target, passed, types, destination, depth + 1, &runtime, arena, parameters, &incoming);
                        }
                        if (status == INTERPRETER_OK)
                        {
                            status = ir_interpreter_frame(&frames[depth], program, callee, parameters, target->parameter_count, target->variadic ? &incoming : 0, i, depth + 1, options,
                                                                 active_values, active_locals, &runtime, &layouts[callee], arena);
                            if (status == INTERPRETER_OK)
                            {
                                // The new frame owns its copied arguments and the staging storage preceding them.
                                frames[depth].arena_mark = call_mark;
                                active_values += frames[depth].value_charge;
                                active_locals += frames[depth].function->slot_count;
                                depth += 1;
                                pushed_frame = true;
                                store_value = false;
                            }
                        }
                    }
                    else if (status == INTERPRETER_OK && native != 0)
                    {
                        // The typed stream's pointers are I64s, and so are those of the IR lowered from it (#134 runs C
                        // programs' IR): a flagged native's pointer operands and result are taken as pointers, as the
                        // typed front takes its U64s (interpreter.c), so that its bookkeeping applies.
                        const uint32_t flags = native->flags;
                        const bool pointer_result = flags == BUSTER_INTERPRETER_NATIVE_ALLOCATE || flags == BUSTER_INTERPRETER_NATIVE_CALLOC ||
                                                    flags == BUSTER_INTERPRETER_NATIVE_REALLOCATE || flags == BUSTER_INTERPRETER_NATIVE_COPY || flags == BUSTER_INTERPRETER_NATIVE_SET;
                        const bool pointer_first = flags == BUSTER_INTERPRETER_NATIVE_FREE || flags == BUSTER_INTERPRETER_NATIVE_REALLOCATE ||
                                                   flags == BUSTER_INTERPRETER_NATIVE_COPY || flags == BUSTER_INTERPRETER_NATIVE_SET;
                        if (call.argument_count != 0 && pointer_first && types[0] == IR_I64)
                        {
                            types[0] = IR_PTR;
                        }
                        if (call.argument_count > 1 && flags == BUSTER_INTERPRETER_NATIVE_COPY && types[1] == IR_I64)
                        {
                            types[1] = IR_PTR;
                        }
                        const InterpreterNativeRequest request = {
                            .binding = native,
                            .types = types,
                            .extensions = program->native_extensions == 0 ? 0 : program->native_extensions[native - program->natives],
                            .arguments = passed,
                            .argument_count = call.argument_count,
                            .named_count = call.parameter_count,
                            .result_type = pointer_result && call.result_type == IR_I64 ? IR_PTR : call.result_type,
                            .variadic = call.variadic,
                            .runtime = &runtime,
                            .abi = records != 0 ? &records->call : 0,
                            .passed = records != 0 ? &function->passed[records->passed + skipped] : 0,
                            .destination = destination,
                            .result_size = result_size,
                            .chain = chain,
                        };
                        // The result through a local of the native call's own, as value's address isn't taken
                        // (interpreter_load_value).
                        InterpreterValue returned = { 0 };
                        const bool invoked = ir_interpreter_native_arguments(program, types, passed, request.passed, call.argument_count) && interpreter_native_invoke(&request, &returned);
                        value = returned;
                        if (!invoked)
                        {
                            status = INTERPRETER_NATIVE;
                        }
                    }
                    else if (status == INTERPRETER_OK)
                    {
                        status = INTERPRETER_SYMBOL;
                    }
                    if (!pushed_frame)
                    {
                        // Copies of aggregates made for a callee that didn't start go with their staging storage.
                        interpreter_memory_remove_owner(&runtime, depth + 1);
                        arena_pop_to(arena, call_mark);
                    }
                    break;
                }
                case IR_BR:
                case IR_CBR:
                case IR_SWITCH:
                {
                    uint32_t target = a;
                    if (op == IR_CBR)
                    {
                        target = av.low != 0 ? b : c;
                    }
                    else if (op == IR_SWITCH)
                    {
                        target = function->extra[b];
                        bool matched = false;
                        for (uint32_t p = 0; p < c && !matched; p += 1)
                        {
                            const IrConstant candidate = function->constants[function->extra[b + p * 2 + 1]];
                            matched = av.low == candidate.low && av.high == candidate.high;
                            if (matched)
                            {
                                target = function->extra[b + p * 2 + 2];
                            }
                        }
                    }
                    status = ir_interpreter_enter_block(frame, target, frame->block, max_steps, &steps, check_undefined);
                    next = frame->instruction;
                    break;
                }
                case IR_RET:
                {
                    value = a == BUSTER_IR_NONE ? (InterpreterValue){ 0 } : av;
                    const uint32_t destination = frame->destination;
                    const uint64_t frame_mark = frame->arena_mark;
                    const IrInterpreterFrame* caller = depth > 1 ? &frames[depth - 2] : 0;
                    const IrCall* call = caller != 0 ? &caller->function->calls[caller->function->b[destination]] : 0;
                    const uint32_t room = call != 0 && call->abi != 0 ? caller->function->abi_calls[call->abi - 1].result_size : 0;
                    if (function->result_size != 0 && room != 0)
                    {
                        // An aggregate returned in registers (#131): its bytes, at most the call's room, from the address
                        // it returns to the call's destination, while the callee's memory still holds them.
                        const uint64_t into = caller->values[caller->function->c[destination]].low;
                        status = ir_interpreter_copy(&runtime, into, value.low, function->result_size < room ? function->result_size : room);
                    }
                    active_values -= frame->value_charge;
                    active_locals -= function->slot_count;
                    interpreter_memory_remove_owner(&runtime, depth);
                    depth -= 1;
                    arena_pop_to(arena, frame_mark);
                    if (depth == 0)
                    {
                        result.value = value;
                    }
                    else
                    {
                        frames[depth - 1].values[destination] = value;
                        if (check_undefined)
                        {
                            frames[depth - 1].defined[destination] = 1;
                        }
                    }
                    store_value = false;
                    break;
                }
                case IR_UNREACHABLE:
                    status = INTERPRETER_UNDEFINED;
                    break;
                case IR_BR_INDIRECT:
                {
                    // An address of one of this function's labels (ir_interpreter_symbol_address), of its list's if it
                    // lists them (a jump table's, #785), or undefined.
                    const uint64_t offset = av.low - (uintptr_t)function->labels;
                    const uint64_t label = offset / sizeof(uint32_t);
                    bool listed = b == BUSTER_IR_NONE;
                    for (uint32_t k = 0; !listed && k < c; k += 1)
                    {
                        listed = function->extra[b + k] == label;
                    }
                    status = function->labels != 0 && av.high == 0 && offset % sizeof(uint32_t) == 0 && label < function->label_count && listed ?
                                        ir_interpreter_enter_block(frame, function->labels[label], frame->block, max_steps, &steps, check_undefined) : INTERPRETER_UNDEFINED;
                    next = frame->instruction;
                    break;
                }
                default:
                    // A vector's lane, its lanes' sign bits, its lane 0's truncating conversion or its bytes' bit shuffle into
                    // a mask (#1840): a scalar the model computes from a vector.
                    if ((step_flags & BUSTER_IR_INTERPRETER_STEP_VECTOR) != 0 || op == IR_VCMP ||
                        (op == IR_INTRINSIC && (c == BUSTER_IR_INTRINSIC_LANE_EXTRACT || c == BUSTER_IR_INTRINSIC_MOVEMASK || c == BUSTER_IR_INTRINSIC_CVTT ||
                                                c == BUSTER_IR_INTRINSIC_BITSHUFFLE)))
                    {
                        // Through lanes of the operation's own, as wide_value's address isn't taken (interpreter_load_value).
                        IrSimdValue lanes = { 0 };
                        status = ir_interpreter_simd_operation(frame, i, &lanes);
                        wide_value = lanes;
                        value.low = lanes.words[0];
                    }
                    else
                    {
                        value = ir_interpreter_operation(function, op, type, width, a, c, av, bv, &status);
                    }
                    break;
                }
            }
            if (status == INTERPRETER_OK && store_value)
            {
                if ((step_flags & BUSTER_IR_INTERPRETER_STEP_VECTOR) != 0)
                {
                    frame->vector_values[frame->vector_indices[i]] = wide_value;
                }
                else
                {
                    // The value masked to its type's bits, as interpreter_value_from_integer masks it.
                    values[i].low = value.low & mask.low;
                    values[i].high = value.high & mask.high;
                }
                // An instruction's defined byte is read only by a checked run's steps (and copied into others' by a copy,
                // a select, a phi or a call's result): an unchecked run, test-ssa-source's, writes none (#2758).
                if (check_undefined)
                {
                    defined_values[i] = defined;
                }
            }
        }
    }
    result.status = status;
    result.steps = steps;
    result.function = result_function;
    result.entry = result_entry;
    interpreter_native_release(&runtime);
    arena_pop_to(arena, mark);
    return result;
}
