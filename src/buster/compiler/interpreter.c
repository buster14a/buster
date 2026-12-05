// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Scalar execution oracle for the executable typed stream (#176). Include after ir.c and tier0.c. The IR front and
// native-call bridge use the values, bounded memory registry, limits and result types below. The machine never recurses:
// every interpreted call owns an arena-backed frame. Input columns have their exact logical lengths and need no padding.
// Runtime memory checks cover registered allocations, including each live local, and defined-byte maps are optional.
// External pointers require explicit registration when checking is enabled. All scratch storage is released on return.
#ifndef BUSTER_INTERPRETER_INCLUDED
#define BUSTER_INTERPRETER_INCLUDED

typedef struct InterpreterValue InterpreterValue;
struct InterpreterValue
{
    uint64_t low;
    uint64_t high;
};

typedef enum InterpreterStatus
{
    INTERPRETER_OK,
    INTERPRETER_INVALID,
    INTERPRETER_RESOURCE,
    INTERPRETER_STEP_LIMIT,
    INTERPRETER_FRAME_LIMIT,
    INTERPRETER_VALUE_LIMIT,
    INTERPRETER_UNDEFINED,
    INTERPRETER_MEMORY,
    INTERPRETER_ARITHMETIC,
    INTERPRETER_SYMBOL,
    INTERPRETER_NATIVE,
    INTERPRETER_UNSUPPORTED,
} InterpreterStatus;

typedef struct InterpreterOptions InterpreterOptions;
struct InterpreterOptions
{
    uint64_t max_steps;
    uint32_t max_frames;
    uint32_t max_values;
    uint32_t max_locals;
    uint32_t max_memories;
    bool check_memory;
    bool check_undefined;
};

typedef struct InterpreterResult InterpreterResult;
struct InterpreterResult
{
    InterpreterValue value;
    InterpreterStatus status;
    uint32_t function;
    uint32_t entry;
    uint64_t steps;
};

typedef struct InterpreterMemory InterpreterMemory;
#define BUSTER_INTERPRETER_HEAP_OWNER UINT32_MAX
struct InterpreterMemory
{
    uint8_t* bytes;
    uint64_t size;
    uint8_t* defined;
    bool writable;
    uint32_t owner;
};

// The most memories the disjoint prefix (InterpreterRuntime.disjoint_count) grows to: a memory registered past it is
// compared with none, so a frame of many locals (the limits allow 65,536) registers each in constant time, and finds
// them by the in-order search, as before the prefix; a program's recursions of a few locals per frame stay in it.
#define BUSTER_INTERPRETER_DISJOINT_PREFIX 1024u

// log2 of the entries of InterpreterRuntime.recent, the memories the latest accesses found by their addresses.
#define BUSTER_INTERPRETER_RECENT_LOG2 8u

typedef struct InterpreterRuntime InterpreterRuntime;
struct InterpreterRuntime
{
    InterpreterMemory* memories;
    uint32_t memory_count;
    uint32_t memory_capacity;
    // How many memories, from the first, are known pairwise disjoint (no byte in two of them): interpreter_memory_add
    // grows this prefix while it is the whole list and shorter than BUSTER_INTERPRETER_DISJOINT_PREFIX, comparing the
    // new memory with each in it, and a removal keeps the memories it kept from it. A range lies in at most one memory
    // of the prefix, and that one comes before any past it, so interpreter_memory_find may look there from the newest
    // down, where a frame's own slots are, rather than from the oldest: the memory it finds is the first that holds the
    // range all the same. A runtime whose memories were set some other way keeps 0 and looks in order.
    uint32_t disjoint_count;
    // At least the end of each memory in the disjoint prefix (its address past its last byte): exactly where a memory
    // that joined the prefix was compared with each, and then grown with each that joined; a removal leaves it, which
    // the prefix's memories it kept still end at or before (interpreter_memory_add).
    uint64_t prefix_end;
    // The memories the latest accesses found, each at its address's entry (interpreter_memory_recent): guesses
    // interpreter_memory_find checks before it trusts one. A program's steps alternate between a frame's locals, which
    // the search from the newest down finds first, and older memories (a global, the heap), which it finds last; one
    // hint for the last access sent each of those back to the search (#2758).
    uint32_t recent[1u << BUSTER_INTERPRETER_RECENT_LOG2];
    // The hint each entry last displaced. On 00040.c two hot regions can hash to the same entry and one is far
    // back in the registry. Consult this table only on a primary miss. Both hints must still pass the same checks.
    uint32_t evicted[1u << BUSTER_INTERPRETER_RECENT_LOG2];
    bool check_memory;
    bool check_undefined;
    uint64_t stack_serial;
};

typedef struct InterpreterBinding InterpreterBinding;
struct InterpreterBinding
{
    SymbolId symbol;
    uint8_t* bytes;
    uint64_t size;
    bool writable;
};

#define BUSTER_INTERPRETER_NATIVE_ALLOCATE 1u
#define BUSTER_INTERPRETER_NATIVE_FREE 2u
#define BUSTER_INTERPRETER_NATIVE_REALLOCATE 4u
#define BUSTER_INTERPRETER_NATIVE_CALLOC 8u
#define BUSTER_INTERPRETER_NATIVE_COPY 16u
#define BUSTER_INTERPRETER_NATIVE_SET 32u

typedef struct InterpreterNativeBinding InterpreterNativeBinding;
struct InterpreterNativeBinding
{
    uint32_t symbol;
    void* address;
    uint32_t flags;
};

typedef struct InterpreterNativeRequest InterpreterNativeRequest;
struct InterpreterNativeRequest
{
    const InterpreterNativeBinding* binding;
    const uint16_t* types;
    const uint8_t* extensions;
    const InterpreterValue* arguments;
    uint32_t argument_count;
    uint32_t named_count;
    uint16_t result_type;
    bool variadic;
    InterpreterRuntime* runtime;
    // A call with ABI records (#131): its totals and result, each argument's place and size (an aggregate's, whose bytes
    // are at its value's address), and an aggregate result's bytes, result_size of them, which go to `destination`; or
    // none (abi 0), each scalar placed as LLVM's assignment places it.
    const AbiCall* abi;
    const IrPassed* passed;
    uint64_t destination;
    uint32_t result_size;
    // The static chain (#148), which the bridge passes in r10 (0 for a call without one: r10 is a scratch register).
    uint64_t chain;
};

typedef struct InterpreterProgram InterpreterProgram;
struct InterpreterProgram
{
    const Tier0Function* functions;
    const SymbolId* function_symbols;
    uint32_t function_count;
    const InterpreterBinding* bindings;
    uint32_t binding_count;
    const InterpreterNativeBinding* natives;
    uint32_t native_count;
    // Optional label symbols, in each function's label_entries order, and canonical function tokens for aliases.
    const SymbolId* const* labels;
    const uint64_t* function_addresses;
    // Symbol ids in borrowed streams stay local to their source unit. This optional bias names their program map.
    const uint32_t* symbol_offsets;
};

typedef struct InterpreterTypedIncoming InterpreterTypedIncoming;
struct InterpreterTypedIncoming
{
    const Tier0Function* caller;
    const InterpreterValue* values;
    uint32_t call;
    uint32_t first;
    uint32_t count;
    uint64_t destination;
};

static InterpreterStatus interpreter_typed_variadic(const Tier0Function* function, const InterpreterTypedIncoming* incoming, InterpreterValue* locals, uint32_t base, InterpreterRuntime* runtime, Arena* arena);
static bool interpreter_typed_native(const InterpreterNativeRequest* request, const Tier0Function* function, uint32_t call, uint32_t first, uint64_t destination, uint32_t result_size, InterpreterValue* result);

#include "interpreter_value.c"

static __attribute__((unused)) bool interpreter_native_invoke(const InterpreterNativeRequest* request, InterpreterValue* result);
static __attribute__((unused)) void interpreter_native_release(InterpreterRuntime* runtime);
static __attribute__((unused)) bool interpreter_memory_add(InterpreterRuntime* runtime, uint8_t* bytes, uint64_t size, uint8_t* defined, bool writable, uint32_t owner);
static __attribute__((unused)) void interpreter_memory_remove(InterpreterRuntime* runtime, uint8_t* bytes);
static __attribute__((unused)) void interpreter_memory_remove_owner(InterpreterRuntime* runtime, uint32_t owner);
static __attribute__((unused)) InterpreterStatus interpreter_memory_access(InterpreterRuntime* runtime, uint64_t address, uint64_t bytes, bool write);
static __attribute__((unused)) InterpreterOptions interpreter_default_options(void);
static __attribute__((unused)) bool interpreter_mappings_valid(const void* function_symbols, uint32_t function_count, uint32_t function_stride, const InterpreterBinding* bindings, uint32_t binding_count, const InterpreterNativeBinding* natives, uint32_t native_count);
static __attribute__((unused)) bool interpreter_typed_run(const InterpreterProgram* program, SymbolId entry, const InterpreterValue* arguments, uint32_t argument_count, Arena* scratch, const InterpreterOptions* options, InterpreterResult* result);

static InterpreterOptions interpreter_default_options(void)
{
    const InterpreterOptions result = {
        .max_steps = 200000000ull,
        .max_frames = 1024,
        .max_values = 65536,
        .max_locals = 65536,
        .max_memories = 65536,
        .check_memory = true,
        .check_undefined = true,
    };
    return result;
}

// A function-symbol slice can be a SymbolId column or the first field of wider function rows. Exactly count
// logical rows are read with memcpy, so no row alignment or trailing padding is required. All three symbol maps
// share one namespace. Addresses may alias; identities may not. The quadratic scan keeps this oracle boundary
// allocation-free and cannot reorder caller-owned mappings or introduce first-match ambiguity.
static SymbolId interpreter_mapping_function(const void* rows, uint32_t stride, uint32_t index)
{
    SymbolId result;
    memcpy(&result, (const uint8_t*)rows + (uint64_t)index * stride, sizeof(result));
    return result;
}

static bool interpreter_mappings_valid(const void* function_symbols, uint32_t function_count, uint32_t function_stride, const InterpreterBinding* bindings, uint32_t binding_count, const InterpreterNativeBinding* natives, uint32_t native_count)
{
    bool result = function_count == 0 || (function_symbols != 0 && function_stride >= sizeof(SymbolId));
    result = result && (binding_count == 0 || bindings != 0) && (native_count == 0 || natives != 0);
    if (result && function_count != 0)
    {
        const uint64_t last = (uint64_t)(function_count - 1) * function_stride;
        const uint64_t base = (uint64_t)(uintptr_t)function_symbols;
        result = last <= UINT64_MAX - sizeof(SymbolId) && last + sizeof(SymbolId) <= UINT64_MAX - base;
    }
    for (uint32_t f = 0; result && f < function_count; f += 1)
    {
        const SymbolId symbol = interpreter_mapping_function(function_symbols, function_stride, f);
        result = symbol != 0 && symbol != UINT32_MAX;
        for (uint32_t p = 0; result && p < f; p += 1)
        {
            result = symbol != interpreter_mapping_function(function_symbols, function_stride, p);
        }
    }
    for (uint32_t b = 0; result && b < binding_count; b += 1)
    {
        const SymbolId symbol = bindings[b].symbol;
        result = symbol != 0 && symbol != UINT32_MAX;
        for (uint32_t f = 0; result && f < function_count; f += 1)
        {
            result = symbol != interpreter_mapping_function(function_symbols, function_stride, f);
        }
        for (uint32_t p = 0; result && p < b; p += 1)
        {
            result = symbol != bindings[p].symbol;
        }
    }
    for (uint32_t n = 0; result && n < native_count; n += 1)
    {
        const SymbolId symbol = natives[n].symbol;
        result = symbol != 0 && symbol != UINT32_MAX;
        for (uint32_t f = 0; result && f < function_count; f += 1)
        {
            result = symbol != interpreter_mapping_function(function_symbols, function_stride, f);
        }
        for (uint32_t b = 0; result && b < binding_count; b += 1)
        {
            result = symbol != bindings[b].symbol;
        }
        for (uint32_t p = 0; result && p < n; p += 1)
        {
            result = symbol != natives[p].symbol;
        }
    }
    return result;
}

static bool interpreter_memory_add(InterpreterRuntime* runtime, uint8_t* bytes, uint64_t size, uint8_t* defined, bool writable, uint32_t owner)
{
    const uint64_t address = (uint64_t)(uintptr_t)bytes;
    bool result = runtime != 0 && runtime->memory_count < runtime->memory_capacity && size <= UINT64_MAX - address && (size == 0 || bytes != 0);
    if (result)
    {
        InterpreterMemory* const memories = runtime->memories;
        const uint32_t count = runtime->memory_count;
        // The prefix grows by the new memory if it is the whole list, still short enough to compare with
        // (BUSTER_INTERPRETER_DISJOINT_PREFIX), and the new memory shares no byte with any in it: an empty one shares none.
        bool disjoint = runtime->disjoint_count == count && count < BUSTER_INTERPRETER_DISJOINT_PREFIX;
        // A memory from or past where every memory of the prefix ends (InterpreterRuntime.prefix_end) shares no byte with
        // any, without comparing it with each: a frame's locals after its first, each past the one before (#2758). Else
        // the comparisons find where they end, which a growing prefix keeps.
        const bool past = disjoint && address >= runtime->prefix_end;
        const bool scanned = disjoint && !past && size != 0;
        uint64_t end = 0;
        for (uint32_t i = 0; scanned && disjoint && i < count; i += 1)
        {
            const uint64_t base = (uint64_t)(uintptr_t)memories[i].bytes;
            disjoint = memories[i].size == 0 || address >= base + memories[i].size || base >= address + size;
            end = base + memories[i].size > end ? base + memories[i].size : end;
        }
        const uint64_t prefix_end = scanned ? end : runtime->prefix_end;
        // Field by field: a compound literal's padding made the store a memset, a call into a sanitizer's runtime at
        // every local of every call (#2758).
        memories[count].bytes = bytes;
        memories[count].size = size;
        memories[count].defined = defined;
        memories[count].writable = writable;
        memories[count].owner = owner;
        runtime->memory_count = count + 1;
        runtime->disjoint_count = disjoint ? count + 1 : runtime->disjoint_count;
        runtime->prefix_end = !disjoint ? runtime->prefix_end : address + size > prefix_end ? address + size : prefix_end;
    }
    return result;
}

// Removes the memories `removed` says to, keeping the others in their order. The disjoint prefix becomes the memories
// kept from it, which stay first and pairwise disjoint. A memory before the first removed one stays where it is: a
// frame's return removes its own, the newest, and a copy of each older one onto itself was a call into a sanitizer's
// runtime at every return (#2758).
static void interpreter_memory_compact(InterpreterRuntime* runtime, uint8_t* bytes, bool by_owner, uint32_t owner)
{
    InterpreterMemory* const memories = runtime->memories;
    const uint32_t count = runtime->memory_count;
    const uint32_t prefix = runtime->disjoint_count;
    uint32_t destination = 0;
    uint32_t kept_prefix = 0;
    for (uint32_t i = 0; i < count; i += 1)
    {
        const bool removed = by_owner ? memories[i].owner == owner : memories[i].bytes == bytes;
        if (!removed)
        {
            kept_prefix += i < prefix;
            if (destination != i)
            {
                memories[destination] = memories[i];
            }
            destination += 1;
        }
    }
    runtime->memory_count = destination;
    runtime->disjoint_count = kept_prefix;
}

static void interpreter_memory_remove(InterpreterRuntime* runtime, uint8_t* bytes)
{
    interpreter_memory_compact(runtime, bytes, false, 0);
}

static void interpreter_memory_remove_owner(InterpreterRuntime* runtime, uint32_t owner)
{
    interpreter_memory_compact(runtime, 0, true, owner);
}

// Whether `memory` holds all `bytes` (at least 1) from `address`.
static bool interpreter_memory_holds(const InterpreterMemory* memory, uint64_t address, uint64_t bytes)
{
    const uint64_t base = (uint64_t)(uintptr_t)memory->bytes;
    const uint64_t offset = address - base;
    return address >= base && offset <= memory->size && bytes <= memory->size - offset;
}

// An address's entry in InterpreterRuntime.recent: its 8-byte granule's, hashed, so that a block's granules and a frame's
// locals spread across the entries.
static uint32_t interpreter_memory_recent(uint64_t address)
{
    return (uint32_t)(((address >> 3) * UINT64_C(0x9e3779b97f4a7c15)) >> (64 - BUSTER_INTERPRETER_RECENT_LOG2));
}

// The first memory that holds all `bytes` (at least 1) from `address`, or memory_count if none does. One in the
// disjoint prefix (InterpreterRuntime.disjoint_count) is the first, before any past it, and the only one in it: so
// try each of the address entry's two hints if it is in the prefix, then the prefix from its newest down, then the
// memories past it from the first.
static uint32_t interpreter_memory_find(InterpreterRuntime* runtime, uint64_t address, uint64_t bytes)
{
    const InterpreterMemory* const memories = runtime->memories;
    const uint32_t count = runtime->memory_count;
    const uint32_t prefix = runtime->disjoint_count;
    const uint32_t entry = interpreter_memory_recent(address);
    const uint32_t hint = runtime->recent[entry];
    uint32_t found = hint < prefix && interpreter_memory_holds(&memories[hint], address, bytes) ? hint : count;
    if (found == count)
    {
        const uint32_t evicted = runtime->evicted[entry];
        if (evicted != hint && evicted < prefix && interpreter_memory_holds(&memories[evicted], address, bytes))
        {
            found = evicted;
        }
        else
        {
            for (uint32_t i = prefix; found == count && i > 0; i -= 1)
            {
                found = interpreter_memory_holds(&memories[i - 1], address, bytes) ? i - 1 : count;
            }
            for (uint32_t i = prefix; found == count && i < count; i += 1)
            {
                found = interpreter_memory_holds(&memories[i], address, bytes) ? i : count;
            }
            // A scan installs a new pair. A hit in either slot uses it without rewriting the pair.
            if (found != count && found != hint)
            {
                runtime->evicted[entry] = hint;
                runtime->recent[entry] = found;
            }
        }
    }
    return found;
}

// A scalar's `bytes` (1 to 16) bytes at `address`, as a value's low bytes and the rest 0, by two fixed-size loads that may
// overlap, or a byte at a time through volatile accesses where `observable` (a volatile object's bytes, each read once, in
// order). The value is returned, not written through a pointer: a sanitizer's build instruments a fixed-size access
// inline, where a copy of a variable size is a call into its runtime (MemorySanitizer's copies the origins and, at
// -fsanitize-memory-track-origins=2, unwinds the stack), and a local whose address a copy takes is poisoned and cleared
// at every step it is declared in; the interpreters load a scalar at most of their steps (#2758).
static InterpreterValue interpreter_load_value(uint64_t address, uint64_t bytes, bool observable)
{
    const uint8_t* from = (const uint8_t*)(uintptr_t)address;
    InterpreterValue result = { 0 };
    if (observable)
    {
        const volatile uint8_t* source = from;
        for (uint64_t byte = 0; byte < bytes; byte += 1)
        {
            const uint64_t loaded = source[byte];
            result.low |= byte < 8 ? loaded << (8 * byte) : 0;
            result.high |= byte >= 8 ? loaded << (8 * (byte - 8)) : 0;
        }
    }
    else if (bytes > 8)
    {
        uint64_t last = 0;
        memcpy(&result.low, from, 8);
        memcpy(&last, from + bytes - 8, 8);
        result.high = last >> (8 * (16 - bytes));
    }
    else if (bytes >= 4)
    {
        uint32_t first = 0;
        uint32_t last = 0;
        memcpy(&first, from, 4);
        memcpy(&last, from + bytes - 4, 4);
        result.low = first | (uint64_t)last << (8 * (bytes - 4));
    }
    else if (bytes >= 2)
    {
        uint16_t first = 0;
        uint16_t last = 0;
        memcpy(&first, from, 2);
        memcpy(&last, from + bytes - 2, 2);
        result.low = first | (uint64_t)last << (8 * (bytes - 2));
    }
    else if (bytes == 1)
    {
        result.low = from[0];
    }
    return result;
}

// Stores a scalar value's low `bytes` (1 to 16) bytes at `address`, as interpreter_load_value loads them: by two
// fixed-size stores that may overlap, or a byte at a time through volatile accesses where `observable`.
static void interpreter_store_value(uint64_t address, InterpreterValue value, uint64_t bytes, bool observable)
{
    uint8_t* to = (uint8_t*)(uintptr_t)address;
    if (observable)
    {
        volatile uint8_t* destination = to;
        for (uint64_t byte = 0; byte < bytes; byte += 1)
        {
            destination[byte] = (uint8_t)(byte < 8 ? value.low >> (8 * byte) : value.high >> (8 * (byte - 8)));
        }
    }
    else if (bytes > 8)
    {
        // The last 8 bytes: the low word's past bytes - 8 and the high word's first bytes - 8.
        const uint64_t first = value.low;
        const uint64_t last = bytes == 16 ? value.high : value.low >> (8 * (bytes - 8)) | value.high << (8 * (16 - bytes));
        memcpy(to, &first, 8);
        memcpy(to + bytes - 8, &last, 8);
    }
    else if (bytes >= 4)
    {
        const uint32_t first = (uint32_t)value.low;
        const uint32_t last = (uint32_t)(value.low >> (8 * (bytes - 4)));
        memcpy(to, &first, 4);
        memcpy(to + bytes - 4, &last, 4);
    }
    else if (bytes >= 2)
    {
        const uint16_t first = (uint16_t)value.low;
        const uint16_t last = (uint16_t)(value.low >> (8 * (bytes - 2)));
        memcpy(to, &first, 2);
        memcpy(to + bytes - 2, &last, 2);
    }
    else if (bytes == 1)
    {
        to[0] = (uint8_t)value.low;
    }
}

// Marks `bytes` defined bytes from `defined` as memset(defined, 1, bytes) does, by two fixed-size stores that may overlap
// up to 16 bytes (every store the interpreters run marks its bytes, interpreter_load_value's reason) and by memset past
// them.
static void interpreter_define_bytes(uint8_t* defined, uint64_t bytes)
{
    const uint64_t ones = UINT64_C(0x0101010101010101);
    if (bytes >= 8 && bytes <= 16)
    {
        memcpy(defined, &ones, 8);
        memcpy(defined + bytes - 8, &ones, 8);
    }
    else if (bytes >= 4 && bytes < 8)
    {
        const uint32_t word = (uint32_t)ones;
        memcpy(defined, &word, 4);
        memcpy(defined + bytes - 4, &word, 4);
    }
    else if (bytes >= 2 && bytes < 4)
    {
        const uint16_t word = (uint16_t)ones;
        memcpy(defined, &word, 2);
        memcpy(defined + bytes - 2, &word, 2);
    }
    else if (bytes == 1)
    {
        defined[0] = 1;
    }
    else if (bytes > 16)
    {
        memset(defined, 1, bytes);
    }
}

static InterpreterStatus interpreter_memory_access(InterpreterRuntime* runtime, uint64_t address, uint64_t bytes, bool write)
{
    InterpreterStatus result = runtime->check_memory ? INTERPRETER_MEMORY : INTERPRETER_OK;
    if (bytes == 0)
    {
        result = INTERPRETER_OK;
    }
    else if (address == 0 || bytes > UINT64_MAX - address)
    {
        result = INTERPRETER_MEMORY;
    }
    else
    {
        const uint32_t found = interpreter_memory_find(runtime, address, bytes);
        if (found != runtime->memory_count)
        {
            const InterpreterMemory* memory = &runtime->memories[found];
            const uint64_t offset = address - (uint64_t)(uintptr_t)memory->bytes;
            result = write && !memory->writable ? INTERPRETER_MEMORY : INTERPRETER_OK;
            if (result == INTERPRETER_OK && memory->defined != 0 && write)
            {
                interpreter_define_bytes(memory->defined + offset, bytes);
            }
            for (uint64_t b = 0; result == INTERPRETER_OK && memory->defined != 0 && !write && runtime->check_undefined && b < bytes; b += 1)
            {
                result = memory->defined[offset + b] == 0 ? INTERPRETER_UNDEFINED : result;
            }
        }
    }
    return result;
}

// Object-representation transfers share one bounds and permission policy: a range must fit one registered
// allocation, and unchecked memory admits only ranges that no allocation overlaps, so a tail cannot escape a known
// object. The native copy bridge and the typed copy below both read this rule and must stay on it.
static bool interpreter_memory_range(InterpreterRuntime* runtime, uint64_t address, uint64_t bytes, bool write, InterpreterMemory** memory_out, uint64_t* offset_out)
{
    *memory_out = 0;
    *offset_out = 0;
    bool result = bytes == 0;
    if (bytes != 0 && address != 0 && bytes <= UINT64_MAX - address)
    {
        bool known = false;
        bool found = false;
        const uint64_t end = address + bytes;
        for (uint32_t i = 0; i < runtime->memory_count && !found; i += 1)
        {
            InterpreterMemory* memory = &runtime->memories[i];
            const uint64_t base = (uint64_t)(uintptr_t)memory->bytes;
            const uint64_t offset = address - base;
            const uint64_t memory_end = base + memory->size;
            known |= (address >= base && offset <= memory->size) || (address < memory_end && base < end);
            if (address >= base && offset <= memory->size && bytes <= memory->size - offset)
            {
                *memory_out = memory;
                *offset_out = offset;
                found = true;
                result = !write || memory->writable;
            }
        }
        if (!found)
        {
            result = !known && !runtime->check_memory;
        }
    }
    return result;
}

// COPY transports an object representation, not scalar values: checking a source must not diagnose its padding,
// and checking a destination must not define it before the source map is copied (in particular for self-copy).
static bool interpreter_typed_copy_range(InterpreterRuntime* runtime, uint64_t address, uint64_t bytes, bool write, uint8_t** defined)
{
    *defined = 0;
    InterpreterMemory* memory = 0;
    uint64_t offset = 0;
    const bool result = interpreter_memory_range(runtime, address, bytes, write, &memory, &offset);
    if (result && memory != 0 && memory->defined != 0)
    {
        *defined = memory->defined + offset;
    }
    return result;
}

static InterpreterStatus interpreter_representation_copy(InterpreterRuntime* runtime, uint64_t destination, uint64_t source, uint64_t bytes, bool move)
{
    InterpreterStatus status = INTERPRETER_INVALID;
    if (bytes != 0)
    {
        uint8_t* source_defined = 0;
        uint8_t* destination_defined = 0;
        if (!interpreter_typed_copy_range(runtime, source, bytes, false, &source_defined) ||
            !interpreter_typed_copy_range(runtime, destination, bytes, true, &destination_defined))
        {
            status = INTERPRETER_MEMORY;
        }
        // Tier 0's COPY contract admits identical or disjoint ranges, not partial overlap, but in its move form (#1373),
        // whose ranges may overlap. The range checks above have proved these additions cannot wrap. A rejected transfer
        // changes neither bytes nor their metadata.
        else if (move || destination == source || destination + bytes <= source || source + bytes <= destination)
        {
            if (destination != source)
            {
                memmove((void*)(uintptr_t)destination, (const void*)(uintptr_t)source, bytes);
            }
            if (destination_defined != 0)
            {
                if (source_defined != 0)
                {
                    memmove(destination_defined, source_defined, bytes);
                }
                else
                {
                    memset(destination_defined, 1, bytes);
                }
            }
            status = INTERPRETER_OK;
        }
    }
    return status;
}

// A COPY of `value`'s bytes, or its move form's (tier0_copy_moves).
static InterpreterStatus interpreter_typed_copy(InterpreterRuntime* runtime, uint64_t destination, uint64_t source, uint64_t value)
{
    const InterpreterStatus status = value <= BUSTER_TIER0_MAX_COPY_VALUE ? interpreter_representation_copy(runtime, destination, source, tier0_copy_bytes(value), tier0_copy_moves(value)) :
                                                                         INTERPRETER_INVALID;
    return status;
}

// The typed front keeps signedness in its class column. Values are normalized at every producer, so arithmetic never
// depends on incidental register extension. Conversions to integers outside C's defined range report arithmetic faults.
static uint64_t interpreter_typed_normalize(uint32_t class, uint64_t value)
{
    uint64_t result = value;
    switch (class)
    {
    case BUSTER_TYPED_CLASS_I8:
        result = (uint64_t)(int64_t)(int8_t)value;
        break;
    case BUSTER_TYPED_CLASS_U8:
        result = (uint8_t)value;
        break;
    case BUSTER_TYPED_CLASS_I16:
        result = (uint64_t)(int64_t)(int16_t)value;
        break;
    case BUSTER_TYPED_CLASS_U16:
        result = (uint16_t)value;
        break;
    case BUSTER_TYPED_CLASS_I32:
        result = (uint64_t)(int64_t)(int32_t)value;
        break;
    case BUSTER_TYPED_CLASS_U32:
    case BUSTER_TYPED_CLASS_F32:
        result = (uint32_t)value;
        break;
    default:
        break;
    }
    return result;
}

static long double interpreter_typed_float(uint32_t class, uint64_t value)
{
    long double result;
    if (class == BUSTER_TYPED_CLASS_F32)
    {
        float f;
        const uint32_t bits = (uint32_t)value;
        memcpy(&f, &bits, sizeof(f));
        result = f;
    }
    else
    {
        double d;
        memcpy(&d, &value, sizeof(d));
        result = d;
    }
    return result;
}

static uint64_t interpreter_typed_float_bits(uint32_t class, long double value)
{
    uint64_t result = 0;
    if (class == BUSTER_TYPED_CLASS_F32)
    {
        const float f = (float)value;
        uint32_t bits;
        memcpy(&bits, &f, sizeof(bits));
        result = bits;
    }
    else
    {
        const double d = (double)value;
        memcpy(&result, &d, sizeof(result));
    }
    return result;
}

static uint64_t interpreter_typed_convert(uint32_t to, uint32_t from, uint64_t value, InterpreterStatus* status)
{
    uint64_t result = 0;
    const bool from_floating = tier0_class_floating(from);
    const bool to_floating = tier0_class_floating(to);
    if (from_floating && to_floating)
    {
        result = interpreter_typed_float_bits(to, interpreter_typed_float(from, value));
    }
    else if (to_floating)
    {
        const long double number = tier0_class_signed(from) ? (long double)(int64_t)value : (long double)value;
        result = interpreter_typed_float_bits(to, number);
    }
    else if (from_floating)
    {
        const long double number = interpreter_typed_float(from, value);
        const uint32_t bits = 8 * tier0_class_bytes(to);
        const bool sign = tier0_class_signed(to);
        const long double high = sign ? (long double)(1ull << (bits - 1)) : bits == 64 ? 18446744073709551616.0L : (long double)(1ull << bits);
        const long double low = sign ? -high : 0.0L;
        // Truncation toward zero permits negative fractional values above -1 for unsigned destinations.
        const bool fits = number == number && number < high && (sign ? number > low - 1.0L : number > -1.0L);
        if (!fits)
        {
            *status = INTERPRETER_ARITHMETIC;
        }
        else
        {
            result = sign ? (uint64_t)(int64_t)number : (uint64_t)number;
        }
    }
    else
    {
        result = value;
    }
    result = interpreter_typed_normalize(to, result);
    return result;
}

// A mask's entry (#179), its bits in a value's low word (zeros past its width) and its bytes in its high word: a
// conversion to a mask (the integer's bits, as C converts it to the unsigned integer of the mask's width) or from one (as
// C converts that unsigned integer to the class), LOAD, STORE and SET of the mask's bytes at an address, and AND, OR, XOR
// and NOT of masks of one width; `value` the mask's bytes, which the operands have. The stack's top is *top, with room
// for the entry's operands, which the caller checked. Returns the status.
static InterpreterStatus interpreter_typed_mask(uint32_t kind, uint32_t class, uint64_t value, InterpreterValue* stack, uint8_t* classes, uint32_t* top,
                                                InterpreterRuntime* runtime)
{
    const uint64_t bits = value >= 8 ? UINT64_MAX : (UINT64_C(1) << (8 * value)) - 1;
    InterpreterStatus status = tier0_mask_bytes_valid(value) ? INTERPRETER_OK : INTERPRETER_INVALID;
    uint32_t t = *top;
    const bool binary = kind == BUSTER_TYPED_AND || kind == BUSTER_TYPED_OR || kind == BUSTER_TYPED_XOR;
    if (status != INTERPRETER_OK)
    {
    }
    else if (kind == BUSTER_TYPED_CONVERT && class == BUSTER_TYPED_CLASS_MASK)
    {
        status = tier0_class_integer(classes[t - 1]) ? INTERPRETER_OK : INTERPRETER_INVALID;
        stack[t - 1] = (InterpreterValue){ .low = stack[t - 1].low & bits, .high = value };
        classes[t - 1] = BUSTER_TYPED_CLASS_MASK;
    }
    else if (kind == BUSTER_TYPED_CONVERT)
    {
        status = tier0_class_integer(class) && stack[t - 1].high == value ? INTERPRETER_OK : INTERPRETER_INVALID;
        stack[t - 1] = (InterpreterValue){ .low = interpreter_typed_normalize(class, stack[t - 1].low) };
        classes[t - 1] = (uint8_t)class;
    }
    else if (kind == BUSTER_TYPED_LOAD)
    {
        const uint64_t address = stack[t - 1].low;
        status = classes[t - 1] == BUSTER_TYPED_CLASS_U64 ? interpreter_memory_access(runtime, address, value, false) : INTERPRETER_INVALID;
        uint64_t loaded = 0;
        if (status == INTERPRETER_OK)
        {
            memcpy(&loaded, (const void*)(uintptr_t)address, value);
        }
        stack[t - 1] = (InterpreterValue){ .low = loaded, .high = value };
        classes[t - 1] = BUSTER_TYPED_CLASS_MASK;
    }
    else if (kind == BUSTER_TYPED_STORE || kind == BUSTER_TYPED_SET)
    {
        const uint64_t address = stack[t - 2].low;
        const bool shaped = classes[t - 2] == BUSTER_TYPED_CLASS_U64 && classes[t - 1] == BUSTER_TYPED_CLASS_MASK && stack[t - 1].high == value;
        status = shaped ? interpreter_memory_access(runtime, address, value, true) : INTERPRETER_INVALID;
        if (status == INTERPRETER_OK)
        {
            memcpy((void*)(uintptr_t)address, &stack[t - 1].low, value);
        }
        stack[t - 2] = stack[t - 1];
        classes[t - 2] = BUSTER_TYPED_CLASS_MASK;
        t -= kind == BUSTER_TYPED_STORE ? 1 : 2;
    }
    else if (binary)
    {
        const bool shaped = classes[t - 2] == BUSTER_TYPED_CLASS_MASK && classes[t - 1] == BUSTER_TYPED_CLASS_MASK && stack[t - 2].high == value && stack[t - 1].high == value;
        status = shaped ? INTERPRETER_OK : INTERPRETER_INVALID;
        const uint64_t a = stack[t - 2].low;
        const uint64_t b = stack[t - 1].low;
        stack[t - 2].low = kind == BUSTER_TYPED_AND ? a & b : kind == BUSTER_TYPED_OR ? a | b : a ^ b;
        t -= 1;
    }
    else if (kind == BUSTER_TYPED_NOT)
    {
        status = classes[t - 1] == BUSTER_TYPED_CLASS_MASK && stack[t - 1].high == value ? INTERPRETER_OK : INTERPRETER_INVALID;
        stack[t - 1].low = ~stack[t - 1].low & bits;
    }
    else
    {
        status = INTERPRETER_INVALID;
    }
    *top = t;
    return status;
}

static uint64_t interpreter_typed_binary(uint32_t kind, uint32_t class, uint64_t a, uint64_t b, InterpreterStatus* status)
{
    uint64_t result = 0;
    if (tier0_class_floating(class))
    {
        if (kind > BUSTER_TYPED_DIV)
        {
            *status = INTERPRETER_INVALID;
        }
        else if (class == BUSTER_TYPED_CLASS_F32)
        {
            const float x = (float)interpreter_typed_float(class, a);
            const float y = (float)interpreter_typed_float(class, b);
            const float number = kind == BUSTER_TYPED_ADD ? x + y : kind == BUSTER_TYPED_SUB ? x - y : kind == BUSTER_TYPED_MUL ? x * y : x / y;
            result = interpreter_typed_float_bits(class, number);
        }
        else
        {
            const double x = (double)interpreter_typed_float(class, a);
            const double y = (double)interpreter_typed_float(class, b);
            const double number = kind == BUSTER_TYPED_ADD ? x + y : kind == BUSTER_TYPED_SUB ? x - y : kind == BUSTER_TYPED_MUL ? x * y : x / y;
            result = interpreter_typed_float_bits(class, number);
        }
    }
    else
    {
        const bool sign = tier0_class_signed(class);
        const uint32_t width = tier0_class_bytes(class) == 8 ? 64 : 32;
        const uint32_t shift = (uint32_t)b & (width - 1);
        switch (kind)
        {
        case BUSTER_TYPED_ADD:
            result = a + b;
            break;
        case BUSTER_TYPED_SUB:
            result = a - b;
            break;
        case BUSTER_TYPED_MUL:
            result = a * b;
            break;
        case BUSTER_TYPED_AND:
            result = a & b;
            break;
        case BUSTER_TYPED_OR:
            result = a | b;
            break;
        case BUSTER_TYPED_XOR:
            result = a ^ b;
            break;
        case BUSTER_TYPED_SHL:
            result = a << shift;
            break;
        case BUSTER_TYPED_SHR:
            result = sign ? (uint64_t)((int64_t)a >> shift) : a >> shift;
            break;
        case BUSTER_TYPED_DIV:
        case BUSTER_TYPED_MOD:
        {
            const int64_t x = (int64_t)a;
            const int64_t y = (int64_t)b;
            const int64_t minimum = width == 64 ? INT64_MIN : INT32_MIN;
            if (b == 0 || (sign && x == minimum && y == -1))
            {
                *status = INTERPRETER_ARITHMETIC;
            }
            else if (sign)
            {
                result = kind == BUSTER_TYPED_DIV ? (uint64_t)(x / y) : (uint64_t)(x % y);
            }
            else
            {
                result = kind == BUSTER_TYPED_DIV ? a / b : a % b;
            }
            break;
        }
        default:
            *status = INTERPRETER_INVALID;
            break;
        }
        result = interpreter_typed_normalize(class, result);
    }
    return result;
}

static uint64_t interpreter_typed_compare(uint32_t kind, uint32_t class, uint64_t a, uint64_t b)
{
    bool equal;
    bool less;
    bool greater;
    if (tier0_class_floating(class))
    {
        const long double x = interpreter_typed_float(class, a);
        const long double y = interpreter_typed_float(class, b);
        equal = x == y;
        less = x < y;
        greater = x > y;
    }
    else if (tier0_class_signed(class))
    {
        equal = a == b;
        less = (int64_t)a < (int64_t)b;
        greater = (int64_t)a > (int64_t)b;
    }
    else
    {
        equal = a == b;
        less = a < b;
        greater = a > b;
    }
    const bool holds = kind == BUSTER_TYPED_EQ ? equal : kind == BUSTER_TYPED_NE ? !equal : kind == BUSTER_TYPED_LT ? less : kind == BUSTER_TYPED_LE ? less || equal : kind == BUSTER_TYPED_GT ? greater : greater || equal;
    return holds;
}

static uint16_t interpreter_typed_ir_type(uint32_t class)
{
    static const uint16_t types[BUSTER_TYPED_CLASSES] = {
        IR_VOID,
        IR_I8,
        IR_I8,
        IR_I16,
        IR_I16,
        IR_I32,
        IR_I32,
        IR_I64,
        IR_I64,
        IR_F32,
        IR_F64,
        IR_F80,
        IR_I128,
        IR_I128,
        IR_VOID,
    };
    const uint16_t result = types[class];
    return result;
}

#include "interpreter_typed_value.c"

// Dynamic storage is lazy and frame-owned. Only allocations and distinct live stack positions allocate metadata.
// Saves at the same position share a handle. A restore searches issued handles without dereferencing input bits,
// removes only later dynamic objects, and rewinds their arena bytes/definedness together. Static locals precede it.

typedef struct InterpreterStackAllocation InterpreterStackAllocation;
struct InterpreterStackAllocation
{
    InterpreterStackAllocation* previous;
    uint8_t* bytes;
};

typedef struct InterpreterStackSave InterpreterStackSave;
struct InterpreterStackSave
{
    InterpreterStackSave* previous;
    InterpreterStackAllocation* allocation;
    uint64_t mark;
    uint64_t handle;
    uint64_t position;
};

typedef struct InterpreterStack InterpreterStack;
struct InterpreterStack
{
    InterpreterStackAllocation* allocation;
    InterpreterStackSave* saved;
    uint64_t position;
};

static InterpreterStatus interpreter_stack_allocate(InterpreterStack* stack, uint64_t size, uint32_t owner, InterpreterRuntime* runtime, Arena* arena, uint64_t* address)
{
    InterpreterStatus status = size > UINT64_MAX - 15 ? INTERPRETER_ARITHMETIC : INTERPRETER_OK;
    const uint64_t mark = arena->length;
    if (status == INTERPRETER_OK && size == 0)
    {
        // Zero reserves no bytes and changes no logical position, including across save bookkeeping. The address
        // may alias an older live object; memory checks still require a live registered extent for any access.
        if (stack->position == 0)
        {
            const uintptr_t position = (uintptr_t)arena->base + mark;
            stack->position = (position + 15) & ~(uintptr_t)15;
        }
        *address = stack->position;
    }
    else if (status == INTERPRETER_OK)
    {
        const uint64_t rounded = (size + 15) & ~UINT64_C(15);
        InterpreterStackAllocation* allocation = BUSTER_ARENA_PUSH_ARRAY(arena, InterpreterStackAllocation, 1);
        uint8_t* bytes = arena_push(arena, rounded, 16);
        uint8_t* defined = runtime->check_undefined ? arena_push(arena, rounded, 1) : 0;
        if (allocation == 0 || bytes == 0 || (runtime->check_undefined && defined == 0))
        {
            status = INTERPRETER_RESOURCE;
        }
        else
        {
            if (defined != 0)
            {
                memset(defined, 0, rounded);
            }
            if (!interpreter_memory_add(runtime, bytes, rounded, defined, true, owner))
            {
                status = INTERPRETER_RESOURCE;
            }
            else
            {
                *allocation = (InterpreterStackAllocation){
                    .previous = stack->allocation,
                    .bytes = bytes,
                };
                stack->allocation = allocation;
                *address = (uintptr_t)bytes;
                stack->position = *address;
            }
        }
    }
    if (status != INTERPRETER_OK)
    {
        arena_pop_to(arena, mark);
    }
    return status;
}

static InterpreterStatus interpreter_stack_save(InterpreterStack* stack, InterpreterRuntime* runtime, Arena* arena, uint64_t* handle)
{
    InterpreterStatus status = INTERPRETER_OK;
    if (stack->saved == 0 || stack->saved->allocation != stack->allocation)
    {
        const uintptr_t position = (uintptr_t)arena->base + arena->length;
        InterpreterStackSave* saved = runtime->stack_serial == UINT64_MAX ? 0 : BUSTER_ARENA_PUSH_ARRAY(arena, InterpreterStackSave, 1);
        if (saved == 0)
        {
            status = INTERPRETER_RESOURCE;
        }
        else
        {
            runtime->stack_serial += 1;
            stack->position = stack->position != 0 ? stack->position : (position + 15) & ~(uintptr_t)15;
            *saved = (InterpreterStackSave){
                .previous = stack->saved,
                .allocation = stack->allocation,
                .mark = arena->length,
                .handle = runtime->stack_serial,
                .position = stack->position,
            };
            stack->saved = saved;
        }
    }
    if (status == INTERPRETER_OK)
    {
        *handle = stack->saved->handle;
    }
    return status;
}

static InterpreterStatus interpreter_stack_restore(InterpreterStack* stack, uint64_t handle, InterpreterRuntime* runtime, Arena* arena)
{
    InterpreterStackSave* saved = stack->saved;
    while (saved != 0 && saved->handle != handle)
    {
        saved = saved->previous;
    }
    const InterpreterStatus status = saved == 0 ? INTERPRETER_INVALID : INTERPRETER_OK;
    if (status == INTERPRETER_OK)
    {
        while (stack->allocation != saved->allocation)
        {
            interpreter_memory_remove(runtime, stack->allocation->bytes);
            stack->allocation = stack->allocation->previous;
        }
        stack->saved = saved;
        stack->position = saved->position;
        arena_pop_to(arena, saved->mark);
    }
    return status;
}

typedef struct InterpreterTypedFrame InterpreterTypedFrame;
struct InterpreterTypedFrame
{
    uint32_t function;
    uint32_t entry;
    uint32_t stack_base;
    uint32_t local_base;
    uint8_t return_class;
    uint8_t call_class;
    uint64_t return_address;
    uint32_t return_bytes;
    uint64_t arena_mark;
    InterpreterStack dynamic;
};

static uint32_t interpreter_typed_find_function(const InterpreterProgram* program, SymbolId symbol)
{
    uint32_t result = UINT32_MAX;
    for (uint32_t f = 0; f < program->function_count; f += 1)
    {
        if (program->function_symbols[f] == symbol)
        {
            result = f;
            break;
        }
    }
    return result;
}

static const InterpreterBinding* interpreter_typed_find_binding(const InterpreterProgram* program, SymbolId symbol)
{
    const InterpreterBinding* result = 0;
    for (uint32_t b = 0; b < program->binding_count; b += 1)
    {
        if (program->bindings[b].symbol == symbol)
        {
            result = &program->bindings[b];
            break;
        }
    }
    return result;
}

static uint64_t interpreter_typed_function_address(const InterpreterProgram* program, uint32_t function)
{
    return program->function_addresses != 0 ? program->function_addresses[function] : (uint64_t)(uintptr_t)&program->functions[function];
}

static bool interpreter_typed_symbol_address(const InterpreterProgram* program, SymbolId symbol, uint64_t* address);

// log2 of the entries of a typed run's symbols (InterpreterTypedSymbol).
#define BUSTER_INTERPRETER_TYPED_SYMBOLS_LOG2 8u

// What a program symbol names in a typed run, which doesn't change while it runs: its address and whether it has one
// (interpreter_typed_symbol_address's), the data binding a GLOBAL's access reaches, and the function or native a direct
// CALL reaches (UINT32_MAX and 0 for none). A run keeps the symbols its steps named, each at its entry
// (interpreter_typed_symbol), so that each is the program's search once a run rather than at every step that names it:
// a C program's stream reads a global at each access, and the searches go through every function, native and binding
// (#2758).
typedef struct InterpreterTypedSymbol InterpreterTypedSymbol;
struct InterpreterTypedSymbol
{
    // The symbol plus 1, 0 for an entry no symbol has filled.
    uint64_t key;
    uint64_t address;
    const InterpreterBinding* binding;
    const InterpreterNativeBinding* native;
    uint32_t function;
    bool found;
};

// The index of `symbol`'s entry in a typed run's symbols: its multiplicative hash's top bits, so that a program's
// consecutive symbols spread across the entries.
static uint32_t interpreter_typed_symbol_entry(SymbolId symbol)
{
    return (uint32_t)(symbol * UINT32_C(0x9e3779b9)) >> (32 - BUSTER_INTERPRETER_TYPED_SYMBOLS_LOG2);
}

// `symbol`'s entry in `symbols` (1 << BUSTER_INTERPRETER_TYPED_SYMBOLS_LOG2 of them, zeroed at the run's start), filled
// from the program where another symbol, or none, holds it.
static const InterpreterTypedSymbol* interpreter_typed_symbol(const InterpreterProgram* program, InterpreterTypedSymbol* symbols, SymbolId symbol)
{
    InterpreterTypedSymbol* entry = &symbols[interpreter_typed_symbol_entry(symbol)];
    const uint64_t key = (uint64_t)symbol + 1;
    if (entry->key != key)
    {
        uint64_t address = 0;
        const bool found = interpreter_typed_symbol_address(program, symbol, &address);
        const InterpreterNativeBinding* native = 0;
        for (uint32_t n = 0; native == 0 && n < program->native_count; n += 1)
        {
            native = program->natives[n].symbol == symbol ? &program->natives[n] : 0;
        }
        entry->key = key;
        entry->address = address;
        entry->binding = interpreter_typed_find_binding(program, symbol);
        entry->native = native;
        entry->function = interpreter_typed_find_function(program, symbol);
        entry->found = found;
    }
    return entry;
}

// The host cannot call opaque interpreted-function tokens. Refuse scalar token arguments before entering it,
// including a native which only registers a callback for later (atexit/signal). Pointer-width integers share the
// stream's pointer representation, so a matching integer is conservatively refused too. Aggregate payloads and
// arbitrary memory reachable from a native argument have no pointer provenance in this oracle.
static bool interpreter_typed_native_arguments(const InterpreterProgram* program, const Tier0Function* caller, uint32_t first, const InterpreterValue* arguments, uint32_t count)
{
    bool valid = true;
    const uint32_t function_count = program->function_count;
    for (uint32_t a = 0; valid && a < count; a += 1)
    {
        const uint32_t class = caller->argument_classes[first + a];
        const uint32_t size = caller->argument_sizes != 0 ? caller->argument_sizes[first + a] : 0;
        if (size == 0 && (class == BUSTER_TYPED_CLASS_U64 || class == BUSTER_TYPED_CLASS_I64))
        {
            const uint64_t address = arguments[a].low;
            for (uint32_t f = 0; valid && f < function_count; f += 1)
            {
                valid = address != interpreter_typed_function_address(program, f);
            }
        }
    }
    return valid;
}

// Interpreted function addresses are opaque tokens naming stable caller-owned function rows. Native functions
// retain their host address. Neither kind is registered as readable data, and GLOBAL/STORE still require data.
static bool interpreter_typed_symbol_address(const InterpreterProgram* program, SymbolId symbol, uint64_t* address)
{
    const uint32_t function = interpreter_typed_find_function(program, symbol);
    bool found = function != UINT32_MAX;
    if (found)
    {
        *address = interpreter_typed_function_address(program, function);
    }
    for (uint32_t n = 0; !found && n < program->native_count; n += 1)
    {
        if (program->natives[n].symbol == symbol)
        {
            *address = (uint64_t)(uintptr_t)program->natives[n].address;
            found = program->natives[n].address != 0;
        }
    }
    for (uint32_t f = 0; !found && program->labels != 0 && f < program->function_count; f += 1)
    {
        const Tier0Function* function = &program->functions[f];
        for (uint32_t k = 0; !found && program->labels[f] != 0 && k < function->label_count; k += 1)
        {
            if (program->labels[f][k] == symbol)
            {
                *address = (uintptr_t)&function->label_entries[k];
                found = true;
            }
        }
    }
    if (!found)
    {
        const InterpreterBinding* binding = interpreter_typed_find_binding(program, symbol);
        if (binding != 0)
        {
            *address = (uint64_t)(uintptr_t)binding->bytes;
            found = true;
        }
    }
    return found;
}

static bool interpreter_typed_function_valid(const Tier0Function* function)
{
    // A segment override (#1447, Tier0Function.segments) is the generated code's alone: the interpreter has no segment
    // bases to add.
    bool result = function->count <= BUSTER_TIER0_MAX_ENTRIES && function->local_count <= BUSTER_TIER0_MAX_LOCALS && function->parameter_count <= function->local_count &&
                  !function->segments;
    result = result && (function->count == 0 || (function->kinds != 0 && function->classes != 0 && function->values != 0));
    result = result && (function->local_count == 0 || function->local_classes != 0);
    result = result && (function->call_count == 0 || (function->call_targets != 0 && function->call_first != 0 && function->call_argument_counts != 0 && function->call_variadic != 0));
    result = result && (function->argument_count == 0 || function->argument_classes != 0);
    // An asm statement placed in its caller (#1839, Tier0Function.call_asm) is machine code, which the interpreter doesn't run.
    result = result && function->asm_body_count == 0;
    // A local's optional object columns describe storage, not a value. Keep scalar cells in the fixed local array
    // and allocate object representations in their invocation's arena region. No object may silently become an
    // eight-byte cell. Address-only locals hold pointers to separately registered frame storage.
    uint64_t object_bytes = 0;
    bool object_parameters = false;
    for (uint32_t l = 0; result && l < function->local_count; l += 1)
    {
        const uint32_t class = function->local_classes[l];
        const uint32_t flags = function->local_flags != 0 ? function->local_flags[l] : 0;
        const uint32_t size = function->local_sizes != 0 ? function->local_sizes[l] : 0;
        const uint32_t role = flags & BUSTER_TYPED_LOCAL_ADDRESS_ONLY;
        result = (flags & ~(BUSTER_TYPED_LOCAL_ADDRESS_TAKEN | BUSTER_TYPED_LOCAL_ADDRESS_ONLY | BUSTER_TYPED_LOCAL_VOLATILE)) == 0 &&
                 ((flags & BUSTER_TYPED_LOCAL_VOLATILE) == 0 || (flags & BUSTER_TYPED_LOCAL_ADDRESS_TAKEN) != 0);
        if (role != 0)
        {
            result = result && (role & (role - 1)) == 0 && l >= function->parameter_count && class == BUSTER_TYPED_CLASS_U64 && size == 0 &&
                     (flags & BUSTER_TYPED_LOCAL_ADDRESS_TAKEN) != 0 && (role == BUSTER_TYPED_LOCAL_VA_LIST || function->incoming_variadic != 0);
        }
        else if (size != 0)
        {
            object_parameters |= l < function->parameter_count;
            result = result && class == BUSTER_TYPED_CLASS_VOID &&
                     (flags & BUSTER_TYPED_LOCAL_ADDRESS_TAKEN) != 0 && function->local_alignments != 0 &&
                     function->local_alignments[l] <= BUSTER_TIER0_MAX_OBJECT_ALIGNMENT_LOG2;
            if (result)
            {
                const uint64_t alignment = UINT64_C(1) << function->local_alignments[l];
                object_bytes = ((object_bytes + alignment - 1) & ~(alignment - 1)) + size;
                result = object_bytes <= BUSTER_TIER0_MAX_OBJECT_BYTES;
            }
        }
        else
        {
            result = result && class > BUSTER_TYPED_CLASS_VOID && class <= BUSTER_TYPED_CLASS_U128;
        }
    }
    result = result && (function->label_count == 0 || function->label_entries != 0);
    for (uint32_t k = 0; result && k < function->label_count; k += 1)
    {
        result = function->label_entries[k] <= function->count;
    }
    result = result && tier0_jump_tables_valid(function);
    if (result && function->incoming_variadic != 0)
    {
        const AbiCall incoming = *function->incoming_variadic;
        result = incoming.integer_registers <= BUSTER_ABI_INTEGER_ARGUMENTS && incoming.vector_registers <= BUSTER_ABI_VECTOR_ARGUMENTS &&
                 incoming.stack_alignment_log2 >= BUSTER_ABI_STACK_ALIGNMENT_LOG2 && incoming.stack_alignment_log2 <= BUSTER_TIER0_MAX_OBJECT_ALIGNMENT_LOG2 &&
                 incoming.stack_bytes <= INT32_MAX && incoming.stack_bytes % 8 == 0;
    }
    if (result && (object_parameters || function->incoming_variadic != 0) && function->parameter_count != 0)
    {
        result = function->parameters != 0 && tier0_parameters_valid(function);
    }
    for (uint32_t c = 0; result && c < function->call_count; c += 1)
    {
        result = function->call_first[c] <= function->argument_count && function->call_argument_counts[c] <= function->argument_count - function->call_first[c] && function->call_argument_counts[c] <= BUSTER_TIER0_MAX_CALL_ARGUMENTS;
    }
    bool aggregate_arguments = false;
    for (uint32_t a = 0; result && a < function->argument_count; a += 1)
    {
        result = function->argument_classes[a] > BUSTER_TYPED_CLASS_VOID && function->argument_classes[a] <= BUSTER_TYPED_CLASS_U128;
        const uint32_t size = function->argument_sizes != 0 ? function->argument_sizes[a] : 0;
        aggregate_arguments |= size != 0;
        result = result && size <= BUSTER_TIER0_MAX_ARGUMENT_BYTES && (size == 0 || function->argument_classes[a] == BUSTER_TYPED_CLASS_U64);
    }
    for (uint32_t c = 0; result && c < function->call_count; c += 1)
    {
        const uint32_t object = function->call_result_objects != 0 ? function->call_result_objects[c] : 0;
        result = object == 0 || object == BUSTER_TIER0_RESULT_HIDDEN || (object - 1 < function->local_count && tier0_is_object(function, object - 1));
        if (result && (function->calls != 0 || aggregate_arguments || object != 0))
        {
            result = function->calls != 0 && (function->argument_count == 0 || function->argument_locations != 0) && tier0_call_valid(function, c);
        }
    }
    result = result && (function->result_size == 0 || tier0_aggregate_result_valid(function->result, function->result_size));
    if (result && function->result.kind == BUSTER_ABI_RESULT_MEMORY)
    {
        result = function->parameter_count != 0 && function->local_classes[0] == BUSTER_TYPED_CLASS_U64 && !tier0_is_object(function, 0);
    }
    return result;
}

// An object's local cell holds its storage address; a scalar's cell is the storage itself. The descriptor was
// validated before execution, and this helper is called only after the local index has been checked.
// Whether a local's bytes are storage of their own (an object's, or a role's: interpreter_typed_enter's `storage`),
// whose address its cell holds, rather than its cell.
static bool interpreter_typed_local_indirect(const Tier0Function* function, uint32_t local)
{
    return tier0_is_object(function, local) || (function->local_flags != 0 && (function->local_flags[local] & BUSTER_TYPED_LOCAL_ADDRESS_ONLY) != 0);
}

static uint64_t interpreter_typed_local_address(const Tier0Function* function, InterpreterValue* locals, uint32_t base, uint32_t local)
{
    const bool indirect = interpreter_typed_local_indirect(function, local);
    const uint64_t result = indirect ? locals[base + local].low : (uint64_t)(uintptr_t)&locals[base + local];
    return result;
}

static InterpreterStatus interpreter_typed_enter(const Tier0Function* function, InterpreterValue* locals, uint8_t* defined, uint32_t local_base, const InterpreterValue* arguments, uint32_t count, const InterpreterTypedIncoming* incoming, InterpreterRuntime* runtime, uint32_t owner, Arena* arena)
{
    if (function->swift_error_parameter != 0)
    {
        return INTERPRETER_INVALID;
    }
    const uint64_t mark = arena->length;
    const uint32_t local_count = function->local_count;
    const bool check_undefined = runtime->check_undefined;
    InterpreterStatus result = count == function->parameter_count && (function->incoming_variadic == 0 || incoming != 0) ? INTERPRETER_OK : INTERPRETER_INVALID;
    for (uint32_t l = 0; result == INTERPRETER_OK && l < local_count; l += 1)
    {
        const uint32_t index = local_base + l;
        const bool object = tier0_is_object(function, l);
        const uint32_t role = function->local_flags != 0 ? function->local_flags[l] & BUSTER_TYPED_LOCAL_ADDRESS_ONLY : 0;
        if (role == BUSTER_TYPED_LOCAL_REGISTER_SAVE_AREA || role == BUSTER_TYPED_LOCAL_OVERFLOW_ARG_AREA)
        {
            uint32_t earlier = l;
            for (uint32_t p = 0; earlier == l && p < l; p += 1)
            {
                earlier = (function->local_flags[p] & BUSTER_TYPED_LOCAL_ADDRESS_ONLY) == role ? p : earlier;
            }
            if (earlier != l)
            {
                locals[index] = locals[local_base + earlier];
                continue;
            }
        }
        const bool overflow = role == BUSTER_TYPED_LOCAL_OVERFLOW_ARG_AREA;
        const uint64_t named = overflow ? function->incoming_variadic->stack_bytes : 0;
        const uint64_t size = role == BUSTER_TYPED_LOCAL_VA_LIST ? sizeof(AbiVaList) : role == BUSTER_TYPED_LOCAL_REGISTER_SAVE_AREA ? BUSTER_ABI_SAVE_AREA_BYTES :
                              overflow ? incoming->caller->calls[incoming->call].stack_bytes : object ? function->local_sizes[l] : tier0_class_bytes(function->local_classes[l]);
        const uint32_t alignment = overflow ? incoming->caller->calls[incoming->call].stack_alignment_log2 : object ? function->local_alignments[l] : 4;
        const bool storage = object || role != 0;
        if (named > size || alignment > BUSTER_TIER0_MAX_OBJECT_ALIGNMENT_LOG2)
        {
            result = INTERPRETER_INVALID;
            break;
        }
        uint8_t* bytes = storage ? arena_push(arena, size, UINT64_C(1) << alignment) : (uint8_t*)&locals[index];
        uint8_t* initialized = check_undefined ? (storage ? arena_push(arena, size, 1) : defined + (uint64_t)index * sizeof(InterpreterValue)) : 0;
        if (bytes == 0 || (check_undefined && initialized == 0))
        {
            result = INTERPRETER_RESOURCE;
        }
        else
        {
            // Zero bytes retain the unchecked oracle's deterministic convention; they are still undefined until a
            // producer writes them. An object's exact extent, not its alignment padding, is accessible.
            if (storage)
            {
                memset(bytes, 0, size);
                locals[index] = (InterpreterValue){ .low = (uintptr_t)bytes + named };
                if (initialized != 0)
                {
                    memset(initialized, 0, size);
                }
            }
            else
            {
                // Its cell and the cell's 16 defined bytes, an argument's value's defined and the rest not, as two words
                // each that depend on the local: every call sets its locals up, and a sanitizer's build makes a memset,
                // which the compiler makes of constant words, a call into its runtime (#2758).
                const InterpreterValue initial = l < count ? interpreter_typed_value(function->local_classes[l], arguments[l]) : (InterpreterValue){ 0 };
                locals[index].low = initial.low;
                locals[index].high = initial.high;
                if (initialized != 0)
                {
                    const uint64_t defined_bytes = l < count ? interpreter_typed_bytes(function->local_classes[l]) : 0;
                    const uint64_t ones = UINT64_C(0x0101010101010101);
                    const uint64_t low = defined_bytes >= 8 ? ones : defined_bytes == 0 ? 0 : ones >> (64 - 8 * defined_bytes);
                    const uint64_t high = defined_bytes > 8 ? ones >> (8 * (16 - defined_bytes)) : 0;
                    memcpy(initialized, &low, sizeof(low));
                    memcpy(initialized + sizeof(low), &high, sizeof(high));
                }
            }
            if (!interpreter_memory_add(runtime, bytes + named, size - named, initialized != 0 ? initialized + named : 0, true, owner))
            {
                result = INTERPRETER_RESOURCE;
            }
            if (result == INTERPRETER_OK && object && l < count && function->parameters[l].kind != BUSTER_ABI_LOCATION_IGNORE)
            {
                result = interpreter_representation_copy(runtime, (uintptr_t)bytes, arguments[l].low, size, false);
            }
        }
    }
    if (result == INTERPRETER_OK && function->incoming_variadic != 0)
    {
        result = interpreter_typed_variadic(function, incoming, locals, local_base, runtime, arena);
    }
    if (result != INTERPRETER_OK)
    {
        interpreter_memory_remove_owner(runtime, owner);
        arena_pop_to(arena, mark);
    }
    return result;
}

// A typed kind's traits (interpreter_typed_kinds): the values its entry takes from the stack and pushes, whether the
// interpreter refuses it (a machine row's frame address or tail call has no model here, and NONE is no entry), and whether
// it may be of class VOID.
#define BUSTER_INTERPRETER_TYPED_NEEDED 3u
#define BUSTER_INTERPRETER_TYPED_PUSHED 4u
#define BUSTER_INTERPRETER_TYPED_REFUSED 8u
#define BUSTER_INTERPRETER_TYPED_VOID 16u

// Each kind's traits. A CALL's and an X86 bit row's operands depend on the entry, and a RETURN of VOID takes none
// (interpreter_typed_run); the refused kinds have the operands the other kinds' rule gives them. One load at every step
// rather than chains of compares of the kind, each of which a sanitizer's build checks again (#2758).
static const uint8_t interpreter_typed_kinds[BUSTER_TYPED_KINDS] = {
    [BUSTER_TYPED_NONE] = 1 | BUSTER_INTERPRETER_TYPED_REFUSED,
    [BUSTER_TYPED_CONST] = BUSTER_INTERPRETER_TYPED_PUSHED,
    [BUSTER_TYPED_LOCAL] = BUSTER_INTERPRETER_TYPED_PUSHED,
    [BUSTER_TYPED_LOCAL_ADDRESS] = BUSTER_INTERPRETER_TYPED_PUSHED,
    [BUSTER_TYPED_GLOBAL] = BUSTER_INTERPRETER_TYPED_PUSHED,
    [BUSTER_TYPED_GLOBAL_ADDRESS] = BUSTER_INTERPRETER_TYPED_PUSHED,
    [BUSTER_TYPED_DUP] = 1 | BUSTER_INTERPRETER_TYPED_PUSHED,
    [BUSTER_TYPED_NEG] = 1,
    [BUSTER_TYPED_NOT] = 1,
    [BUSTER_TYPED_CONVERT] = 1,
    [BUSTER_TYPED_LOAD] = 1,
    [BUSTER_TYPED_ADD] = 2,
    [BUSTER_TYPED_SUB] = 2,
    [BUSTER_TYPED_MUL] = 2,
    [BUSTER_TYPED_DIV] = 2,
    [BUSTER_TYPED_MOD] = 2,
    [BUSTER_TYPED_AND] = 2,
    [BUSTER_TYPED_OR] = 2,
    [BUSTER_TYPED_XOR] = 2,
    [BUSTER_TYPED_SHL] = 2,
    [BUSTER_TYPED_SHR] = 2,
    [BUSTER_TYPED_PTR_ADD] = 2,
    [BUSTER_TYPED_EQ] = 2,
    [BUSTER_TYPED_NE] = 2,
    [BUSTER_TYPED_LT] = 2,
    [BUSTER_TYPED_LE] = 2,
    [BUSTER_TYPED_GT] = 2,
    [BUSTER_TYPED_GE] = 2,
    [BUSTER_TYPED_STORE] = 2,
    [BUSTER_TYPED_SET] = 2,
    [BUSTER_TYPED_STORE_LOCAL] = 1,
    [BUSTER_TYPED_SET_LOCAL] = 1,
    [BUSTER_TYPED_STORE_GLOBAL] = 1,
    [BUSTER_TYPED_SET_GLOBAL] = 1,
    [BUSTER_TYPED_CALL] = BUSTER_INTERPRETER_TYPED_VOID,
    [BUSTER_TYPED_DISCARD] = 1,
    [BUSTER_TYPED_BRANCH_FALSE] = 1,
    [BUSTER_TYPED_BRANCH_TRUE] = 1,
    [BUSTER_TYPED_JUMP] = BUSTER_INTERPRETER_TYPED_VOID,
    [BUSTER_TYPED_JUMP_VALUE] = 1,
    [BUSTER_TYPED_RETURN] = 1 | BUSTER_INTERPRETER_TYPED_VOID,
    [BUSTER_TYPED_COPY] = 2 | BUSTER_INTERPRETER_TYPED_VOID,
    [BUSTER_TYPED_ALLOCA] = 1,
    [BUSTER_TYPED_STACK_SAVE] = BUSTER_INTERPRETER_TYPED_PUSHED,
    [BUSTER_TYPED_STACK_RESTORE] = 1,
    [BUSTER_TYPED_FRAME_ADDRESS] = 1 | BUSTER_INTERPRETER_TYPED_REFUSED,
    [BUSTER_TYPED_JUMP_INDIRECT] = 1,
    [BUSTER_TYPED_TAIL_CALL] = 1 | BUSTER_INTERPRETER_TYPED_REFUSED,
    [BUSTER_TYPED_X86] = 0,
    [BUSTER_TYPED_FENCE] = BUSTER_INTERPRETER_TYPED_VOID,
    [BUSTER_TYPED_ATOMIC_RMW] = 2,
    [BUSTER_TYPED_ATOMIC_CAS] = 2,
};
_Static_assert(BUSTER_TYPED_KINDS == 52, "interpreter_typed_kinds has a row for each typed kind");

// Each class's traits: whether the interpreter runs values of it (every scalar class to U128's, and a mask's), and
// whether it is an integer's (tier0_class_integer's or tier0_class_int128's). A load by the class at each step, as
// interpreter_typed_kinds' by the kind (#2758).
#define BUSTER_INTERPRETER_TYPED_CLASS_RUN 1u
#define BUSTER_INTERPRETER_TYPED_CLASS_INTEGER 2u
static const uint8_t interpreter_typed_class_traits[BUSTER_TYPED_CLASS_LIMIT] = {
    [BUSTER_TYPED_CLASS_VOID] = BUSTER_INTERPRETER_TYPED_CLASS_RUN,
    [BUSTER_TYPED_CLASS_I8] = BUSTER_INTERPRETER_TYPED_CLASS_RUN | BUSTER_INTERPRETER_TYPED_CLASS_INTEGER,
    [BUSTER_TYPED_CLASS_U8] = BUSTER_INTERPRETER_TYPED_CLASS_RUN | BUSTER_INTERPRETER_TYPED_CLASS_INTEGER,
    [BUSTER_TYPED_CLASS_I16] = BUSTER_INTERPRETER_TYPED_CLASS_RUN | BUSTER_INTERPRETER_TYPED_CLASS_INTEGER,
    [BUSTER_TYPED_CLASS_U16] = BUSTER_INTERPRETER_TYPED_CLASS_RUN | BUSTER_INTERPRETER_TYPED_CLASS_INTEGER,
    [BUSTER_TYPED_CLASS_I32] = BUSTER_INTERPRETER_TYPED_CLASS_RUN | BUSTER_INTERPRETER_TYPED_CLASS_INTEGER,
    [BUSTER_TYPED_CLASS_U32] = BUSTER_INTERPRETER_TYPED_CLASS_RUN | BUSTER_INTERPRETER_TYPED_CLASS_INTEGER,
    [BUSTER_TYPED_CLASS_I64] = BUSTER_INTERPRETER_TYPED_CLASS_RUN | BUSTER_INTERPRETER_TYPED_CLASS_INTEGER,
    [BUSTER_TYPED_CLASS_U64] = BUSTER_INTERPRETER_TYPED_CLASS_RUN | BUSTER_INTERPRETER_TYPED_CLASS_INTEGER,
    [BUSTER_TYPED_CLASS_F32] = BUSTER_INTERPRETER_TYPED_CLASS_RUN,
    [BUSTER_TYPED_CLASS_F64] = BUSTER_INTERPRETER_TYPED_CLASS_RUN,
    [BUSTER_TYPED_CLASS_F80] = BUSTER_INTERPRETER_TYPED_CLASS_RUN,
    [BUSTER_TYPED_CLASS_I128] = BUSTER_INTERPRETER_TYPED_CLASS_RUN | BUSTER_INTERPRETER_TYPED_CLASS_INTEGER,
    [BUSTER_TYPED_CLASS_U128] = BUSTER_INTERPRETER_TYPED_CLASS_RUN | BUSTER_INTERPRETER_TYPED_CLASS_INTEGER,
    [BUSTER_TYPED_CLASS_VECTOR] = 0,
    [BUSTER_TYPED_CLASS_MASK] = BUSTER_INTERPRETER_TYPED_CLASS_RUN,
};
_Static_assert(BUSTER_TYPED_CLASS_LIMIT == 16 && BUSTER_TYPED_CLASS_U128 == 13 && BUSTER_TYPED_CLASS_MASK == 15,
               "interpreter_typed_class_traits has a row for each class");

// An entry as interpreter_typed_run's step reads it (#2758): its kind, class and value read together, rather than from
// three columns and then compared again at every step, each load and compare of which a sanitizer's build checks by
// itself. Its value is the entry's without the volatile mark of an access, which the step ignores (the interpreter
// makes every access). A kind past the kinds is NONE's and a class past the classes VECTOR's: the step refuses each
// as it refuses those, at its first check of them, before which only an X86 row's operation reads the class (and the
// operation's record goes with the run). The entry past a function's last is the step's end of it, a RETURN of VOID.
typedef struct InterpreterTypedEntry InterpreterTypedEntry;
struct InterpreterTypedEntry
{
    uint64_t value;
    uint8_t kind;
    uint8_t class;
    // A local's entry's facts (BUSTER_INTERPRETER_TYPED_LOCAL_*), which its function's columns fix: read only at a
    // local's step.
    uint8_t local;
};

// A LOCAL, LOCAL_ADDRESS, STORE_LOCAL or SET_LOCAL entry whose local the function has and whose class, but for an
// address, is the local's or an object's view of it (the step refuses any other), and whose local's bytes are storage
// of their own, whose address its cell holds (interpreter_typed_local_indirect).
#define BUSTER_INTERPRETER_TYPED_LOCAL_VALID 1u
#define BUSTER_INTERPRETER_TYPED_LOCAL_INDIRECT 2u

static void interpreter_typed_decode(const Tier0Function* function, InterpreterTypedEntry* entries)
{
    for (uint32_t i = 0; i < function->count; i += 1)
    {
        const uint32_t kind = function->kinds[i];
        const uint32_t class = function->classes[i];
        const bool marked = kind == BUSTER_TYPED_LOAD || kind == BUSTER_TYPED_STORE || kind == BUSTER_TYPED_SET || kind == BUSTER_TYPED_COPY;
        const uint64_t value = function->values[i];
        const uint32_t decoded_class = class < BUSTER_TYPED_CLASS_LIMIT ? class : BUSTER_TYPED_CLASS_VECTOR;
        const bool local = kind == BUSTER_TYPED_LOCAL || kind == BUSTER_TYPED_LOCAL_ADDRESS || kind == BUSTER_TYPED_STORE_LOCAL || kind == BUSTER_TYPED_SET_LOCAL;
        // Only a local the function has is looked up, and an object's view of it only where the function has the
        // locals' flags, which tier0_value_object reads (a function may have sizes without flags).
        const bool in_range = local && value < function->local_count;
        const bool object = in_range && function->local_flags != 0 && tier0_value_object(function, value, decoded_class);
        const bool valid = in_range && (kind == BUSTER_TYPED_LOCAL_ADDRESS || function->local_classes[value] == decoded_class || object);
        const bool indirect = valid && interpreter_typed_local_indirect(function, (uint32_t)value);
        entries[i].value = marked ? value & ~BUSTER_TYPED_ACCESS_VOLATILE : value;
        entries[i].kind = (uint8_t)(kind < BUSTER_TYPED_KINDS ? kind : BUSTER_TYPED_NONE);
        entries[i].class = (uint8_t)decoded_class;
        entries[i].local = (uint8_t)((valid ? BUSTER_INTERPRETER_TYPED_LOCAL_VALID : 0) | (indirect ? BUSTER_INTERPRETER_TYPED_LOCAL_INDIRECT : 0));
    }
    entries[function->count].value = 0;
    entries[function->count].kind = BUSTER_TYPED_RETURN;
    entries[function->count].class = BUSTER_TYPED_CLASS_VOID;
    entries[function->count].local = 0;
}

static bool interpreter_typed_run(const InterpreterProgram* program, SymbolId entry, const InterpreterValue* arguments, uint32_t argument_count, Arena* scratch, const InterpreterOptions* options, InterpreterResult* result)
{
    const uint64_t start = scratch->length;
    const InterpreterOptions limits = options != 0 ? *options : interpreter_default_options();
    *result = (InterpreterResult){ 0 };
    bool valid = program != 0 && program->function_count != 0 && program->functions != 0 && program->function_symbols != 0;
    valid = valid && (argument_count == 0 || arguments != 0) && (program->binding_count == 0 || program->bindings != 0) && (program->native_count == 0 || program->natives != 0);
    valid = valid && limits.max_frames != 0 && limits.max_frames < BUSTER_INTERPRETER_HEAP_OWNER && limits.max_values != 0 && limits.max_locals != 0 && limits.max_memories != 0;
    valid = valid && interpreter_mappings_valid(program->function_symbols, program->function_count, sizeof(SymbolId), program->bindings, program->binding_count, program->natives, program->native_count);
    for (uint32_t f = 0; valid && f < program->function_count; f += 1)
    {
        valid = interpreter_typed_function_valid(&program->functions[f]);
    }
    uint32_t initial = valid ? interpreter_typed_find_function(program, entry) : UINT32_MAX;
    result->status = valid ? initial != UINT32_MAX ? INTERPRETER_OK : INTERPRETER_SYMBOL : INTERPRETER_INVALID;
    InterpreterTypedFrame* frames = 0;
    InterpreterValue* stack = 0;
    uint8_t* classes = 0;
    InterpreterValue* locals = 0;
    uint8_t* defined = 0;
    InterpreterTypedSymbol* symbols = 0;
    InterpreterTypedEntry* decoded = 0;
    uint64_t* firsts = 0;
    InterpreterRuntime runtime = {
        .memory_capacity = limits.max_memories,
        .check_memory = limits.check_memory,
        .check_undefined = limits.check_undefined,
    };
    uint32_t depth = 0;
    uint32_t top = 0;
    uint32_t local_top = 0;
    if (result->status == INTERPRETER_OK)
    {
        frames = BUSTER_ARENA_PUSH_ARRAY(scratch, InterpreterTypedFrame, limits.max_frames);
        stack = BUSTER_ARENA_PUSH_ARRAY(scratch, InterpreterValue, limits.max_values);
        classes = BUSTER_ARENA_PUSH_ARRAY(scratch, uint8_t, limits.max_values);
        locals = arena_push(scratch, (uint64_t)limits.max_locals * sizeof(InterpreterValue), sizeof(InterpreterValue));
        // No byte-definedness observer runs in an unchecked execution. Keep every local's storage and registration,
        // but omit its map, as dynamic stack and heap storage already do (#2758).
        defined = limits.check_undefined ? BUSTER_ARENA_PUSH_ARRAY(scratch, uint8_t, (uint64_t)limits.max_locals * sizeof(InterpreterValue)) : 0;
        runtime.memories = BUSTER_ARENA_PUSH_ARRAY(scratch, InterpreterMemory, limits.max_memories);
        symbols = BUSTER_ARENA_PUSH_ARRAY(scratch, InterpreterTypedSymbol, UINT64_C(1) << BUSTER_INTERPRETER_TYPED_SYMBOLS_LOG2);
        // Every function's entries as its steps read them (interpreter_typed_decode), each function's past its last.
        uint64_t entry_total = 0;
        for (uint32_t f = 0; f < program->function_count; f += 1)
        {
            entry_total += (uint64_t)program->functions[f].count + 1;
        }
        decoded = BUSTER_ARENA_PUSH_ARRAY(scratch, InterpreterTypedEntry, entry_total);
        firsts = BUSTER_ARENA_PUSH_ARRAY(scratch, uint64_t, program->function_count);
        if (frames == 0 || stack == 0 || classes == 0 || locals == 0 || (limits.check_undefined && defined == 0) || runtime.memories == 0 || symbols == 0 || decoded == 0 || firsts == 0)
        {
            result->status = INTERPRETER_RESOURCE;
        }
        else
        {
            memset(symbols, 0, sizeof(InterpreterTypedSymbol) << BUSTER_INTERPRETER_TYPED_SYMBOLS_LOG2);
            uint64_t first = 0;
            for (uint32_t f = 0; f < program->function_count; f += 1)
            {
                firsts[f] = first;
                interpreter_typed_decode(&program->functions[f], decoded + first);
                first += (uint64_t)program->functions[f].count + 1;
            }
        }
    }
    for (uint32_t b = 0; result->status == INTERPRETER_OK && b < program->binding_count; b += 1)
    {
        const InterpreterBinding* binding = &program->bindings[b];
        if (!interpreter_memory_add(&runtime, binding->bytes, binding->size, 0, binding->writable, 0))
        {
            result->status = INTERPRETER_RESOURCE;
        }
    }
    if (result->status == INTERPRETER_OK)
    {
        const Tier0Function* function = &program->functions[initial];
        const uint64_t mark = scratch->length;
        result->status = function->local_count <= limits.max_locals ? interpreter_typed_enter(function, locals, defined, 0, arguments, argument_count, 0, &runtime, 1, scratch) : INTERPRETER_RESOURCE;
        frames[0] = (InterpreterTypedFrame){
            .function = initial,
            .arena_mark = mark,
        };
        depth = 1;
        local_top = function->local_count;
    }
    // A bit row's operation (#1374, #1385), whose address its readers take: declared for the whole run, as a record
    // declared at each step is poisoned and cleared at each step in a sanitizer's build (#2758).
    IrSimdTypedOperation bits = { 0 };
    // The run's status, steps, place and stack top in locals whose addresses no function takes, so that the step loop
    // keeps them in registers rather than in memory, where a sanitizer's build instruments each access (#2758). The
    // helpers that write a status or the top through a pointer get locals of the run's own instead: operation_status
    // and mask_top.
    InterpreterStatus status = result->status;
    uint64_t steps = 0;
    uint32_t current_function = result->function;
    uint32_t current_entry = result->entry;
    InterpreterStatus operation_status = INTERPRETER_OK;
    uint32_t mask_top = 0;
    // A call's incoming arguments for its callee's frame (interpreter_typed_enter), whose address it takes: declared for
    // the whole run, as `bits` is.
    InterpreterTypedIncoming incoming = { 0 };
    // The current frame and what its steps read of it (its next entry, its function and its columns), in locals kept
    // between steps and loaded again only when the frame changes, at a call or a return (frame_depth, the depth they
    // were loaded at), rather than loaded from memory at every step, where a sanitizer's build instruments each load
    // (#2758). A call stores its frame's next entry back before its callee's frame; a jump sets the local.
    uint32_t frame_depth = 0;
    InterpreterTypedFrame* frame = 0;
    const Tier0Function* function = 0;
    uint32_t next = 0;
    uint32_t stack_base = 0;
    uint32_t entry_count = 0;
    uint32_t local_base = 0;
    const InterpreterTypedEntry* entries = 0;
    while (depth != 0 && status == INTERPRETER_OK)
    {
        if (frame_depth != depth)
        {
            frame_depth = depth;
            frame = &frames[depth - 1];
            function = &program->functions[frame->function];
            current_function = frame->function;
            next = frame->entry;
            stack_base = frame->stack_base;
            local_base = frame->local_base;
            entry_count = function->count;
            entries = decoded + firsts[frame->function];
        }
        current_entry = next;
        if (steps >= limits.max_steps)
        {
            status = INTERPRETER_STEP_LIMIT;
            break;
        }
        steps += 1;
        const bool end = next == entry_count;
        if (next > entry_count)
        {
            status = INTERPRETER_INVALID;
            break;
        }
        // The entry as interpreter_typed_decode made it, the end's a RETURN of VOID; a volatile access's mark (#3310,
        // #3329) is the IR's, which the decoded value hasn't: the interpreter makes every access anyway.
        const uint32_t i = next;
        const InterpreterTypedEntry* stepped = &entries[i];
        const uint32_t kind = stepped->kind;
        const uint32_t class = stepped->class;
        const uint64_t value = stepped->value;
        // The kind's and the class's traits, loaded first: a load at an address made of each is where MemorySanitizer
        // checks its shadow, before the step's many compares of it, whose shadow arithmetic its optimizations then drop
        // as they know the shadow clean (#2758).
        const uint32_t traits = interpreter_typed_kinds[kind];
        const uint32_t class_traits = interpreter_typed_class_traits[class];
        next += !end;
        // Validate the dispatch domain before classifying effects. Machine rows, frame addresses and tail-call
        // intrinsics have no model here, but a bit builtin's row (#1374, ir_simd_typed_bits) and a signed overflow builtin's
        // (#1385, ir_simd_typed_overflow), its intrinsic's value. Indirect jumps use this function's label tokens, without
        // executing code bytes.
        // The record is cleared and read only at an X86 row's steps.
        bool bit_row = false;
        if (kind == BUSTER_TYPED_X86 && value < function->operation_count && function->operations[value].result_class == class)
        {
            bits = (IrSimdTypedOperation){ 0 };
            bit_row = ir_simd_typed_bits(function->operations + value, UINT64_MAX, &bits) == IR_SIMD_TYPED_OK ||
                      ir_simd_typed_overflow(function->operations + value, &bits) == IR_SIMD_TYPED_OK;
        }
        // The entry's kind's traits (interpreter_typed_kinds); a kind past them is NONE's, refused as the ones they refuse
        // are, and so is a class the interpreter doesn't run (interpreter_typed_class_traits).
        if ((traits & BUSTER_INTERPRETER_TYPED_REFUSED) != 0 || (kind == BUSTER_TYPED_X86 && !bit_row) || (class_traits & BUSTER_INTERPRETER_TYPED_CLASS_RUN) == 0)
        {
            status = INTERPRETER_INVALID;
            break;
        }
        // The values the entry takes from the stack and pushes, by its kind, but a call's and a bit row's, and a void
        // return's none.
        uint32_t needed = traits & BUSTER_INTERPRETER_TYPED_NEEDED;
        uint32_t pushed = (traits & BUSTER_INTERPRETER_TYPED_PUSHED) != 0;
        if (kind == BUSTER_TYPED_CALL)
        {
            if (value >= function->call_count || tier0_call_swift_error(function, (uint32_t)value))
            {
                status = INTERPRETER_INVALID;
                break;
            }
            needed = function->call_argument_counts[value] + (function->call_targets[value] == 0);
            pushed = class != BUSTER_TYPED_CLASS_VOID && needed == 0;
        }
        else if (kind == BUSTER_TYPED_X86)
        {
            needed = bits.operand_count;
        }
        else if (kind == BUSTER_TYPED_RETURN && class == BUSTER_TYPED_CLASS_VOID)
        {
            needed = 0;
        }
        if (top < stack_base || needed > top - stack_base || pushed > limits.max_values - top)
        {
            status = needed > top - stack_base ? INTERPRETER_INVALID : INTERPRETER_VALUE_LIMIT;
            break;
        }
        if (class == BUSTER_TYPED_CLASS_VOID && (traits & BUSTER_INTERPRETER_TYPED_VOID) == 0)
        {
            status = INTERPRETER_INVALID;
            break;
        }
        // A mask's own entries (#179), apart from the shapes below; DUP, DISCARD and JUMP_VALUE of a mask are every class's.
        const bool mask = class == BUSTER_TYPED_CLASS_MASK ? kind != BUSTER_TYPED_DUP && kind != BUSTER_TYPED_DISCARD && kind != BUSTER_TYPED_JUMP_VALUE
                                                           : kind == BUSTER_TYPED_CONVERT && classes[top - 1] == BUSTER_TYPED_CLASS_MASK;
        if (mask)
        {
            mask_top = top;
            status = interpreter_typed_mask(kind, class, value, stack, classes, &mask_top, &runtime);
            top = mask_top;
            continue;
        }
        // The entry's operands' and its own classes and value, by its kind: one dispatch rather than a chain of compares of
        // the kind, each of which a sanitizer's build checks again (#2758).
        bool shape = true;
        switch (kind)
        {
        case BUSTER_TYPED_FENCE:
            shape = class == BUSTER_TYPED_CLASS_VOID && tier0_fence_valid(value);
            break;
        case BUSTER_TYPED_ALLOCA:
        case BUSTER_TYPED_STACK_SAVE:
        case BUSTER_TYPED_STACK_RESTORE:
            shape = class == BUSTER_TYPED_CLASS_U64 && value == 0 && (kind == BUSTER_TYPED_STACK_SAVE || classes[top - 1] == BUSTER_TYPED_CLASS_U64);
            break;
        case BUSTER_TYPED_DUP:
        case BUSTER_TYPED_NEG:
        case BUSTER_TYPED_STORE_LOCAL:
        case BUSTER_TYPED_SET_LOCAL:
        case BUSTER_TYPED_STORE_GLOBAL:
        case BUSTER_TYPED_SET_GLOBAL:
        case BUSTER_TYPED_DISCARD:
            shape = classes[top - 1] == class;
            break;
        case BUSTER_TYPED_NOT:
            shape = classes[top - 1] == class && (class_traits & BUSTER_INTERPRETER_TYPED_CLASS_INTEGER) != 0;
            break;
        case BUSTER_TYPED_RETURN:
            shape = (class == BUSTER_TYPED_CLASS_VOID || classes[top - 1] == class) && top - stack_base == (class != BUSTER_TYPED_CLASS_VOID);
            break;
        case BUSTER_TYPED_LOAD:
            shape = classes[top - 1] == BUSTER_TYPED_CLASS_U64;
            break;
        case BUSTER_TYPED_X86:
            shape = classes[top - 1] == bits.operand_classes[bits.operand_count - 1] && classes[top - bits.operand_count] == bits.operand_classes[0];
            break;
        case BUSTER_TYPED_STORE:
        case BUSTER_TYPED_SET:
            shape = classes[top - 2] == BUSTER_TYPED_CLASS_U64 && classes[top - 1] == class;
            break;
        case BUSTER_TYPED_ATOMIC_RMW:
            // An integer class's exchange or addition of a C order (#1059, tier0_atomic_rmw_valid), its address and an
            // operand of its class.
            shape = tier0_atomic_rmw_valid(class, value) && classes[top - 2] == BUSTER_TYPED_CLASS_U64 && classes[top - 1] == class;
            break;
        case BUSTER_TYPED_ATOMIC_CAS:
            // An integer class's compare-exchange of a C order (#1059, tier0_atomic_cas_valid), its expected and desired
            // values of its class, its address in a local of U64.
            shape = tier0_atomic_cas_valid(function, class, value) && classes[top - 2] == class && classes[top - 1] == class;
            break;
        case BUSTER_TYPED_COPY:
            shape = class == BUSTER_TYPED_CLASS_VOID && classes[top - 2] == BUSTER_TYPED_CLASS_U64 && classes[top - 1] == BUSTER_TYPED_CLASS_U64 && value != 0 && value <= BUSTER_TIER0_MAX_COPY_VALUE;
            break;
        case BUSTER_TYPED_PTR_ADD:
            shape = class == BUSTER_TYPED_CLASS_U64 && classes[top - 2] == BUSTER_TYPED_CLASS_U64 && (classes[top - 1] == BUSTER_TYPED_CLASS_I64 || classes[top - 1] == BUSTER_TYPED_CLASS_U64) && value != 0;
            break;
        case BUSTER_TYPED_EQ:
        case BUSTER_TYPED_NE:
        case BUSTER_TYPED_LT:
        case BUSTER_TYPED_LE:
        case BUSTER_TYPED_GT:
        case BUSTER_TYPED_GE:
            shape = class == BUSTER_TYPED_CLASS_I32 && classes[top - 2] == classes[top - 1];
            break;
        case BUSTER_TYPED_ADD:
        case BUSTER_TYPED_SUB:
        case BUSTER_TYPED_MUL:
        case BUSTER_TYPED_DIV:
        case BUSTER_TYPED_MOD:
        case BUSTER_TYPED_AND:
        case BUSTER_TYPED_OR:
        case BUSTER_TYPED_XOR:
            shape = classes[top - 2] == class && classes[top - 1] == class;
            break;
        case BUSTER_TYPED_SHL:
        case BUSTER_TYPED_SHR:
            shape = classes[top - 2] == class && (tier0_class_integer(classes[top - 1]) || tier0_class_int128(classes[top - 1]));
            break;
        case BUSTER_TYPED_BRANCH_FALSE:
        case BUSTER_TYPED_BRANCH_TRUE:
            shape = (class_traits & BUSTER_INTERPRETER_TYPED_CLASS_INTEGER) != 0 && classes[top - 1] == class && value <= entry_count;
            break;
        case BUSTER_TYPED_JUMP:
            shape = value <= entry_count;
            break;
        case BUSTER_TYPED_JUMP_VALUE:
            shape = classes[top - 1] == class && value <= entry_count;
            break;
        case BUSTER_TYPED_JUMP_INDIRECT:
            shape = class == BUSTER_TYPED_CLASS_U64 && classes[top - 1] == class && top - stack_base == 1;
            break;
        case BUSTER_TYPED_LOCAL_ADDRESS:
        case BUSTER_TYPED_GLOBAL_ADDRESS:
            shape = class == BUSTER_TYPED_CLASS_U64;
            break;
        default:
            break;
        }
        if (!shape)
        {
            status = INTERPRETER_INVALID;
            break;
        }
        uint64_t address = 0;
        bool read = false;
        bool write = false;
        // A scalar local's own cell, which its frame registered for the frame's whole life at the cell's address, writable
        // and as wide as its class (interpreter_typed_enter), at least the access's (the class is the local's): the
        // memory interpreter_memory_access would find, which overlaps no other. Without byte maps to read or mark, it
        // would find the access allowed, so the unchecked step doesn't search for it (#2758).
        bool cell = false;
        if (kind == BUSTER_TYPED_LOCAL || kind == BUSTER_TYPED_LOCAL_ADDRESS || kind == BUSTER_TYPED_STORE_LOCAL || kind == BUSTER_TYPED_SET_LOCAL)
        {
            // The local's facts as the entry's decoding found them in the function's columns (interpreter_typed_decode).
            const uint32_t local = stepped->local;
            if ((local & BUSTER_INTERPRETER_TYPED_LOCAL_VALID) == 0)
            {
                status = INTERPRETER_INVALID;
                break;
            }
            const bool indirect = (local & BUSTER_INTERPRETER_TYPED_LOCAL_INDIRECT) != 0;
            address = indirect ? locals[local_base + value].low : (uint64_t)(uintptr_t)&locals[local_base + value];
            cell = !indirect && !runtime.check_undefined;
            read = kind == BUSTER_TYPED_LOCAL;
            write = kind == BUSTER_TYPED_STORE_LOCAL || kind == BUSTER_TYPED_SET_LOCAL;
        }
        else if (kind == BUSTER_TYPED_GLOBAL_ADDRESS)
        {
            // The symbol's address as the run's symbols keep it (interpreter_typed_symbol).
            const uint64_t symbol = value + (program->symbol_offsets != 0 ? program->symbol_offsets[frame->function] : 0);
            const InterpreterTypedSymbol* named = symbol >= value && symbol < UINT32_MAX ? interpreter_typed_symbol(program, symbols, (SymbolId)symbol) : 0;
            if (named == 0 || !named->found)
            {
                status = INTERPRETER_SYMBOL;
                break;
            }
            address = named->address;
        }
        else if (kind == BUSTER_TYPED_GLOBAL || kind == BUSTER_TYPED_STORE_GLOBAL || kind == BUSTER_TYPED_SET_GLOBAL)
        {
            const uint64_t symbol = value + (program->symbol_offsets != 0 ? program->symbol_offsets[frame->function] : 0);
            const InterpreterBinding* binding = symbol >= value && symbol < UINT32_MAX ? interpreter_typed_symbol(program, symbols, (SymbolId)symbol)->binding : 0;
            if (binding == 0)
            {
                status = INTERPRETER_SYMBOL;
                break;
            }
            address = (uint64_t)(uintptr_t)binding->bytes;
            read = kind == BUSTER_TYPED_GLOBAL;
            write = kind == BUSTER_TYPED_STORE_GLOBAL || kind == BUSTER_TYPED_SET_GLOBAL;
        }
        else if (kind == BUSTER_TYPED_LOAD || kind == BUSTER_TYPED_STORE || kind == BUSTER_TYPED_SET)
        {
            address = stack[top - needed].low;
            read = kind == BUSTER_TYPED_LOAD;
            write = !read;
        }
        else if (kind == BUSTER_TYPED_ATOMIC_RMW)
        {
            // With memory checks, its address refused where its natural alignment, which the producer proved (#1059),
            // isn't, whatever its bytes hold; then its object checked as a load's, which reports reading undefined
            // bytes, before a store's marks them written.
            address = stack[top - 2].low;
            const uint64_t bytes = tier0_class_bytes(class);
            status = runtime.check_memory && (address & (bytes - 1)) != 0 ? INTERPRETER_MEMORY : interpreter_memory_access(&runtime, address, bytes, false);
            if (status == INTERPRETER_OK)
            {
                status = interpreter_memory_access(&runtime, address, bytes, true);
            }
            if (status != INTERPRETER_OK)
            {
                break;
            }
        }
        else if (kind == BUSTER_TYPED_ATOMIC_CAS)
        {
            // Its address read from its local as a LOCAL reads one, then its object checked as an ATOMIC_RMW's (#1059).
            const uint64_t local = interpreter_typed_local_address(function, locals, frame->local_base, (uint32_t)(value >> BUSTER_TYPED_CAS_LOCAL_SHIFT));
            const uint64_t bytes = tier0_class_bytes(class);
            status = interpreter_memory_access(&runtime, local, 8, false);
            if (status == INTERPRETER_OK)
            {
                memcpy(&address, (const void*)(uintptr_t)local, 8);
                status = runtime.check_memory && (address & (bytes - 1)) != 0 ? INTERPRETER_MEMORY : interpreter_memory_access(&runtime, address, bytes, false);
            }
            if (status == INTERPRETER_OK)
            {
                status = interpreter_memory_access(&runtime, address, bytes, true);
            }
            if (status != INTERPRETER_OK)
            {
                break;
            }
        }
        if (read || write)
        {
            status = cell ? INTERPRETER_OK : interpreter_memory_access(&runtime, address, interpreter_typed_bytes(class), write);
            if (status != INTERPRETER_OK)
            {
                break;
            }
        }
        const uint32_t operand = needed != 0 ? classes[top - 1] : BUSTER_TYPED_CLASS_VOID;
        switch (kind)
        {
        case BUSTER_TYPED_CONST:
        case BUSTER_TYPED_LOCAL:
        case BUSTER_TYPED_GLOBAL:
        case BUSTER_TYPED_LOCAL_ADDRESS:
        case BUSTER_TYPED_GLOBAL_ADDRESS:
        {
            InterpreterValue loaded = { .low = kind == BUSTER_TYPED_CONST ? value : address };
            if (kind == BUSTER_TYPED_CONST && class == BUSTER_TYPED_CLASS_F80)
            {
                if (function->x87_constants == 0 || value >= function->x87_constant_count)
                {
                    status = INTERPRETER_INVALID;
                    break;
                }
                loaded.low = function->x87_constants[value * 2];
                loaded.high = function->x87_constants[value * 2 + 1];
            }
            else if (kind == BUSTER_TYPED_CONST && class == BUSTER_TYPED_CLASS_I128)
            {
                loaded.high = (int64_t)value < 0 ? UINT64_MAX : 0;
            }
            if (read)
            {
                loaded = interpreter_load_value(address, interpreter_typed_bytes(class), false);
            }
            stack[top] = interpreter_typed_value(class, loaded);
            classes[top++] = (uint8_t)class;
            break;
        }
        case BUSTER_TYPED_DUP:
            // A value's two words, each by itself: a 16-byte copy from memory to memory is a call into a sanitizer's runtime
            // (#2758).
            stack[top].low = stack[top - 1].low;
            stack[top].high = stack[top - 1].high;
            classes[top] = classes[top - 1];
            top += 1;
            break;
        case BUSTER_TYPED_NEG:
            if (class == BUSTER_TYPED_CLASS_F80)
            {
                stack[top - 1].high ^= 0x8000;
            }
            else if (tier0_class_int128(class))
            {
                stack[top - 1] = interpreter_value_from_integer(0 - interpreter_value_integer(stack[top - 1]), IR_I128);
            }
            else
            {
                stack[top - 1].low = tier0_class_floating(class) ? stack[top - 1].low ^ (class == BUSTER_TYPED_CLASS_F32 ? 0x80000000ull : 0x8000000000000000ull) : interpreter_typed_normalize(class, 0 - stack[top - 1].low);
            }
            break;
        case BUSTER_TYPED_NOT:
            stack[top - 1] = tier0_class_int128(class) ? interpreter_value_from_integer(~interpreter_value_integer(stack[top - 1]), IR_I128) :
                            (InterpreterValue){ .low = interpreter_typed_normalize(class, ~stack[top - 1].low) };
            break;
        case BUSTER_TYPED_X86:
            if (bits.operand_count == 2)
            {
                const uint32_t width = 8 * tier0_class_bytes(operand);
                stack[top - 2] = (InterpreterValue){ .low = interpreter_typed_normalize(class, ir_intrinsic_overflow(bits.intrinsic - 1u, width, stack[top - 2].low, stack[top - 1].low)) };
                classes[top - 2] = (uint8_t)class;
                top -= 1;
            }
            else
            {
                stack[top - 1] = (InterpreterValue){ .low = interpreter_typed_normalize(class, ir_intrinsic_bits(bits.intrinsic - 1u, 8 * tier0_class_bytes(operand), stack[top - 1].low)) };
                classes[top - 1] = (uint8_t)class;
            }
            break;
        case BUSTER_TYPED_CONVERT:
            operation_status = INTERPRETER_OK;
            stack[top - 1] = interpreter_typed_convert_value(class, operand, stack[top - 1], &operation_status);
            status = operation_status;
            classes[top - 1] = (uint8_t)class;
            break;
        case BUSTER_TYPED_LOAD:
            stack[top - 1] = interpreter_typed_value(class, interpreter_load_value(address, interpreter_typed_bytes(class), false));
            classes[top - 1] = (uint8_t)class;
            break;
        case BUSTER_TYPED_PTR_ADD:
            stack[top - 2].low += stack[top - 1].low * value;
            top -= 1;
            break;
        case BUSTER_TYPED_EQ:
        case BUSTER_TYPED_NE:
        case BUSTER_TYPED_LT:
        case BUSTER_TYPED_LE:
        case BUSTER_TYPED_GT:
        case BUSTER_TYPED_GE:
            stack[top - 2] = (InterpreterValue){ .low = interpreter_typed_compare_value(kind, operand, stack[top - 2], stack[top - 1]) };
            classes[top - 2] = BUSTER_TYPED_CLASS_I32;
            top -= 1;
            break;
        case BUSTER_TYPED_STORE:
        case BUSTER_TYPED_SET:
            interpreter_store_value(address, stack[top - 1], interpreter_typed_bytes(class), false);
            stack[top - 2].low = stack[top - 1].low;
            stack[top - 2].high = stack[top - 1].high;
            classes[top - 2] = (uint8_t)class;
            top -= kind == BUSTER_TYPED_STORE ? 1 : 2;
            break;
        case BUSTER_TYPED_STORE_LOCAL:
        case BUSTER_TYPED_SET_LOCAL:
        case BUSTER_TYPED_STORE_GLOBAL:
        case BUSTER_TYPED_SET_GLOBAL:
            interpreter_store_value(address, stack[top - 1], interpreter_typed_bytes(class), false);
            top -= kind == BUSTER_TYPED_SET_LOCAL || kind == BUSTER_TYPED_SET_GLOBAL;
            break;
        case BUSTER_TYPED_CALL:
        {
            // The caller resumes at its next entry when its callee returns: stored back before any frame of the callee's.
            frame->entry = next;
            // A static chain's (#148, tier0_call_chain) argument 0 isn't a parameter: it leaves the stack, the arguments
            // above it moved down over it, the callee's count and first are the others', and a native one gets the chain
            // in r10.
            const uint32_t chain = tier0_call_chain(function, value);
            const uint32_t below = top - function->call_argument_counts[value];
            const uint64_t chain_value = chain != 0 ? stack[below].low : 0;
            if (chain != 0)
            {
                status = classes[below] == BUSTER_TYPED_CLASS_U64 ? status : INTERPRETER_INVALID;
                memmove(stack + below, stack + below + 1, (uint64_t)(top - below - 1) * sizeof(*stack));
                memmove(classes + below, classes + below + 1, (uint64_t)(top - below - 1) * sizeof(*classes));
                top -= 1;
            }
            const uint32_t count = function->call_argument_counts[value] - chain;
            const uint32_t first = function->call_first[value] + chain;
            const bool indirect = function->call_targets[value] == 0;
            const uint64_t wide_symbol = (uint64_t)function->call_targets[value] + (!indirect && program->symbol_offsets != 0 ? program->symbol_offsets[frame->function] : 0);
            const SymbolId symbol = wide_symbol < UINT32_MAX ? (SymbolId)wide_symbol : UINT32_MAX;
            const uint32_t argument_base = top - count;
            const uint32_t call_base = argument_base - indirect;
            const uint64_t address = indirect ? stack[call_base].low : 0;
            const uint32_t object = function->call_result_objects != 0 ? function->call_result_objects[value] : 0;
            // A result the call passes the function's own hidden pointer on for (#2684): parameter 0's value, a U64's
            // cell, and the function's own result's bytes (validated: Tier0Function.hidden_size).
            const bool forwarded = object == BUSTER_TIER0_RESULT_HIDDEN;
            const uint64_t destination = forwarded ? locals[frame->local_base].low : object != 0 ? interpreter_typed_local_address(function, locals, frame->local_base, object - 1) : 0;
            const uint32_t result_size = forwarded ? function->hidden_size : object != 0 ? function->local_sizes[object - 1] : 0;
            if (object != 0 && class != BUSTER_TYPED_CLASS_VOID)
            {
                status = INTERPRETER_INVALID;
            }
            // A direct call's target as the run's symbols keep it (interpreter_typed_symbol); an indirect one's by its address.
            const InterpreterTypedSymbol* named = indirect ? 0 : interpreter_typed_symbol(program, symbols, symbol);
            uint32_t callee = named != 0 ? named->function : UINT32_MAX;
            if (indirect)
            {
                if (classes[call_base] != BUSTER_TYPED_CLASS_U64)
                {
                    status = INTERPRETER_INVALID;
                }
                // Only opaque tokens made by GLOBAL_ADDRESS or explicitly registered native addresses name code.
                // The callee sits below the arguments and is consumed even by a void or zero-argument call.
                for (uint32_t f = 0; f < program->function_count; f += 1)
                {
                    if (address == interpreter_typed_function_address(program, f))
                    {
                        callee = f;
                        break;
                    }
                }
            }
            for (uint32_t a = 0; a < count; a += 1)
            {
                if (classes[top - count + a] != function->argument_classes[first + a])
                {
                    status = INTERPRETER_INVALID;
                }
            }
            if (status != INTERPRETER_OK)
            {
                break;
            }
            if (callee != UINT32_MAX)
            {
                const Tier0Function* target = &program->functions[callee];
                const uint32_t hidden = target->result.kind == BUSTER_ABI_RESULT_MEMORY;
                const uint32_t named = target->parameter_count >= hidden ? target->parameter_count - hidden : UINT32_MAX;
                const bool variadic = function->call_variadic[value] != 0;
                bool compatible = named <= count && (variadic || named == count) && (target->incoming_variadic == 0 || variadic) &&
                                  (target->incoming_variadic == 0 || (function->calls != 0 && function->argument_locations != 0)) &&
                                  (hidden == 0 || destination != 0) && (target->result_size == 0 || class == BUSTER_TYPED_CLASS_VOID);
                compatible = compatible && (object == 0 || (hidden != 0 || target->result_size != 0));
                if (compatible && (hidden != 0 || target->result_size != 0))
                {
                    compatible = function->calls != 0 && function->calls[value].result.kind == target->result.kind &&
                                 (hidden == 0 || class == BUSTER_TYPED_CLASS_VOID);
                }
                for (uint32_t a = 0; compatible && a < named; a += 1)
                {
                    const uint32_t size = function->argument_sizes != 0 ? function->argument_sizes[first + a] : 0;
                    const uint32_t parameter = hidden + a;
                    const bool aggregate = tier0_is_object(target, parameter);
                    const bool ignored = aggregate && target->parameters[parameter].kind == BUSTER_ABI_LOCATION_IGNORE;
                    compatible = aggregate ? ignored || size == target->local_sizes[parameter] : size == 0 && function->argument_classes[first + a] == target->local_classes[parameter];
                }
                for (uint32_t a = named; compatible && a < count; a += 1)
                {
                    const uint32_t argument_class = function->argument_classes[first + a];
                    compatible = argument_class != BUSTER_TYPED_CLASS_F32 && !(argument_class >= BUSTER_TYPED_CLASS_I8 && argument_class <= BUSTER_TYPED_CLASS_U16);
                }
                if (!compatible)
                {
                    status = INTERPRETER_INVALID;
                }
                else if (depth == limits.max_frames || target->local_count > limits.max_locals - local_top)
                {
                    status = depth == limits.max_frames ? INTERPRETER_FRAME_LIMIT : INTERPRETER_RESOURCE;
                }
                else
                {
                    // The callee's parameters: the named arguments where they are on the stack, or after a hidden result
                    // pointer, a copy of them behind it in storage the frame releases (no array on the host's stack,
                    // which a sanitizer's build poisons at every call, #2758).
                    const uint64_t mark = scratch->length;
                    InterpreterValue* copied = hidden != 0 ? BUSTER_ARENA_PUSH_ARRAY(scratch, InterpreterValue, (uint64_t)named + 1) : 0;
                    if (hidden != 0 && copied == 0)
                    {
                        status = INTERPRETER_RESOURCE;
                        break;
                    }
                    if (copied != 0)
                    {
                        copied[0] = (InterpreterValue){ .low = destination };
                        memcpy(copied + 1, stack + argument_base, (uint64_t)named * sizeof(InterpreterValue));
                    }
                    const InterpreterValue* parameters = copied != 0 ? copied : stack + argument_base;
                    incoming.caller = function;
                    incoming.values = stack + argument_base;
                    incoming.call = (uint32_t)value;
                    incoming.first = first;
                    incoming.count = count;
                    incoming.destination = destination;
                    status = interpreter_typed_enter(target, locals, defined, local_top, parameters, named + hidden, &incoming, &runtime, depth + 1, scratch);
                    if (status != INTERPRETER_OK)
                    {
                        break;
                    }
                    // Field by field: a compound literal's padding made the store a memset and a copy, calls into a
                    // sanitizer's runtime at every call (#2758).
                    InterpreterTypedFrame* callee_frame = &frames[depth];
                    callee_frame->function = callee;
                    callee_frame->entry = 0;
                    callee_frame->stack_base = call_base;
                    callee_frame->local_base = local_top;
                    callee_frame->return_class = (uint8_t)(target->result_size != 0 || hidden != 0 ? BUSTER_TYPED_CLASS_U64 : class == BUSTER_TYPED_CLASS_VOID ? UINT8_MAX : class);
                    callee_frame->call_class = (uint8_t)class;
                    callee_frame->return_address = destination;
                    callee_frame->return_bytes = result_size;
                    callee_frame->arena_mark = mark;
                    callee_frame->dynamic.allocation = 0;
                    callee_frame->dynamic.saved = 0;
                    callee_frame->dynamic.position = 0;
                    top = call_base;
                    local_top += target->local_count;
                    depth += 1;
                }
            }
            else
            {
                const InterpreterNativeBinding* binding = named != 0 ? named->native : 0;
                for (uint32_t n = 0; indirect && n < program->native_count; n += 1)
                {
                    if (address == (uint64_t)(uintptr_t)program->natives[n].address)
                    {
                        binding = &program->natives[n];
                        break;
                    }
                }
                uint16_t types[BUSTER_TIER0_MAX_CALL_ARGUMENTS];
                uint8_t extensions[BUSTER_TIER0_MAX_CALL_ARGUMENTS];
                for (uint32_t a = 0; a < count; a += 1)
                {
                    const uint32_t argument_class = function->argument_classes[first + a];
                    types[a] = interpreter_typed_ir_type(argument_class);
                    extensions[a] = tier0_class_signed(argument_class);
                }
                const uint32_t flags = binding != 0 ? binding->flags : 0;
                const bool pointer_result = flags == BUSTER_INTERPRETER_NATIVE_ALLOCATE || flags == BUSTER_INTERPRETER_NATIVE_CALLOC || flags == BUSTER_INTERPRETER_NATIVE_REALLOCATE || flags == BUSTER_INTERPRETER_NATIVE_COPY || flags == BUSTER_INTERPRETER_NATIVE_SET;
                if (count != 0 && (flags == BUSTER_INTERPRETER_NATIVE_FREE || flags == BUSTER_INTERPRETER_NATIVE_REALLOCATE || flags == BUSTER_INTERPRETER_NATIVE_COPY || flags == BUSTER_INTERPRETER_NATIVE_SET))
                {
                    types[0] = function->argument_classes[first] == BUSTER_TYPED_CLASS_U64 ? IR_PTR : types[0];
                }
                if (count > 1 && flags == BUSTER_INTERPRETER_NATIVE_COPY)
                {
                    types[1] = function->argument_classes[first + 1] == BUSTER_TYPED_CLASS_U64 ? IR_PTR : types[1];
                }
                const InterpreterNativeRequest request = {
                    .binding = binding,
                    .types = types,
                    .extensions = extensions,
                    .arguments = stack + argument_base,
                    .argument_count = count,
                    // This stream has already promoted every variadic argument, so their fixed/unnamed split is
                    // immaterial for the scalar machine classes it can express.
                    .named_count = count,
                    // An ignored pointer result still reaches the bookkeeping bridge, then is discarded by the stream.
                    .result_type = pointer_result && (class == BUSTER_TYPED_CLASS_U64 || class == BUSTER_TYPED_CLASS_VOID) ? IR_PTR : interpreter_typed_ir_type(class),
                    .variadic = function->call_variadic[value] != 0,
                    .runtime = &runtime,
                    .chain = chain_value,
                };
                InterpreterValue returned = { 0 };
                // The native bridge keeps its frame and call state in rbp and r12, which AVX-512 OpenCL may clobber.
                if (binding == 0 || tier0_call_avx512_ocl(function, (uint32_t)value) ||
                    !interpreter_typed_native_arguments(program, function, first, stack + argument_base, count) ||
                    !interpreter_typed_native(&request, function, (uint32_t)value, first, destination, result_size, &returned))
                {
                    status = binding == 0 ? INTERPRETER_SYMBOL : INTERPRETER_NATIVE;
                }
                else
                {
                    top = call_base;
                    if (class != BUSTER_TYPED_CLASS_VOID)
                    {
                        returned = interpreter_typed_value(class, returned);
                        stack[top] = returned;
                        classes[top++] = (uint8_t)class;
                    }
                }
            }
            break;
        }
        case BUSTER_TYPED_DISCARD:
            top -= 1;
            break;
        case BUSTER_TYPED_FENCE:
            // One thread's accesses in program order, as this interpreter runs them, are already what any fence orders
            // them into: a fence (#1059) has nothing of its own to do here. A concurrent model would need more than this.
            break;
        case BUSTER_TYPED_ATOMIC_CAS:
        {
            // An atomic compare-exchange (#1059), as one thread runs it: the object's old value, normalized as a load's,
            // replaces the expected value, and the desired value is written where the old value's bytes are the
            // expected one's (the old value written back where they aren't, as x86's cmpxchg writes it).
            const uint64_t bytes = tier0_class_bytes(class);
            const uint64_t mask = bytes < 8 ? (UINT64_C(1) << (8 * bytes)) - 1 : UINT64_MAX;
            uint64_t old = 0;
            memcpy(&old, (const void*)(uintptr_t)address, bytes);
            const uint64_t written = ((old ^ stack[top - 2].low) & mask) == 0 ? stack[top - 1].low : old;
            memcpy((void*)(uintptr_t)address, &written, bytes);
            stack[top - 2] = (InterpreterValue){
                .low = interpreter_typed_normalize(class, old),
            };
            classes[top - 2] = (uint8_t)class;
            top -= 1;
            break;
        }
        case BUSTER_TYPED_ATOMIC_RMW:
        {
            // An atomic read/modify/write (#1059), as one thread runs it: the object's old value, normalized as a load's,
            // replaces the address, and the operand (an exchange) or the sum (an addition) is written in its class's bytes.
            const uint64_t bytes = tier0_class_bytes(class);
            uint64_t old = 0;
            memcpy(&old, (const void*)(uintptr_t)address, bytes);
            const uint64_t written = (value & BUSTER_TYPED_RMW_ADD) != 0 ? old + stack[top - 1].low : stack[top - 1].low;
            memcpy((void*)(uintptr_t)address, &written, bytes);
            stack[top - 2] = (InterpreterValue){
                .low = interpreter_typed_normalize(class, old),
            };
            classes[top - 2] = (uint8_t)class;
            top -= 1;
            break;
        }
        case BUSTER_TYPED_COPY:
            status = interpreter_typed_copy(&runtime, stack[top - 2].low, stack[top - 1].low, value);
            top -= 2;
            break;
        case BUSTER_TYPED_ALLOCA:
            status = interpreter_stack_allocate(&frame->dynamic, stack[top - 1].low, depth, &runtime, scratch, &stack[top - 1].low);
            break;
        case BUSTER_TYPED_STACK_SAVE:
            status = interpreter_stack_save(&frame->dynamic, &runtime, scratch, &stack[top].low);
            stack[top].high = 0;
            classes[top++] = BUSTER_TYPED_CLASS_U64;
            break;
        case BUSTER_TYPED_STACK_RESTORE:
            status = interpreter_stack_restore(&frame->dynamic, stack[--top].low, &runtime, scratch);
            break;
        case BUSTER_TYPED_BRANCH_FALSE:
        case BUSTER_TYPED_BRANCH_TRUE:
            top -= 1;
            if ((stack[top].low != 0 || stack[top].high != 0) == (kind == BUSTER_TYPED_BRANCH_TRUE))
            {
                next = value <= function->count ? (uint32_t)value : UINT32_MAX;
            }
            break;
        case BUSTER_TYPED_JUMP:
        case BUSTER_TYPED_JUMP_VALUE:
            next = value <= function->count ? (uint32_t)value : UINT32_MAX;
            break;
        case BUSTER_TYPED_JUMP_INDIRECT:
        {
            const uint64_t target = stack[--top].low;
            uint32_t table = 0;
            for (uint32_t t = 0; t < function->table_count; t += 1)
            {
                table = function->table_jumps[t] == i ? t + 1 : table;
            }
            bool found = false;
            for (uint32_t k = 0; !found && k < function->label_count; k += 1)
            {
                if (target == (uintptr_t)&function->label_entries[k] && (function->table_count == 0 || function->label_tables[k] == table))
                {
                    next = function->label_entries[k];
                    found = true;
                }
            }
            status = found ? INTERPRETER_OK : INTERPRETER_INVALID;
            break;
        }
        case BUSTER_TYPED_RETURN:
        {
            const InterpreterValue returned = class != BUSTER_TYPED_CLASS_VOID ? stack[top - 1] : (InterpreterValue){ 0 };
            if (depth > 1 && frame->return_class != UINT8_MAX && class != frame->return_class)
            {
                status = INTERPRETER_INVALID;
                break;
            }
            if (depth > 1 && function->result_size != 0 && frame->return_bytes != 0)
            {
                const uint32_t bytes = frame->return_bytes < function->result_size ? frame->return_bytes : function->result_size;
                status = interpreter_representation_copy(&runtime, frame->return_address, returned.low, bytes, false);
                if (status != INTERPRETER_OK)
                {
                    break;
                }
            }
            const uint32_t call_class = frame->call_class;
            interpreter_memory_remove_owner(&runtime, depth);
            arena_pop_to(scratch, frame->arena_mark);
            local_top = frame->local_base;
            top = frame->stack_base;
            depth -= 1;
            if (depth != 0 && call_class != BUSTER_TYPED_CLASS_VOID)
            {
                if (top == limits.max_values)
                {
                    status = INTERPRETER_VALUE_LIMIT;
                }
                else
                {
                    stack[top] = returned;
                    classes[top++] = (uint8_t)call_class;
                }
            }
            result->value = returned;
            break;
        }
        case BUSTER_TYPED_ADD:
        case BUSTER_TYPED_SUB:
        case BUSTER_TYPED_MUL:
        case BUSTER_TYPED_DIV:
        case BUSTER_TYPED_MOD:
        case BUSTER_TYPED_AND:
        case BUSTER_TYPED_OR:
        case BUSTER_TYPED_XOR:
        case BUSTER_TYPED_SHL:
        case BUSTER_TYPED_SHR:
            operation_status = INTERPRETER_OK;
            stack[top - 2] = interpreter_typed_binary_value(kind, class, stack[top - 2], stack[top - 1], &operation_status);
            status = operation_status;
            classes[top - 2] = (uint8_t)class;
            top -= 1;
            break;
        default:
            status = INTERPRETER_INVALID;
            break;
        }
    }
    result->status = status;
    result->steps = steps;
    result->function = current_function;
    result->entry = current_entry;
    interpreter_native_release(&runtime);
    arena_pop_to(scratch, start);
    const bool ok = result->status == INTERPRETER_OK;
    return ok;
}

#endif
