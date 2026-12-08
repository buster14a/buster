// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// test-tier0's validation checks (#569): the stream's validation's vector path (tier0_validate_accepts) against its twin,
// the scalar validator (tier0_validate_scalar). The vector path may leave a stream to the scalar validator, but it must
// never take one the scalar validator refuses, so that tier0_validate's verdict and rule are the scalar's; and it must
// take the streams it is built for, so that a rule it holds too strictly doesn't hide behind the scalar validator:
//   - entries: every kind (NONE, X86 and one past the kinds among them) of every class (the vector's and one past the
//     classes among them), after no operand, one or two of every class, with values at its kind's bounds and past them,
//     then its result and its operands discarded, in a function with locals of each kind (values, objects of 16, 4 and 1
//     bytes, address-taken ones and an address-only one), direct and indirect calls with arguments, a result object and a
//     long double result, a long double constant, the access column and a label JUMP_INDIRECT may go to, with and without
//     long double's and the 128-bit integers' values: the two verdicts the same on every one, but where the vector path
//     leaves to the scalar validator an arrival it doesn't decide (a backward one with values on the stack) or a fence
//     (#1059), a kind past the vectors' that it leaves whole, as it leaves a tail call;
//   - programs: tier0_test_build's checks that the vector path takes every function of every generated program
//     (tier0_test_scan_program) and that the twins agree on each of them changed in one place (a kind, a class or a
//     value replaced, two entries swapped, one removed or repeated);
//   - arrivals: joins of ?: and of && and || at depths, joins whose values differ in class, a value from below the arms,
//     loops, a backward arrival with values, values at the end and an aggregate result reached there;
//   - blocks: values carried across 64-entry blocks at every depth to 40, calls whose operands span blocks, and the
//     limits the vector path leaves to the scalar validator: a block whose pops come to more than its limit, a read more
//     than 63 places below a block's start, a depth past its limit, and more than 128 locals and calls (its gathers);
//   - page edges: the columns of each of those streams ending at a PROT_NONE page, so that a read past one faults.
// tier0_test.c includes this file before its command, whose tally it uses.

// The fixture function's locals: an I32, an address-taken U64, an F64, objects of 16, 4 and 1 bytes, a va_list (an
// address-only U64) and an F32.
#define BUSTER_TIER0_TEST_SCAN_LOCALS 8
static const uint8_t tier0_test_scan_local_classes[BUSTER_TIER0_TEST_SCAN_LOCALS] = {
    BUSTER_TYPED_CLASS_I32, BUSTER_TYPED_CLASS_U64,  BUSTER_TYPED_CLASS_F64, BUSTER_TYPED_CLASS_VOID,
    BUSTER_TYPED_CLASS_VOID, BUSTER_TYPED_CLASS_VOID, BUSTER_TYPED_CLASS_U64, BUSTER_TYPED_CLASS_F32,
};
static const uint8_t tier0_test_scan_local_flags[BUSTER_TIER0_TEST_SCAN_LOCALS] = {
    0,
    BUSTER_TYPED_LOCAL_ADDRESS_TAKEN,
    0,
    BUSTER_TYPED_LOCAL_ADDRESS_TAKEN,
    BUSTER_TYPED_LOCAL_ADDRESS_TAKEN,
    BUSTER_TYPED_LOCAL_ADDRESS_TAKEN,
    BUSTER_TYPED_LOCAL_ADDRESS_TAKEN | BUSTER_TYPED_LOCAL_VA_LIST,
    0,
};
static const uint32_t tier0_test_scan_local_sizes[BUSTER_TIER0_TEST_SCAN_LOCALS] = { 0, 0, 0, 16, 4, 1, 0, 0 };
static const uint8_t tier0_test_scan_local_alignments[BUSTER_TIER0_TEST_SCAN_LOCALS] = { 0, 0, 0, 4, 2, 0, 0, 0 };

// Its calls, every argument in a 16-byte stack slot: call 0 (I32, U64), call 1 an indirect one of an I32, call 2 of
// nothing, call 3 of an F64, call 4 whose result an object (the 16-byte one, local 3) takes through the hidden pointer,
// call 5 whose result is a long double in st0.
#define BUSTER_TIER0_TEST_SCAN_CALLS 6
static const SymbolId tier0_test_scan_call_targets[BUSTER_TIER0_TEST_SCAN_CALLS] = { 5, 0, 5, 5, 5, 5 };
static const uint32_t tier0_test_scan_call_first[BUSTER_TIER0_TEST_SCAN_CALLS] = { 0, 2, 3, 3, 4, 4 };
static const uint32_t tier0_test_scan_call_counts[BUSTER_TIER0_TEST_SCAN_CALLS] = { 2, 1, 0, 1, 0, 0 };
static const uint8_t tier0_test_scan_call_variadic[BUSTER_TIER0_TEST_SCAN_CALLS] = { 0, 0, 0, 0, 0, 0 };
static const uint32_t tier0_test_scan_call_objects[BUSTER_TIER0_TEST_SCAN_CALLS] = { 0, 0, 0, 0, 1 + 3, 0 };
#define BUSTER_TIER0_TEST_SCAN_ARGUMENTS 4
static const uint8_t tier0_test_scan_argument_classes[BUSTER_TIER0_TEST_SCAN_ARGUMENTS] = {
    BUSTER_TYPED_CLASS_I32,
    BUSTER_TYPED_CLASS_U64,
    BUSTER_TYPED_CLASS_I32,
    BUSTER_TYPED_CLASS_F64,
};
// The symbols the global entries name: 1 to 4, one of each access, and none past them.
#define BUSTER_TIER0_TEST_SCAN_SYMBOLS 5
static const uint8_t tier0_test_scan_access[BUSTER_TIER0_TEST_SCAN_SYMBOLS] = {
    BUSTER_TIER0_ACCESS_DIRECT, BUSTER_TIER0_ACCESS_DIRECT, BUSTER_TIER0_ACCESS_GOT, BUSTER_TIER0_ACCESS_LOCAL_EXEC, BUSTER_TIER0_ACCESS_INITIAL_EXEC,
};
static const uint64_t tier0_test_scan_x87_constants[2] = { 0x8000000000000000ull, 0x3fff };

// The fixture's own columns and the function over them, a stream of up to `capacity` entries.
#define BUSTER_TIER0_TEST_SCAN_CAPACITY 16
typedef struct Tier0TestScan Tier0TestScan;
struct Tier0TestScan
{
    uint8_t kinds[BUSTER_TIER0_TEST_SCAN_CAPACITY];
    uint8_t classes[BUSTER_TIER0_TEST_SCAN_CAPACITY];
    uint64_t values[BUSTER_TIER0_TEST_SCAN_CAPACITY];
    AbiLocation argument_locations[BUSTER_TIER0_TEST_SCAN_ARGUMENTS];
    AbiCall calls[BUSTER_TIER0_TEST_SCAN_CALLS];
    uint32_t label_entries[1];
    Tier0Function function;
};

// The fixture function with `count` entries of its columns: long double's values and the 128-bit integers' where `memory`
// says so, the access column and a label JUMP_INDIRECT may go to (the function's end).
static void tier0_test_scan_function(Tier0TestScan* scan, uint32_t count, bool memory)
{
    memset(scan->argument_locations, 0, sizeof(scan->argument_locations));
    memset(scan->calls, 0, sizeof(scan->calls));
    for (uint32_t c = 0; c < BUSTER_TIER0_TEST_SCAN_CALLS; c += 1)
    {
        for (uint32_t a = 0; a < tier0_test_scan_call_counts[c]; a += 1)
        {
            AbiLocation* location = &scan->argument_locations[tier0_test_scan_call_first[c] + a];
            location->kind = BUSTER_ABI_LOCATION_STACK;
            location->stack_offset = 16 * a;
            location->registers[0] = BUSTER_ABI_REGISTER_NONE;
            location->registers[1] = BUSTER_ABI_REGISTER_NONE;
        }
        scan->calls[c].stack_bytes = 16 * tier0_test_scan_call_counts[c];
        scan->calls[c].stack_alignment_log2 = BUSTER_ABI_STACK_ALIGNMENT_LOG2;
        for (uint32_t p = 0; p < BUSTER_ABI_RESULT_PARTS; p += 1)
        {
            scan->calls[c].result.registers[p] = BUSTER_ABI_REGISTER_NONE;
        }
    }
    scan->calls[4].result.kind = BUSTER_ABI_RESULT_MEMORY;
    scan->calls[5].result.kind = BUSTER_ABI_RESULT_REGISTERS;
    scan->calls[5].result.registers[0] = BUSTER_ABI_REGISTER_X87;
    scan->calls[5].result.part_bytes = 16;
    Tier0Function* function = &scan->function;
    memset(function, 0, sizeof(*function));
    function->kinds = scan->kinds;
    function->classes = scan->classes;
    function->values = scan->values;
    function->count = count;
    function->local_classes = tier0_test_scan_local_classes;
    function->local_flags = tier0_test_scan_local_flags;
    function->local_sizes = tier0_test_scan_local_sizes;
    function->local_alignments = tier0_test_scan_local_alignments;
    function->local_count = BUSTER_TIER0_TEST_SCAN_LOCALS;
    for (uint32_t p = 0; p < BUSTER_ABI_RESULT_PARTS; p += 1)
    {
        function->result.registers[p] = BUSTER_ABI_REGISTER_NONE;
    }
    function->call_targets = tier0_test_scan_call_targets;
    function->call_first = tier0_test_scan_call_first;
    function->call_argument_counts = tier0_test_scan_call_counts;
    function->call_variadic = tier0_test_scan_call_variadic;
    function->calls = scan->calls;
    function->argument_locations = scan->argument_locations;
    function->argument_classes = tier0_test_scan_argument_classes;
    function->call_result_objects = tier0_test_scan_call_objects;
    function->call_count = BUSTER_TIER0_TEST_SCAN_CALLS;
    function->argument_count = BUSTER_TIER0_TEST_SCAN_ARGUMENTS;
    function->symbol_access = tier0_test_scan_access;
    function->symbol_count = BUSTER_TIER0_TEST_SCAN_SYMBOLS;
    function->x87_constants = tier0_test_scan_x87_constants;
    function->x87_constant_count = 1;
    function->x87 = memory;
    function->int128 = memory;
    scan->label_entries[0] = count;
    function->label_entries = scan->label_entries;
    function->label_count = 1;
}

// What an entry pops and whether it pushes, as the vector path's tables have them (the streams below are built with them;
// the twins judge them).
static uint32_t tier0_test_scan_pops(const Tier0Function* function, uint32_t kind, uint32_t class, uint64_t value)
{
    uint32_t pops = kind < BUSTER_TYPED_KIND_LIMIT ? tier0_scan_shapes[kind] & 3 : 0;
    if (kind == BUSTER_TYPED_CALL)
    {
        pops = value < function->call_count ? function->call_argument_counts[value] + (function->call_targets[value] == 0 ? 1 : 0) : 0;
    }
    return kind == BUSTER_TYPED_RETURN && class == BUSTER_TYPED_CLASS_VOID ? 0 : pops;
}

static bool tier0_test_scan_pushes(uint32_t kind, uint32_t class)
{
    const bool pushes = kind < BUSTER_TYPED_KIND_LIMIT && (tier0_scan_shapes[kind] & BUSTER_TIER0_SCAN_PUSH) != 0;
    return pushes && !(kind == BUSTER_TYPED_CALL && class == BUSTER_TYPED_CLASS_VOID);
}

// Whether the twins agree on `function`: the vector path takes it exactly where the scalar validator does, or, with
// `may_leave`, it may leave one the scalar validator takes. Counts what each took into `taken` (vector, scalar).
static bool tier0_test_scan_agree(const Tier0Function* function, bool may_leave, uint64_t* taken)
{
    const bool vector = tier0_validate_accepts(function);
    const bool scalar = tier0_validate_scalar(function).error == TIER0_OK;
    taken[0] += vector ? 1 : 0;
    taken[1] += scalar ? 1 : 0;
    return vector == scalar || (may_leave && scalar);
}

// The values the entries check: each kind's bounds and past them.
static uint32_t tier0_test_scan_values(uint32_t kind, uint32_t entry, uint32_t count, uint64_t* values)
{
    uint32_t n = 0;
    switch (kind)
    {
    case BUSTER_TYPED_LOCAL:
    case BUSTER_TYPED_LOCAL_ADDRESS:
    case BUSTER_TYPED_STORE_LOCAL:
    case BUSTER_TYPED_SET_LOCAL:
        for (uint32_t l = 0; l <= BUSTER_TIER0_TEST_SCAN_LOCALS; l += 1)
        {
            values[n++] = l;
        }
        values[n++] = 1ull << 32;
        break;
    case BUSTER_TYPED_CALL:
        for (uint32_t c = 0; c <= BUSTER_TIER0_TEST_SCAN_CALLS; c += 1)
        {
            values[n++] = c;
        }
        break;
    case BUSTER_TYPED_GLOBAL:
    case BUSTER_TYPED_GLOBAL_ADDRESS:
    case BUSTER_TYPED_STORE_GLOBAL:
    case BUSTER_TYPED_SET_GLOBAL:
        values[n++] = 0;
        values[n++] = 1;
        values[n++] = 4;
        values[n++] = BUSTER_TIER0_TEST_SCAN_SYMBOLS;
        values[n++] = 1ull << 32;
        break;
    case BUSTER_TYPED_BRANCH_FALSE:
    case BUSTER_TYPED_BRANCH_TRUE:
    case BUSTER_TYPED_JUMP:
    case BUSTER_TYPED_JUMP_VALUE:
        // Ahead to the next entry and to the end, back to the start and to itself, and past the end.
        values[n++] = entry + 1;
        values[n++] = count;
        values[n++] = 0;
        values[n++] = entry;
        values[n++] = (uint64_t)count + 1;
        values[n++] = (1ull << 32) + entry + 1;
        break;
    case BUSTER_TYPED_COPY:
        values[n++] = 0;
        values[n++] = 1;
        values[n++] = BUSTER_TIER0_MAX_COPY_BYTES;
        values[n++] = BUSTER_TIER0_MAX_COPY_BYTES + 1;
        values[n++] = BUSTER_TIER0_MAX_COPY_VALUE;
        values[n++] = BUSTER_TIER0_MAX_COPY_VALUE + 1;
        break;
    case BUSTER_TYPED_PTR_ADD:
        values[n++] = 0;
        values[n++] = 8;
        values[n++] = 1ull << 40;
        break;
    case BUSTER_TYPED_CONST:
        values[n++] = 0;
        values[n++] = 1;
        values[n++] = 1ull << 40;
        break;
    case BUSTER_TYPED_FENCE:
        // Every order of either scope, an order past seq_cst and a bit past the scope's: 14 of the caller's 16.
        for (uint64_t order = 0; order <= BUSTER_TYPED_FENCE_SEQ_CST; order += 1)
        {
            values[n++] = order;
            values[n++] = order | BUSTER_TYPED_FENCE_SIGNAL;
        }
        values[n++] = BUSTER_TYPED_FENCE_SEQ_CST + 1;
        values[n++] = BUSTER_TYPED_FENCE_SIGNAL << 1;
        break;
    default:
        values[n++] = 0;
        values[n++] = 7;
        values[n++] = 1ull << 32;
        break;
    }
    return n;
}

// The entries' matrix: each kind of each class after no operand, one or two of every class with a value (`second`
// below `top`, each a CONST of its class; 0 for none), each of its values, then what is left on the stack discarded,
// top first, but after a jump or a return (whose code after it no path reaches). With `memory`, the function has long
// double's and the 128-bit integers' values.
static void tier0_test_scan_entries(Tier0TestTally* tally, bool memory, uint64_t* checked, uint64_t* taken)
{
    Tier0TestScan scan;
    for (uint32_t kind = 0; kind <= BUSTER_TYPED_KINDS; kind += 1)
    {
        const bool two = kind < BUSTER_TYPED_KIND_LIMIT && ((tier0_scan_shapes[kind] & 3) == 2 || kind == BUSTER_TYPED_CALL);
        for (uint32_t class = 0; class < BUSTER_TYPED_CLASS_LIMIT; class += 1)
        {
            for (uint32_t top = 0; top < BUSTER_TYPED_CLASS_VECTOR; top += 1)
            {
                for (uint32_t second = 0; second < BUSTER_TYPED_CLASS_VECTOR; second += 1)
                {
                    // Two operands of every pair of classes for a kind that pops two (or a call), of a few otherwise.
                    if ((second != 0 && top == 0) || (!two && second != 0 && second != BUSTER_TYPED_CLASS_I32 && second != top))
                    {
                        continue;
                    }
                    uint32_t entry = 0;
                    uint8_t stack[3];
                    uint32_t depth = 0;
                    const uint32_t operands[2] = { second, top };
                    for (uint32_t o = 0; o < 2; o += 1)
                    {
                        if (operands[o] != 0)
                        {
                            scan.kinds[entry] = BUSTER_TYPED_CONST;
                            scan.classes[entry] = (uint8_t)operands[o];
                            scan.values[entry] = 0;
                            stack[depth] = (uint8_t)operands[o];
                            depth += 1;
                            entry += 1;
                        }
                    }
                    uint64_t values[16];
                    // The count (for the targets) with the discards: at most the operands and the result.
                    const uint32_t value_count = tier0_test_scan_values(kind, entry, entry + 1 + depth + 1, values);
                    for (uint32_t v = 0; v < value_count; v += 1)
                    {
                        uint32_t count = entry;
                        scan.kinds[count] = (uint8_t)kind;
                        scan.classes[count] = (uint8_t)class;
                        scan.values[count] = values[v];
                        count += 1;
                        tier0_test_scan_function(&scan, 0, memory);
                        const uint32_t pops = tier0_test_scan_pops(&scan.function, kind, class, values[v]);
                        const bool transfer = kind < BUSTER_TYPED_KIND_LIMIT && (tier0_scan_sides[kind] & BUSTER_TIER0_SIDE_TRANSFER) != 0;
                        uint32_t left = pops <= depth ? depth - pops : 0;
                        uint8_t remaining[4];
                        memcpy(remaining, stack, left);
                        if (pops <= depth && tier0_test_scan_pushes(kind, class))
                        {
                            remaining[left] = (uint8_t)class;
                            left += 1;
                        }
                        for (uint32_t r = left; r > 0 && !transfer; r -= 1)
                        {
                            scan.kinds[count] = BUSTER_TYPED_DISCARD;
                            scan.classes[count] = remaining[r - 1];
                            scan.values[count] = 0;
                            count += 1;
                        }
                        // The targets were made for the longest stream: keep them so, but for the end's.
                        if (kind >= BUSTER_TYPED_BRANCH_FALSE && kind <= BUSTER_TYPED_JUMP_VALUE && values[v] == entry + 1 + depth + 1)
                        {
                            scan.values[entry] = count;
                        }
                        tier0_test_scan_function(&scan, count, memory);
                        // A backward arrival with values on the stack (to the start, past the operands, or a JUMP_VALUE
                        // to itself) is the scalar validator's to decide.
                        const bool backward = kind >= BUSTER_TYPED_BRANCH_FALSE && kind <= BUSTER_TYPED_JUMP_VALUE && scan.values[entry] <= entry;
                        *checked += 1;
                        if (!tier0_test_scan_agree(&scan.function, backward || kind == BUSTER_TYPED_FENCE, taken))
                        {
                            tier0_test_expect(tally, false, "validation", "kind %u class %u after %u and %u, value %" PRIu64 ": the vector path %s, the scalar validator %s (%s)",
                                              kind, class, second, top, values[v], tier0_validate_accepts(&scan.function) ? "takes it" : "leaves it",
                                              tier0_validate_scalar(&scan.function).error == TIER0_OK ? "takes it" : "refuses it",
                                              tier0_validate_scalar(&scan.function).rule != 0 ? tier0_validate_scalar(&scan.function).rule : "");
                        }
                    }
                }
            }
        }
    }
}

// A step of splitmix64 over `state`.
static uint64_t tier0_test_scan_random(uint64_t* state)
{
    *state += 0x9e3779b97f4a7c15ull;
    uint64_t z = *state;
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
    return z ^ (z >> 31);
}

// A function of a generated program (tier0_test_build's), which the vector path must take, and `changes` copies of it each
// changed in one place, from `seed`: a kind, a class or a value replaced (by another entry's, or by any, or a value by its
// neighbour), two entries swapped, one removed or repeated. The vector path may take a copy only where the scalar
// validator does; `taken` counts what each took.
static void tier0_test_scan_program(Tier0TestTally* tally, const Tier0Function* function, Arena* arena, uint64_t seed, uint32_t changes, uint64_t* taken)
{
    bool wide_call = false;
    for (uint32_t i = 0; i < function->count; i += 1)
    {
        const uint32_t call = (uint32_t)function->values[i];
        if (function->kinds[i] == BUSTER_TYPED_CALL && call < function->call_count)
        {
            wide_call |= function->call_argument_counts[call] + (function->call_targets[call] == 0 ? 1u : 0u) > 64;
        }
    }
    tier0_test_expect(tally, function->vectors || wide_call || tier0_validate_accepts(function), "validation", "seed %" PRIu64 ": the vector path leaves a valid function to the scalar validator",
                      seed);
    const uint32_t count = function->count;
    const uint64_t mark = arena->length;
    uint8_t* kinds = BUSTER_ARENA_PUSH_ARRAY(arena, uint8_t, (uint64_t)count + 1);
    uint8_t* classes = BUSTER_ARENA_PUSH_ARRAY(arena, uint8_t, (uint64_t)count + 1);
    uint64_t* values = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, (uint64_t)count + 1);
    uint64_t state = seed * 0x2545f4914f6cdd1dull;
    for (uint32_t c = 0; c < changes && count != 0 && kinds != 0 && classes != 0 && values != 0; c += 1)
    {
        memcpy(kinds, function->kinds, count);
        memcpy(classes, function->classes, count);
        memcpy(values, function->values, (uint64_t)count * sizeof(uint64_t));
        const uint32_t way = (uint32_t)(tier0_test_scan_random(&state) % 9);
        const uint32_t at = (uint32_t)(tier0_test_scan_random(&state) % count);
        const uint32_t other = (uint32_t)(tier0_test_scan_random(&state) % count);
        const uint64_t any = tier0_test_scan_random(&state);
        uint32_t changed = count;
        switch (way)
        {
        case 0:
            kinds[at] = kinds[other];
            break;
        case 1:
            kinds[at] = (uint8_t)(any % (BUSTER_TYPED_KINDS + 1));
            break;
        case 2:
            classes[at] = classes[other];
            break;
        case 3:
            classes[at] = (uint8_t)(any % BUSTER_TYPED_CLASS_LIMIT);
            break;
        case 4:
            values[at] = values[other];
            break;
        case 5:
            values[at] += (any & 1) != 0 ? 1 : (uint64_t)-1;
            break;
        case 6:
        {
            const uint32_t next = at + 1 < count ? at + 1 : at;
            const uint8_t kind = kinds[at];
            const uint8_t class = classes[at];
            const uint64_t value = values[at];
            kinds[at] = kinds[next];
            classes[at] = classes[next];
            values[at] = values[next];
            kinds[next] = kind;
            classes[next] = class;
            values[next] = value;
            break;
        }
        case 7:
            memmove(kinds + at, kinds + at + 1, count - at - 1);
            memmove(classes + at, classes + at + 1, count - at - 1);
            memmove(values + at, values + at + 1, (uint64_t)(count - at - 1) * sizeof(uint64_t));
            changed = count - 1;
            break;
        default:
            memmove(kinds + at + 1, kinds + at, count - at);
            memmove(classes + at + 1, classes + at, count - at);
            memmove(values + at + 1, values + at, (uint64_t)(count - at) * sizeof(uint64_t));
            changed = count + 1;
            break;
        }
        Tier0Function copy = *function;
        copy.kinds = kinds;
        copy.classes = classes;
        copy.values = values;
        copy.count = changed;
        if (!tier0_test_scan_agree(&copy, true, taken))
        {
            const Tier0Check check = tier0_validate_scalar(&copy);
            tier0_test_expect(tally, false, "validation", "seed %" PRIu64 " change %u (way %u at %u): the vector path takes what the scalar validator refuses at %u (%s)", seed,
                              c, way, at, check.node, check.rule != 0 ? check.rule : "");
        }
    }
    arena_pop_to(arena, mark);
}

// A stream being built for the arrivals' and the blocks' checks, in the fixture function (tier0_test_scan_function's
// tables), with room for `capacity` entries.
typedef struct Tier0TestStream Tier0TestStream;
struct Tier0TestStream
{
    uint8_t* kinds;
    uint8_t* classes;
    uint64_t* values;
    uint32_t count;
    uint32_t capacity;
};

static uint32_t tier0_test_stream_add(Tier0TestStream* stream, uint32_t kind, uint32_t class, uint64_t value)
{
    const uint32_t entry = stream->count;
    if (entry < stream->capacity)
    {
        stream->kinds[entry] = (uint8_t)kind;
        stream->classes[entry] = (uint8_t)class;
        stream->values[entry] = value;
        stream->count += 1;
    }
    return entry;
}

// `pairs` entries' worth of code at statement level: a local's value, discarded.
static void tier0_test_stream_pad(Tier0TestStream* stream, uint32_t pairs)
{
    for (uint32_t p = 0; p < pairs; p += 1)
    {
        tier0_test_stream_add(stream, BUSTER_TYPED_LOCAL, BUSTER_TYPED_CLASS_I32, 0);
        tier0_test_stream_add(stream, BUSTER_TYPED_DISCARD, BUSTER_TYPED_CLASS_I32, 0);
    }
}

// The same over a value of class `top`, which the entry after the code then takes as its last operand: the code's last
// entry has its class (a copy of it, discarded), as tier0_last_mismatch's rule has it.
static void tier0_test_stream_pad_over(Tier0TestStream* stream, uint32_t pairs, uint32_t top)
{
    tier0_test_stream_pad(stream, pairs);
    if (pairs != 0)
    {
        tier0_test_stream_add(stream, BUSTER_TYPED_DUP, top, 0);
        tier0_test_stream_add(stream, BUSTER_TYPED_DISCARD, top, 0);
    }
}

// The twins' verdicts on `function` with the stream's columns, copied to end at a PROT_NONE page (`guard`, a page after one
// that may be read, or 0 to keep them where they are): the scalar validator takes it where `valid` says, and the vector
// path takes it exactly then, but where `leaves` says it leaves it to the scalar validator.
static void tier0_test_stream_judge(Tier0TestTally* tally, const char* name, const Tier0TestStream* stream, const Tier0Function* base, bool valid, bool leaves,
                                    uint8_t* guard, uint64_t* taken)
{
    Tier0Function function = *base;
    function.kinds = stream->kinds;
    function.classes = stream->classes;
    function.values = stream->values;
    if (guard != 0 && (uint64_t)stream->count * sizeof(uint64_t) <= BUSTER_TIER0_TEST_PAGE)
    {
        // Three separate readable pages, each followed by its own inaccessible page.
        uint64_t* values = (uint64_t*)(void*)(guard - (uint64_t)stream->count * sizeof(uint64_t));
        uint8_t* classes = guard + 2 * BUSTER_TIER0_TEST_PAGE - stream->count;
        uint8_t* kinds = guard + 4 * BUSTER_TIER0_TEST_PAGE - stream->count;
        memcpy(values, stream->values, (uint64_t)stream->count * sizeof(uint64_t));
        memcpy(classes, stream->classes, stream->count);
        memcpy(kinds, stream->kinds, stream->count);
        function.kinds = kinds;
        function.classes = classes;
        function.values = values;
    }
    const bool vector = tier0_validate_accepts(&function);
    const Tier0Check scalar = tier0_validate_scalar(&function);
    const Tier0Check selected = tier0_validate(&function);
    const bool same_rule = (selected.rule == 0) == (scalar.rule == 0) && (selected.rule == 0 || strcmp(selected.rule, scalar.rule) == 0);
    taken[0] += vector ? 1 : 0;
    taken[1] += scalar.error == TIER0_OK ? 1 : 0;
    tier0_test_expect(tally, (scalar.error == TIER0_OK) == valid && vector == (valid && !leaves) && selected.error == scalar.error && selected.node == scalar.node && same_rule, "validation",
                      "%s (%u entries%s): the scalar validator %s (%s at %u), the vector path %s", name, stream->count, guard != 0 ? ", at a page's end" : "",
                      scalar.error == TIER0_OK ? "takes it" : "refuses it", scalar.rule != 0 ? scalar.rule : "", scalar.node, vector ? "takes it" : "leaves it");
}

// The same in the fixture function (tier0_test_scan_function's).
static void tier0_test_stream_check(Tier0TestTally* tally, const char* name, const Tier0TestStream* stream, bool memory, bool valid, bool leaves, uint8_t* guard,
                                    uint64_t* taken)
{
    Tier0TestScan scan;
    tier0_test_scan_function(&scan, stream->count, memory);
    tier0_test_stream_judge(tally, name, stream, &scan.function, valid, leaves, guard, taken);
}

// The arrivals' fixtures: joins at depths, each check's break, and the arrivals the vector path leaves to the scalar
// validator.
static void tier0_test_scan_arrivals(Tier0TestTally* tally, Tier0TestStream* stream, uint8_t* guard, uint64_t* taken)
{
    for (uint32_t edge = 0; edge < 2; edge += 1)
    {
        uint8_t* at = edge != 0 ? guard : 0;
        // x + (c ? a : b), and with b of another class than a.
        for (uint32_t way = 0; way < 2; way += 1)
        {
            stream->count = 0;
            tier0_test_stream_add(stream, BUSTER_TYPED_CONST, BUSTER_TYPED_CLASS_I64, 1);
            tier0_test_stream_add(stream, BUSTER_TYPED_CONST, BUSTER_TYPED_CLASS_I32, 1);
            tier0_test_stream_add(stream, BUSTER_TYPED_BRANCH_FALSE, BUSTER_TYPED_CLASS_I32, 5);
            tier0_test_stream_add(stream, BUSTER_TYPED_CONST, BUSTER_TYPED_CLASS_I64, 2);
            tier0_test_stream_add(stream, BUSTER_TYPED_JUMP_VALUE, BUSTER_TYPED_CLASS_I64, 6);
            tier0_test_stream_add(stream, BUSTER_TYPED_CONST, way == 0 ? BUSTER_TYPED_CLASS_I64 : BUSTER_TYPED_CLASS_I32, 3);
            tier0_test_stream_add(stream, BUSTER_TYPED_ADD, BUSTER_TYPED_CLASS_I64, 0);
            tier0_test_stream_add(stream, BUSTER_TYPED_DISCARD, BUSTER_TYPED_CLASS_I64, 0);
            tier0_test_stream_check(tally, way == 0 ? "?: under a value" : "?: of arms of two classes", stream, false, way == 0, false, at, taken);
        }
        // a && b as a value.
        stream->count = 0;
        tier0_test_stream_add(stream, BUSTER_TYPED_CONST, BUSTER_TYPED_CLASS_I32, 1);
        tier0_test_stream_add(stream, BUSTER_TYPED_BRANCH_FALSE, BUSTER_TYPED_CLASS_I32, 6);
        tier0_test_stream_add(stream, BUSTER_TYPED_CONST, BUSTER_TYPED_CLASS_I32, 2);
        tier0_test_stream_add(stream, BUSTER_TYPED_BRANCH_FALSE, BUSTER_TYPED_CLASS_I32, 6);
        tier0_test_stream_add(stream, BUSTER_TYPED_CONST, BUSTER_TYPED_CLASS_I32, 1);
        tier0_test_stream_add(stream, BUSTER_TYPED_JUMP_VALUE, BUSTER_TYPED_CLASS_I32, 7);
        tier0_test_stream_add(stream, BUSTER_TYPED_CONST, BUSTER_TYPED_CLASS_I32, 0);
        tier0_test_stream_add(stream, BUSTER_TYPED_DISCARD, BUSTER_TYPED_CLASS_I32, 0);
        tier0_test_stream_check(tally, "&& as a value", stream, false, true, false, at, taken);
        // A loop, and code after a return that no path reaches.
        stream->count = 0;
        tier0_test_stream_add(stream, BUSTER_TYPED_LOCAL, BUSTER_TYPED_CLASS_I32, 0);
        tier0_test_stream_add(stream, BUSTER_TYPED_BRANCH_FALSE, BUSTER_TYPED_CLASS_I32, 7);
        tier0_test_stream_add(stream, BUSTER_TYPED_LOCAL, BUSTER_TYPED_CLASS_I32, 0);
        tier0_test_stream_add(stream, BUSTER_TYPED_CONST, BUSTER_TYPED_CLASS_I32, 1);
        tier0_test_stream_add(stream, BUSTER_TYPED_SUB, BUSTER_TYPED_CLASS_I32, 0);
        tier0_test_stream_add(stream, BUSTER_TYPED_SET_LOCAL, BUSTER_TYPED_CLASS_I32, 0);
        tier0_test_stream_add(stream, BUSTER_TYPED_JUMP, BUSTER_TYPED_CLASS_VOID, 0);
        tier0_test_stream_add(stream, BUSTER_TYPED_RETURN, BUSTER_TYPED_CLASS_VOID, 0);
        tier0_test_stream_add(stream, BUSTER_TYPED_CONST, BUSTER_TYPED_CLASS_I32, 1);
        tier0_test_stream_add(stream, BUSTER_TYPED_DISCARD, BUSTER_TYPED_CLASS_I32, 0);
        tier0_test_stream_check(tally, "a loop, then code no path reaches", stream, false, true, false, at, taken);
        // A backward arrival with a value below it, which the scalar validator takes and the vector path leaves to it.
        stream->count = 0;
        tier0_test_stream_add(stream, BUSTER_TYPED_CONST, BUSTER_TYPED_CLASS_I64, 5);
        tier0_test_stream_add(stream, BUSTER_TYPED_LOCAL, BUSTER_TYPED_CLASS_I32, 0);
        tier0_test_stream_add(stream, BUSTER_TYPED_BRANCH_FALSE, BUSTER_TYPED_CLASS_I32, 4);
        // A jump's class is its own: I64, the class of the value the DISCARD after it takes.
        tier0_test_stream_add(stream, BUSTER_TYPED_JUMP, BUSTER_TYPED_CLASS_I64, 1);
        tier0_test_stream_add(stream, BUSTER_TYPED_DISCARD, BUSTER_TYPED_CLASS_I64, 0);
        tier0_test_stream_check(tally, "a backward arrival with a value below", stream, false, true, true, at, taken);
        // x ?: y, whose arrivals bring values of two producers, of one class, which the vector path leaves to the scalar
        // validator; and of two classes, which both refuse.
        for (uint32_t way = 0; way < 2; way += 1)
        {
            stream->count = 0;
            tier0_test_stream_add(stream, BUSTER_TYPED_CONST, BUSTER_TYPED_CLASS_I32, 5);
            tier0_test_stream_add(stream, BUSTER_TYPED_DUP, BUSTER_TYPED_CLASS_I32, 0);
            tier0_test_stream_add(stream, BUSTER_TYPED_BRANCH_TRUE, BUSTER_TYPED_CLASS_I32, 5);
            tier0_test_stream_add(stream, BUSTER_TYPED_DISCARD, BUSTER_TYPED_CLASS_I32, 0);
            tier0_test_stream_add(stream, BUSTER_TYPED_CONST, way == 0 ? BUSTER_TYPED_CLASS_I32 : BUSTER_TYPED_CLASS_U64, 7);
            tier0_test_stream_add(stream, BUSTER_TYPED_DISCARD, way == 0 ? BUSTER_TYPED_CLASS_I32 : BUSTER_TYPED_CLASS_U64, 0);
            tier0_test_stream_check(tally, way == 0 ? "x ?: y" : "x ?: y of two classes", stream, false, way == 0, way == 0, at, taken);
        }
        // A target reached at two depths; a value left at the end, by a jump and by a JUMP_VALUE.
        stream->count = 0;
        tier0_test_stream_add(stream, BUSTER_TYPED_CONST, BUSTER_TYPED_CLASS_I32, 1);
        tier0_test_stream_add(stream, BUSTER_TYPED_BRANCH_FALSE, BUSTER_TYPED_CLASS_I32, 4);
        tier0_test_stream_add(stream, BUSTER_TYPED_CONST, BUSTER_TYPED_CLASS_I64, 3);
        tier0_test_stream_add(stream, BUSTER_TYPED_JUMP, BUSTER_TYPED_CLASS_VOID, 4);
        tier0_test_stream_add(stream, BUSTER_TYPED_RETURN, BUSTER_TYPED_CLASS_VOID, 0);
        tier0_test_stream_check(tally, "a target reached at two depths", stream, false, false, false, at, taken);
        for (uint32_t way = 0; way < 2; way += 1)
        {
            stream->count = 0;
            tier0_test_stream_add(stream, BUSTER_TYPED_CONST, BUSTER_TYPED_CLASS_I32, 1);
            tier0_test_stream_add(stream, way == 0 ? BUSTER_TYPED_JUMP : BUSTER_TYPED_JUMP_VALUE, way == 0 ? BUSTER_TYPED_CLASS_VOID : BUSTER_TYPED_CLASS_I32, 2);
            tier0_test_stream_check(tally, way == 0 ? "a jump to the end with a value" : "a JUMP_VALUE to the end", stream, false, false, false, at, taken);
        }
        // x + (c ? a : b) whose arms and condition are longer than a block, so that the arrivals reach other blocks: at
        // depth 1, with the value of the right class and of the wrong one.
        for (uint32_t way = 0; way < 2; way += 1)
        {
            stream->count = 0;
            tier0_test_stream_add(stream, BUSTER_TYPED_CONST, BUSTER_TYPED_CLASS_I64, 1);
            tier0_test_stream_pad(stream, 40);
            tier0_test_stream_add(stream, BUSTER_TYPED_CONST, BUSTER_TYPED_CLASS_I32, 1);
            const uint32_t branch = tier0_test_stream_add(stream, BUSTER_TYPED_BRANCH_FALSE, BUSTER_TYPED_CLASS_I32, 0);
            tier0_test_stream_pad(stream, 40);
            tier0_test_stream_add(stream, BUSTER_TYPED_CONST, BUSTER_TYPED_CLASS_I64, 2);
            const uint32_t jump = tier0_test_stream_add(stream, BUSTER_TYPED_JUMP_VALUE, BUSTER_TYPED_CLASS_I64, 0);
            stream->values[branch] = stream->count;
            tier0_test_stream_pad(stream, 40);
            tier0_test_stream_add(stream, BUSTER_TYPED_CONST, way == 0 ? BUSTER_TYPED_CLASS_I64 : BUSTER_TYPED_CLASS_U64, 3);
            stream->values[jump] = stream->count;
            tier0_test_stream_add(stream, way == 0 ? BUSTER_TYPED_ADD : BUSTER_TYPED_DISCARD, way == 0 ? BUSTER_TYPED_CLASS_I64 : BUSTER_TYPED_CLASS_U64, 0);
            tier0_test_stream_add(stream, BUSTER_TYPED_DISCARD, BUSTER_TYPED_CLASS_I64, 0);
            tier0_test_stream_check(tally, way == 0 ? "?: across blocks" : "?: across blocks of arms of two classes", stream, false, way == 0, false, 0, taken);
        }
    }
}

// The blocks' checks: values carried across 64-entry blocks, at every depth to 40 and every place of the boundary in
// the code between their pushes and their pops; a call's operands spanning a block's start; and the limits the vector
// path leaves to the scalar validator: a depth past BUSTER_TIER0_SCAN_DEPTH at a block's start. With `guard`, the columns
// end at a PROT_NONE page.
static void tier0_test_scan_blocks(Tier0TestTally* tally, Tier0TestStream* stream, uint8_t* guard, uint64_t* taken)
{
    for (uint32_t depth = 1; depth <= 40; depth += 3)
    {
        for (uint32_t pad = 0; pad < 70; pad += 1)
        {
            stream->count = 0;
            tier0_test_stream_pad(stream, pad);
            for (uint32_t d = 0; d < depth; d += 1)
            {
                tier0_test_stream_add(stream, BUSTER_TYPED_CONST, d % 2 == 0 ? BUSTER_TYPED_CLASS_I64 : BUSTER_TYPED_CLASS_F64, d);
            }
            tier0_test_stream_pad_over(stream, pad % 37, (depth - 1) % 2 == 0 ? BUSTER_TYPED_CLASS_I64 : BUSTER_TYPED_CLASS_F64);
            // Each pair from the top, F64 under I64 or I64 under F64, converted and added, then discarded.
            for (uint32_t d = depth; d > 1; d -= 1)
            {
                const uint32_t top = (d - 1) % 2 == 0 ? BUSTER_TYPED_CLASS_I64 : BUSTER_TYPED_CLASS_F64;
                const uint32_t below = (d - 2) % 2 == 0 ? BUSTER_TYPED_CLASS_I64 : BUSTER_TYPED_CLASS_F64;
                tier0_test_stream_add(stream, BUSTER_TYPED_CONVERT, below, 0);
                tier0_test_stream_add(stream, BUSTER_TYPED_ADD, below, 0);
                (void)top;
            }
            tier0_test_stream_add(stream, BUSTER_TYPED_DISCARD, BUSTER_TYPED_CLASS_I64, 0);
            tier0_test_stream_check(tally, "values carried across blocks", stream, false, true, false, (pad + depth) % 5 == 0 ? guard : 0, taken);
        }
    }
    // f(a, b), the arguments in one block and the call in the next, at every place of the boundary.
    for (uint32_t pad = 0; pad < 70; pad += 1)
    {
        stream->count = 0;
        tier0_test_stream_pad(stream, pad / 2);
        if (pad % 2 != 0)
        {
            tier0_test_stream_add(stream, BUSTER_TYPED_RETURN, BUSTER_TYPED_CLASS_VOID, 0);
            tier0_test_stream_add(stream, BUSTER_TYPED_CONST, BUSTER_TYPED_CLASS_I32, 0);
            tier0_test_stream_add(stream, BUSTER_TYPED_DISCARD, BUSTER_TYPED_CLASS_I32, 0);
        }
        tier0_test_stream_add(stream, BUSTER_TYPED_CONST, BUSTER_TYPED_CLASS_I32, 1);
        tier0_test_stream_pad(stream, pad % 7);
        tier0_test_stream_add(stream, BUSTER_TYPED_LOCAL, BUSTER_TYPED_CLASS_U64, 1);
        tier0_test_stream_pad(stream, pad % 5);
        tier0_test_stream_add(stream, BUSTER_TYPED_CALL, BUSTER_TYPED_CLASS_I64, 0);
        tier0_test_stream_add(stream, BUSTER_TYPED_DISCARD, BUSTER_TYPED_CLASS_I64, 0);
        // An indirect call of the same argument: its callee under it.
        tier0_test_stream_add(stream, BUSTER_TYPED_LOCAL, BUSTER_TYPED_CLASS_U64, 1);
        tier0_test_stream_pad(stream, pad % 3);
        tier0_test_stream_add(stream, BUSTER_TYPED_CONST, BUSTER_TYPED_CLASS_I32, 1);
        tier0_test_stream_add(stream, BUSTER_TYPED_CALL, BUSTER_TYPED_CLASS_VOID, 1);
        tier0_test_stream_check(tally, "calls across blocks", stream, false, true, false, pad % 4 == 0 ? guard : 0, taken);
        // The same with an argument of the wrong class.
        stream->classes[stream->count - 2] = BUSTER_TYPED_CLASS_U32;
        tier0_test_stream_check(tally, "calls across blocks, an argument of another class", stream, false, false, false, 0, taken);
    }
    // 64 I64s, all discarded in the second block, so that the third starts with an empty stack whose carried places still
    // hold the first block's I64s (an empty stack carries nothing new, #3394); there the first entry discards a value the
    // stack doesn't have, which only the stack's bottom refuses. And the same with one value kept for it, which is valid.
    for (uint32_t kept = 0; kept < 2; kept += 1)
    {
        stream->count = 0;
        for (uint32_t d = 0; d < 64; d += 1)
        {
            tier0_test_stream_add(stream, BUSTER_TYPED_CONST, BUSTER_TYPED_CLASS_I64, d);
        }
        for (uint32_t d = 0; d < 64 - kept; d += 1)
        {
            tier0_test_stream_add(stream, BUSTER_TYPED_DISCARD, BUSTER_TYPED_CLASS_I64, 0);
        }
        if (kept != 0)
        {
            tier0_test_stream_add(stream, BUSTER_TYPED_DUP, BUSTER_TYPED_CLASS_I64, 0);
            tier0_test_stream_add(stream, BUSTER_TYPED_DISCARD, BUSTER_TYPED_CLASS_I64, 0);
        }
        tier0_test_stream_add(stream, BUSTER_TYPED_DISCARD, BUSTER_TYPED_CLASS_I64, 0);
        tier0_test_stream_add(stream, BUSTER_TYPED_CONST, BUSTER_TYPED_CLASS_I64, 0);
        if (kept != 0)
        {
            tier0_test_stream_add(stream, BUSTER_TYPED_DISCARD, BUSTER_TYPED_CLASS_I64, 0);
        }
        tier0_test_stream_check(tally, kept == 0 ? "an operand below the stack's bottom over the carried stack's old places" : "the stack's last value over the carried stack's old places",
                                stream, false, kept != 0, false, 0, taken);
    }
    // 134 values at once, 64 at the second block's start and 128 at the third's, past BUSTER_TIER0_SCAN_DEPTH: the
    // scalar validator's.
    stream->count = 0;
    for (uint32_t d = 0; d < 134; d += 1)
    {
        tier0_test_stream_add(stream, BUSTER_TYPED_CONST, BUSTER_TYPED_CLASS_I64, d);
    }
    for (uint32_t d = 1; d < 134; d += 1)
    {
        tier0_test_stream_add(stream, BUSTER_TYPED_ADD, BUSTER_TYPED_CLASS_I64, 0);
    }
    tier0_test_stream_add(stream, BUSTER_TYPED_DISCARD, BUSTER_TYPED_CLASS_I64, 0);
    tier0_test_stream_check(tally, "a depth past the vector path's at a block's start", stream, false, true, true, 0, taken);
}

// The vector path's two passes take its blocks BUSTER_TIER0_SCAN_GROUP at a time (#3394): values carried across a
// group's last block into the next group's first, a call whose arguments are in one group and the call in the next, and
// ?: whose branch is in one group and whose arms and join are in the next, at every place of the boundary, past `lead`
// pairs of statement-level code (the columns past a page, so without the guard).
static void tier0_test_scan_groups(Tier0TestTally* tally, Tier0TestStream* stream, uint64_t* taken)
{
    const uint32_t boundary = 64 * BUSTER_TIER0_SCAN_GROUP;
    for (uint32_t lead = boundary / 2 - 24; lead < boundary / 2 + 2; lead += 1)
    {
        for (uint32_t depth = 1; depth <= 25; depth += 6)
        {
            stream->count = 0;
            tier0_test_stream_pad(stream, lead);
            for (uint32_t d = 0; d < depth; d += 1)
            {
                tier0_test_stream_add(stream, BUSTER_TYPED_CONST, d % 2 == 0 ? BUSTER_TYPED_CLASS_I64 : BUSTER_TYPED_CLASS_F64, d);
            }
            tier0_test_stream_pad_over(stream, lead % 5, (depth - 1) % 2 == 0 ? BUSTER_TYPED_CLASS_I64 : BUSTER_TYPED_CLASS_F64);
            for (uint32_t d = depth; d > 1; d -= 1)
            {
                const uint32_t below = (d - 2) % 2 == 0 ? BUSTER_TYPED_CLASS_I64 : BUSTER_TYPED_CLASS_F64;
                tier0_test_stream_add(stream, BUSTER_TYPED_CONVERT, below, 0);
                tier0_test_stream_add(stream, BUSTER_TYPED_ADD, below, 0);
            }
            tier0_test_stream_add(stream, BUSTER_TYPED_DISCARD, BUSTER_TYPED_CLASS_I64, 0);
            tier0_test_stream_check(tally, "values carried across the passes' groups", stream, false, true, false, 0, taken);
        }
        // f(a, b) and an indirect call of a, across the boundary.
        stream->count = 0;
        tier0_test_stream_pad(stream, lead);
        tier0_test_stream_add(stream, BUSTER_TYPED_CONST, BUSTER_TYPED_CLASS_I32, 1);
        tier0_test_stream_pad(stream, lead % 7);
        tier0_test_stream_add(stream, BUSTER_TYPED_LOCAL, BUSTER_TYPED_CLASS_U64, 1);
        tier0_test_stream_pad(stream, lead % 5);
        tier0_test_stream_add(stream, BUSTER_TYPED_CALL, BUSTER_TYPED_CLASS_I64, 0);
        tier0_test_stream_add(stream, BUSTER_TYPED_DISCARD, BUSTER_TYPED_CLASS_I64, 0);
        tier0_test_stream_add(stream, BUSTER_TYPED_LOCAL, BUSTER_TYPED_CLASS_U64, 1);
        tier0_test_stream_pad(stream, lead % 3);
        tier0_test_stream_add(stream, BUSTER_TYPED_CONST, BUSTER_TYPED_CLASS_I32, 1);
        tier0_test_stream_add(stream, BUSTER_TYPED_CALL, BUSTER_TYPED_CLASS_VOID, 1);
        tier0_test_stream_check(tally, "calls across the passes' groups", stream, false, true, false, 0, taken);
        stream->classes[stream->count - 2] = BUSTER_TYPED_CLASS_U32;
        tier0_test_stream_check(tally, "calls across the passes' groups, an argument of another class", stream, false, false, false, 0, taken);
        // x + (c ? a : b), its arms padded, and with b of another class than a.
        for (uint32_t way = 0; way < 2; way += 1)
        {
            stream->count = 0;
            tier0_test_stream_pad(stream, lead);
            tier0_test_stream_add(stream, BUSTER_TYPED_CONST, BUSTER_TYPED_CLASS_I64, 1);
            tier0_test_stream_add(stream, BUSTER_TYPED_CONST, BUSTER_TYPED_CLASS_I32, 1);
            const uint32_t branch = tier0_test_stream_add(stream, BUSTER_TYPED_BRANCH_FALSE, BUSTER_TYPED_CLASS_I32, 0);
            tier0_test_stream_add(stream, BUSTER_TYPED_CONST, BUSTER_TYPED_CLASS_I64, 2);
            tier0_test_stream_pad_over(stream, lead % 9, BUSTER_TYPED_CLASS_I64);
            const uint32_t join = tier0_test_stream_add(stream, BUSTER_TYPED_JUMP_VALUE, BUSTER_TYPED_CLASS_I64, 0);
            stream->values[branch] = stream->count;
            tier0_test_stream_pad(stream, lead % 4);
            tier0_test_stream_add(stream, BUSTER_TYPED_CONST, way == 0 ? BUSTER_TYPED_CLASS_I64 : BUSTER_TYPED_CLASS_I32, 3);
            stream->values[join] = stream->count;
            tier0_test_stream_add(stream, BUSTER_TYPED_ADD, BUSTER_TYPED_CLASS_I64, 0);
            tier0_test_stream_add(stream, BUSTER_TYPED_DISCARD, BUSTER_TYPED_CLASS_I64, 0);
            tier0_test_stream_check(tally, way == 0 ? "?: across the passes' groups" : "?: across the passes' groups of arms of two classes", stream, false, way == 0, false, 0,
                                    taken);
        }
    }
    // 256 and 271 arrivals that bring depth 0 alone, which the end checks 16 at a time: a lane mask from a remaining
    // count past 255 must keep every lane, so the one that reaches a target at depth 1, the first or the sixteenth, is
    // refused (#3394's review); and the same with its target at depth 0.
    static const uint32_t zero_leads[] = { 0, 15 };
    static const uint32_t zero_counts[] = { 256, 271 };
    for (uint32_t z = 0; z < BUSTER_ARRAY_LENGTH(zero_counts); z += 1)
    {
        for (uint32_t way = 0; way < 2; way += 1)
        {
            stream->count = 0;
            for (uint32_t j = 0; j < zero_leads[z]; j += 1)
            {
                tier0_test_stream_add(stream, BUSTER_TYPED_JUMP, BUSTER_TYPED_CLASS_VOID, stream->count + 1);
            }
            tier0_test_stream_add(stream, BUSTER_TYPED_LOCAL, BUSTER_TYPED_CLASS_I32, 0);
            tier0_test_stream_add(stream, BUSTER_TYPED_BRANCH_FALSE, BUSTER_TYPED_CLASS_I32, stream->count + 1 + way);
            tier0_test_stream_add(stream, BUSTER_TYPED_CONST, BUSTER_TYPED_CLASS_I32, 1);
            tier0_test_stream_add(stream, BUSTER_TYPED_DISCARD, BUSTER_TYPED_CLASS_I32, 0);
            for (uint32_t j = zero_leads[z] + 1; j < zero_counts[z]; j += 1)
            {
                tier0_test_stream_add(stream, BUSTER_TYPED_JUMP, BUSTER_TYPED_CLASS_VOID, stream->count + 1);
            }
            tier0_test_stream_check(tally, way == 0 ? "arrivals of depth 0 past 255" : "arrivals of depth 0 past 255, one at a target at depth 1", stream, false, way == 0, false,
                                    0, taken);
        }
    }
}

// Interacting malformed entries must defer before byte depths become producer indices or classes become shifts.
// Wide indirect calls additionally need one more operand than their explicit arguments.
static void tier0_test_scan_review_regressions(Tier0TestTally* tally, Tier0TestStream* stream, uint8_t* guard, uint64_t* taken)
{
    const uint32_t bad_classes[] = { BUSTER_TYPED_CLASS_I32, BUSTER_TYPED_CLASS_VECTOR, UINT8_MAX };
    for (uint32_t c = 0; c < BUSTER_ARRAY_LENGTH(bad_classes); c += 1)
    {
        for (uint32_t call = 0; call < 2; call += 1)
        {
            stream->count = 0;
            tier0_test_stream_add(stream, BUSTER_TYPED_DISCARD, bad_classes[c], 0);
            if (call != 0)
            {
                tier0_test_stream_add(stream, BUSTER_TYPED_CALL, BUSTER_TYPED_CLASS_VOID, 2);
            }
            tier0_test_stream_add(stream, BUSTER_TYPED_JUMP, BUSTER_TYPED_CLASS_VOID, call != 0 ? 3 : 2);
            tier0_test_stream_add(stream, BUSTER_TYPED_RETURN, BUSTER_TYPED_CLASS_VOID, 0);
            tier0_test_stream_check(tally, "underflow or invalid class before calls and arrivals", stream, false, false, false, guard, taken);
        }
    }
    for (uint32_t indirect = 0; indirect < 2; indirect += 1)
    {
        static const uint32_t counts[] = { 63, 64, 65, 127, BUSTER_TIER0_MAX_CALL_ARGUMENTS };
        for (uint32_t c = 0; c < BUSTER_ARRAY_LENGTH(counts); c += 1)
        {
            const uint32_t arguments = counts[c];
            const SymbolId target = indirect != 0 ? 0 : 1;
            const uint32_t first = 0;
            const uint8_t variadic = 0;
            uint8_t classes[BUSTER_TIER0_MAX_CALL_ARGUMENTS];
            AbiLocation locations[BUSTER_TIER0_MAX_CALL_ARGUMENTS];
            AbiCall call = { 0 };
            call.stack_bytes = arguments * 8;
            call.stack_alignment_log2 = BUSTER_ABI_STACK_ALIGNMENT_LOG2;
            for (uint32_t p = 0; p < BUSTER_ABI_RESULT_PARTS; p += 1)
            {
                call.result.registers[p] = BUSTER_ABI_REGISTER_NONE;
            }
            for (uint32_t a = 0; a < arguments; a += 1)
            {
                classes[a] = BUSTER_TYPED_CLASS_I32;
                locations[a] = (AbiLocation){
                    .stack_offset = a * 8,
                    .registers = { BUSTER_ABI_REGISTER_NONE, BUSTER_ABI_REGISTER_NONE },
                    .kind = BUSTER_ABI_LOCATION_STACK,
                };
            }
            Tier0Function function = {
                .call_targets = &target,
                .call_first = &first,
                .call_argument_counts = &arguments,
                .call_variadic = &variadic,
                .calls = &call,
                .argument_locations = locations,
                .argument_classes = classes,
                .call_count = 1,
                .argument_count = arguments,
            };
            for (uint32_t p = 0; p < BUSTER_ABI_RESULT_PARTS; p += 1)
            {
                function.result.registers[p] = BUSTER_ABI_REGISTER_NONE;
            }
            const uint32_t operands = arguments + indirect;
            stream->count = 0;
            // Put the final argument at entry 64 and the call just beyond the block boundary.
            for (uint32_t pad = operands; pad < 65; pad += 1)
            {
                tier0_test_stream_add(stream, BUSTER_TYPED_RETURN, BUSTER_TYPED_CLASS_VOID, 0);
            }
            if (indirect != 0)
            {
                tier0_test_stream_add(stream, BUSTER_TYPED_CONST, BUSTER_TYPED_CLASS_U64, 1);
            }
            for (uint32_t a = 0; a < arguments; a += 1)
            {
                tier0_test_stream_add(stream, BUSTER_TYPED_CONST, BUSTER_TYPED_CLASS_I32, a);
            }
            const uint32_t last = stream->count - 1;
            tier0_test_stream_add(stream, BUSTER_TYPED_CALL, BUSTER_TYPED_CLASS_VOID, 0);
            tier0_test_stream_add(stream, BUSTER_TYPED_RETURN, BUSTER_TYPED_CLASS_VOID, 0);
            function.count = stream->count;
            tier0_test_stream_judge(tally, "wide direct/indirect call across blocks", stream, &function, true, operands > 64, guard, taken);
            stream->classes[last] = BUSTER_TYPED_CLASS_U32;
            tier0_test_stream_judge(tally, "wide call last argument has the wrong class", stream, &function, false, false, guard, taken);
        }
    }
}

// A function of `locals` I64 locals and `calls` calls, call c of (c % 3) I64 arguments in 16-byte stack slots but the
// last, of 64: past 128 of each, the vector path's gathers. Its stream: each local read and discarded, each call but the
// last made of locals' values and its result discarded, and with `wide`, the last call, of 64 values, made at the start of
// a block whose pops then come to more than BUSTER_TIER0_SCAN_POPS (the scalar validator's).
typedef struct Tier0TestLarge Tier0TestLarge;
struct Tier0TestLarge
{
    uint8_t* local_classes;
    uint8_t* local_flags;
    SymbolId* call_targets;
    uint32_t* call_first;
    uint32_t* call_counts;
    uint8_t* call_variadic;
    AbiCall* calls;
    AbiLocation* argument_locations;
    uint8_t* argument_classes;
};

static void tier0_test_scan_large(Tier0TestTally* tally, Tier0TestStream* stream, Arena* arena, uint32_t locals, uint32_t calls, uint64_t* taken)
{
    const uint64_t mark = arena->length;
    Tier0TestLarge large;
    const uint32_t arguments = 3 * calls + 64;
    large.local_classes = BUSTER_ARENA_PUSH_ARRAY(arena, uint8_t, locals);
    large.local_flags = BUSTER_ARENA_PUSH_ARRAY(arena, uint8_t, locals);
    large.call_targets = BUSTER_ARENA_PUSH_ARRAY(arena, SymbolId, calls + 1);
    large.call_first = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, calls + 1);
    large.call_counts = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, calls + 1);
    large.call_variadic = BUSTER_ARENA_PUSH_ARRAY(arena, uint8_t, calls + 1);
    large.calls = BUSTER_ARENA_PUSH_ARRAY(arena, AbiCall, calls + 1);
    large.argument_locations = BUSTER_ARENA_PUSH_ARRAY(arena, AbiLocation, arguments);
    large.argument_classes = BUSTER_ARENA_PUSH_ARRAY(arena, uint8_t, arguments);
    if (tier0_test_expect(tally, large.argument_classes != 0, "validation", "no memory for the large function"))
    {
        memset(large.local_flags, 0, locals);
        memset(large.local_classes, BUSTER_TYPED_CLASS_I64, locals);
        memset(large.call_variadic, 0, calls + 1);
        memset(large.calls, 0, (uint64_t)(calls + 1) * sizeof(AbiCall));
        uint32_t argument = 0;
        for (uint32_t c = 0; c <= calls; c += 1)
        {
            const uint32_t count = c < calls ? c % 3 : 64;
            large.call_targets[c] = 5;
            large.call_first[c] = argument;
            large.call_counts[c] = count;
            large.calls[c].stack_bytes = 16 * count;
            large.calls[c].stack_alignment_log2 = BUSTER_ABI_STACK_ALIGNMENT_LOG2;
            for (uint32_t p = 0; p < BUSTER_ABI_RESULT_PARTS; p += 1)
            {
                large.calls[c].result.registers[p] = BUSTER_ABI_REGISTER_NONE;
            }
            for (uint32_t a = 0; a < count; a += 1)
            {
                large.argument_locations[argument] = (AbiLocation){ .stack_offset = 16 * a, .registers = { BUSTER_ABI_REGISTER_NONE, BUSTER_ABI_REGISTER_NONE },
                                                                    .kind = BUSTER_ABI_LOCATION_STACK };
                large.argument_classes[argument] = BUSTER_TYPED_CLASS_I64;
                argument += 1;
            }
        }
        Tier0Function function;
        memset(&function, 0, sizeof(function));
        function.local_classes = large.local_classes;
        function.local_flags = large.local_flags;
        function.local_count = locals;
        for (uint32_t p = 0; p < BUSTER_ABI_RESULT_PARTS; p += 1)
        {
            function.result.registers[p] = BUSTER_ABI_REGISTER_NONE;
        }
        function.call_targets = large.call_targets;
        function.call_first = large.call_first;
        function.call_argument_counts = large.call_counts;
        function.call_variadic = large.call_variadic;
        function.calls = large.calls;
        function.argument_locations = large.argument_locations;
        function.argument_classes = large.argument_classes;
        function.call_count = calls + 1;
        function.argument_count = argument;
        for (uint32_t wide = 0; wide < 2; wide += 1)
        {
            stream->count = 0;
            for (uint32_t l = 0; l < locals; l += 1)
            {
                tier0_test_stream_add(stream, BUSTER_TYPED_LOCAL, BUSTER_TYPED_CLASS_I64, l);
                tier0_test_stream_add(stream, BUSTER_TYPED_DISCARD, BUSTER_TYPED_CLASS_I64, 0);
            }
            for (uint32_t c = 0; c < calls; c += 1)
            {
                for (uint32_t a = 0; a < c % 3; a += 1)
                {
                    tier0_test_stream_add(stream, BUSTER_TYPED_LOCAL, BUSTER_TYPED_CLASS_I64, (c + a) % locals);
                }
                tier0_test_stream_add(stream, BUSTER_TYPED_CALL, BUSTER_TYPED_CLASS_I64, c);
                tier0_test_stream_add(stream, BUSTER_TYPED_DISCARD, BUSTER_TYPED_CLASS_I64, 0);
            }
            if (wide != 0)
            {
                // 64 values to the next block's start, the call there, and 15 sums after it in the same block.
                while (stream->count % 64 != 0)
                {
                    tier0_test_stream_add(stream, BUSTER_TYPED_RETURN, BUSTER_TYPED_CLASS_VOID, 0);
                }
                for (uint32_t a = 0; a < 64; a += 1)
                {
                    tier0_test_stream_add(stream, BUSTER_TYPED_CONST, BUSTER_TYPED_CLASS_I64, a);
                }
                tier0_test_stream_add(stream, BUSTER_TYPED_CALL, BUSTER_TYPED_CLASS_I64, calls);
                for (uint32_t s = 0; s < 15; s += 1)
                {
                    tier0_test_stream_add(stream, BUSTER_TYPED_CONST, BUSTER_TYPED_CLASS_I64, s);
                    tier0_test_stream_add(stream, BUSTER_TYPED_CONST, BUSTER_TYPED_CLASS_I64, s);
                    tier0_test_stream_add(stream, BUSTER_TYPED_ADD, BUSTER_TYPED_CLASS_I64, 0);
                    tier0_test_stream_add(stream, BUSTER_TYPED_DISCARD, BUSTER_TYPED_CLASS_I64, 0);
                }
                tier0_test_stream_add(stream, BUSTER_TYPED_DISCARD, BUSTER_TYPED_CLASS_I64, 0);
            }
            function.count = stream->count;
            tier0_test_stream_judge(tally, wide != 0 ? "a block that pops more than the vector path's" : "more locals and calls than vpermi2b's 128", stream, &function, true,
                                    wide != 0, 0, taken);
            if (wide == 0)
            {
                // A local past the locals, and a call's argument of another class.
                stream->values[2 * (locals - 1)] = locals;
                tier0_test_stream_judge(tally, "a local past the locals, of more than 128", stream, &function, false, false, 0, taken);
                stream->values[2 * (locals - 1)] = locals - 1;
                large.argument_classes[argument - 65] = BUSTER_TYPED_CLASS_U64;
                tier0_test_stream_judge(tally, "a call's argument of another class, of more than 128 calls", stream, &function, false, false, 0, taken);
                large.argument_classes[argument - 65] = BUSTER_TYPED_CLASS_I64;
                // The 64-argument call's ninth argument in rdi, past the first vector of 8 its arguments are checked in:
                // taken; and its first one in rdi too: no register two arguments take (tier0_scan_arguments' `taken`).
                const AbiLocation in_rdi = {
                    .registers = {
                        BUSTER_ABI_RDI,
                        BUSTER_ABI_REGISTER_NONE,
                    },
                    .kind = BUSTER_ABI_LOCATION_REGISTERS,
                };
                const AbiLocation first_kept = large.argument_locations[argument - 64];
                const AbiLocation ninth_kept = large.argument_locations[argument - 56];
                large.argument_locations[argument - 56] = in_rdi;
                tier0_test_stream_judge(tally, "a call's ninth argument in a register", stream, &function, true, false, 0, taken);
                large.argument_locations[argument - 64] = in_rdi;
                tier0_test_stream_judge(tally, "a call's first and ninth arguments in one register", stream, &function, false, false, 0, taken);
                large.argument_locations[argument - 64] = first_kept;
                large.argument_locations[argument - 56] = ninth_kept;
            }
        }
    }
    arena_pop_to(arena, mark);
}

// The metadata's checks: the tables beside a stream (the locals, the calls, their arguments, the parameters and the
// result), each field changed in turn to each of its edges' values, with a stream built from the tables as they are
// (each local named, each call made of operands of its arguments' classes), so that the stream's own rules hold and the
// tables' decide: on a plain function (the vector path's own checks of them, tier0_scan_tables) and on one with a result
// object (the scalar helpers'), the twins' verdicts the same on every one.
// The asm bodies' rows (#1839) and a volatile local (#3310), which the vector path takes (#3450): a function of a
// volatile I32, two U64 and a volatile U64, whose calls are a body's row of two arguments in rax and r10 (a syscall's
// number and an argument), a callee's of one in rdi, and a row of no argument whose body leaves one result in rax (a
// group of one: its CALL and the SET_LOCAL after it). The stream, after `pairs` pairs of code that move its entries
// across the 64-entry blocks: the first row's CALL of class VOID, the callee's, the group, and the volatile local's
// address. Then each rule's break: tier0_validate_scalar refuses each, and the asm bodies' own check
// (tier0_asm_bodies_valid, whose entries go 64 kinds at a time) where the rule is its own.
static void tier0_test_scan_asm(Tier0TestTally* tally, Tier0TestStream* stream, uint8_t* guard, uint64_t* taken)
{
    static const uint32_t pads[] = { 0, 1, 20, 27, 28, 29, 30, 31, 32, 59, 60, 61, 62, 63, 64, 100 };
    for (uint32_t p = 0; p < BUSTER_ARRAY_LENGTH(pads); p += 1)
    {
        uint8_t local_classes[4] = { BUSTER_TYPED_CLASS_I32, BUSTER_TYPED_CLASS_I32, BUSTER_TYPED_CLASS_U64, BUSTER_TYPED_CLASS_U64 };
        uint8_t local_flags[4] = { 0, BUSTER_TYPED_LOCAL_ADDRESS_TAKEN | BUSTER_TYPED_LOCAL_VOLATILE, 0, BUSTER_TYPED_LOCAL_ADDRESS_TAKEN | BUSTER_TYPED_LOCAL_VOLATILE };
        SymbolId call_targets[3] = { BUSTER_TIER0_CALL_ASM_TARGET, 5, BUSTER_TIER0_CALL_ASM_TARGET };
        const uint32_t call_first[3] = { 0, 2, 3 };
        const uint32_t call_counts[3] = { 2, 1, 0 };
        uint8_t call_variadic[3] = { 0, 0, 0 };
        uint32_t call_asm[3] = { 1, 0, 2 };
        AbiCall calls[3];
        memset(calls, 0, sizeof(calls));
        for (uint32_t c = 0; c < 3; c += 1)
        {
            calls[c].stack_alignment_log2 = BUSTER_ABI_STACK_ALIGNMENT_LOG2;
            for (uint32_t part = 0; part < BUSTER_ABI_RESULT_PARTS; part += 1)
            {
                calls[c].result.registers[part] = BUSTER_ABI_REGISTER_NONE;
            }
        }
        AbiLocation argument_locations[3] = {
            { .registers = { X86_REGISTER_RAX, BUSTER_ABI_REGISTER_NONE }, .kind = BUSTER_ABI_LOCATION_REGISTERS },
            { .registers = { X86_REGISTER_R10, BUSTER_ABI_REGISTER_NONE }, .kind = BUSTER_ABI_LOCATION_REGISTERS },
            { .registers = { BUSTER_ABI_RDI, BUSTER_ABI_REGISTER_NONE }, .kind = BUSTER_ABI_LOCATION_REGISTERS },
        };
        uint8_t argument_classes[3] = { BUSTER_TYPED_CLASS_U64, BUSTER_TYPED_CLASS_U64, BUSTER_TYPED_CLASS_I32 };
        X86Instruction record;
        memset(&record, 0, sizeof(record));
        Tier0AsmBody bodies[2] = {
            {
                .records = &record,
                .count = 1,
                .block = BUSTER_TIER0_ASM_NO_BLOCK,
                .touched = 1u << X86_REGISTER_RAX | 1u << X86_REGISTER_RCX | 1u << X86_REGISTER_R11,
            },
            {
                .records = &record,
                .count = 1,
                .block = BUSTER_TIER0_ASM_NO_BLOCK,
                .touched = 1u << X86_REGISTER_RAX,
                .result = X86_REGISTER_RAX + 1,
                .result_registers = 1u << X86_REGISTER_RAX,
                .result_wide = 1u << X86_REGISTER_RAX,
            },
        };
        stream->count = 0;
        tier0_test_stream_pad(stream, pads[p]);
        tier0_test_stream_add(stream, BUSTER_TYPED_CONST, BUSTER_TYPED_CLASS_U64, 0);
        tier0_test_stream_add(stream, BUSTER_TYPED_CONST, BUSTER_TYPED_CLASS_U64, 0);
        const uint32_t row = tier0_test_stream_add(stream, BUSTER_TYPED_CALL, BUSTER_TYPED_CLASS_VOID, 0);
        tier0_test_stream_add(stream, BUSTER_TYPED_CONST, BUSTER_TYPED_CLASS_I32, 0);
        tier0_test_stream_add(stream, BUSTER_TYPED_CALL, BUSTER_TYPED_CLASS_I64, 1);
        tier0_test_stream_add(stream, BUSTER_TYPED_DISCARD, BUSTER_TYPED_CLASS_I64, 0);
        const uint32_t group = tier0_test_stream_add(stream, BUSTER_TYPED_CALL, BUSTER_TYPED_CLASS_U64, 2);
        const uint32_t output = tier0_test_stream_add(stream, BUSTER_TYPED_SET_LOCAL, BUSTER_TYPED_CLASS_U64, 2);
        tier0_test_stream_add(stream, BUSTER_TYPED_LOCAL_ADDRESS, BUSTER_TYPED_CLASS_U64, 1);
        tier0_test_stream_add(stream, BUSTER_TYPED_DISCARD, BUSTER_TYPED_CLASS_U64, 0);
        const uint32_t jump = tier0_test_stream_add(stream, BUSTER_TYPED_JUMP, BUSTER_TYPED_CLASS_VOID, stream->count + 1);
        tier0_test_stream_add(stream, BUSTER_TYPED_RETURN, BUSTER_TYPED_CLASS_VOID, 0);
        Tier0TestScan scan;
        tier0_test_scan_function(&scan, stream->count, false);
        Tier0Function* function = &scan.function;
        function->local_classes = local_classes;
        function->local_flags = local_flags;
        function->local_sizes = 0;
        function->local_alignments = 0;
        function->local_count = 4;
        function->call_targets = call_targets;
        function->call_first = call_first;
        function->call_argument_counts = call_counts;
        function->call_variadic = call_variadic;
        function->calls = calls;
        function->argument_locations = argument_locations;
        function->argument_classes = argument_classes;
        function->call_result_objects = 0;
        function->call_count = 3;
        function->argument_count = 3;
        function->call_asm = call_asm;
        function->asm_bodies = bodies;
        function->asm_body_count = 2;
        // The stream's own columns, for the bodies' check below (the twins' judge takes them from the stream).
        function->kinds = stream->kinds;
        function->classes = stream->classes;
        function->values = stream->values;
        uint8_t* edge = p % 2 == 0 ? guard : 0;
        tier0_test_stream_judge(tally, "asm rows and a volatile local", stream, function, true, false, edge, taken);
        tier0_test_expect(tally, tier0_asm_bodies_valid(function), "validation", "asm rows after %u pairs: the bodies' check refuses them", pads[p]);
        // The first row's second argument in each register: any general one but rsp and rax, which its first takes.
        for (uint32_t reg = 0; reg <= 16; reg += 1)
        {
            argument_locations[1].registers[0] = (uint8_t)reg;
            const bool valid = reg < 16 && reg != X86_REGISTER_RSP && reg != X86_REGISTER_RAX;
            tier0_test_stream_judge(tally, "an asm row's argument in each general register", stream, function, valid, false, edge, taken);
        }
        // And in each vector register as an F64: xmm0 to xmm15.
        argument_classes[1] = BUSTER_TYPED_CLASS_F64;
        stream->classes[row - 1] = BUSTER_TYPED_CLASS_F64;
        for (uint32_t reg = 0; reg <= 16; reg += 1)
        {
            argument_locations[1].registers[0] = (uint8_t)(BUSTER_ABI_REGISTER_VECTOR | reg);
            tier0_test_stream_judge(tally, "an asm row's argument in each vector register", stream, function, reg < 16, false, edge, taken);
        }
        argument_locations[1].registers[0] = X86_REGISTER_R10;
        tier0_test_stream_judge(tally, "an asm row's F64 in a general register", stream, function, false, false, edge, taken);
        argument_classes[1] = BUSTER_TYPED_CLASS_U64;
        stream->classes[row - 1] = BUSTER_TYPED_CLASS_U64;
        // A callee's row keeps the argument registers alone.
        argument_locations[2].registers[0] = X86_REGISTER_RAX;
        tier0_test_stream_judge(tally, "a callee's argument in rax", stream, function, false, false, edge, taken);
        argument_locations[2].registers[0] = BUSTER_ABI_RDI;
        // The rows' own rules: a row's class (VOID, or I32 for an asm goto's exit), its target, no variadic one, a body
        // within the bodies, its registers; each the asm bodies' check's.
        stream->classes[row] = BUSTER_TYPED_CLASS_I64;
        tier0_test_expect(tally, !tier0_asm_bodies_valid(function), "validation", "asm rows after %u pairs: a row of class I64 without a result is taken", pads[p]);
        stream->classes[row] = BUSTER_TYPED_CLASS_VOID;
        call_variadic[0] = 1;
        tier0_test_stream_judge(tally, "a variadic asm row", stream, function, false, false, edge, taken);
        call_variadic[0] = 0;
        call_targets[0] = 5;
        tier0_test_stream_judge(tally, "an asm row with a callee's target", stream, function, false, false, edge, taken);
        call_targets[0] = BUSTER_TIER0_CALL_ASM_TARGET;
        call_asm[1] = 1;
        tier0_test_stream_judge(tally, "a callee's row with a body", stream, function, false, false, edge, taken);
        call_asm[1] = 0;
        call_asm[0] = 3;
        tier0_test_stream_judge(tally, "a row of a body past the bodies", stream, function, false, false, edge, taken);
        call_asm[0] = 1;
        bodies[0].touched |= 1u << X86_REGISTER_RSP;
        tier0_test_stream_judge(tally, "a body that touches rsp", stream, function, false, false, edge, taken);
        bodies[0].touched &= ~(1u << X86_REGISTER_RSP);
        // The group's: its output a local of its class that is no volatile one, and no branch into it.
        stream->values[output] = 3;
        tier0_test_stream_judge(tally, "an asm result into a volatile local", stream, function, false, false, edge, taken);
        stream->values[output] = 2;
        stream->classes[group] = BUSTER_TYPED_CLASS_U32;
        stream->classes[output] = BUSTER_TYPED_CLASS_U32;
        tier0_test_stream_judge(tally, "an asm result of four bytes in a register of eight", stream, function, false, false, edge, taken);
        stream->classes[group] = BUSTER_TYPED_CLASS_U64;
        stream->classes[output] = BUSTER_TYPED_CLASS_U64;
        stream->values[jump] = output;
        tier0_test_stream_judge(tally, "a jump into an asm result's group", stream, function, false, false, edge, taken);
        tier0_test_expect(tally, !tier0_asm_bodies_valid(function), "validation", "asm rows after %u pairs: a jump into a result's group is taken", pads[p]);
        stream->values[jump] = jump + 1;
        // A volatile local without its address taken.
        local_flags[3] = BUSTER_TYPED_LOCAL_VOLATILE;
        tier0_test_stream_judge(tally, "a volatile local without its address taken", stream, function, false, false, edge, taken);
        local_flags[3] = BUSTER_TYPED_LOCAL_ADDRESS_TAKEN | BUSTER_TYPED_LOCAL_VOLATILE;
        tier0_test_stream_judge(tally, "asm rows and a volatile local, restored", stream, function, true, false, edge, taken);
        // With the aggregates' sizes among the tables (#3450), which the arguments' own loop reads: the rows as they are,
        // the callee's argument an aggregate of 8 bytes in rdi (its class its address's), and an asm row's, which no
        // body takes.
        uint32_t argument_sizes[3] = { 0, 0, 0 };
        function->argument_sizes = argument_sizes;
        tier0_test_stream_judge(tally, "asm rows beside the aggregates' sizes", stream, function, true, false, edge, taken);
        argument_sizes[2] = 8;
        argument_classes[2] = BUSTER_TYPED_CLASS_U64;
        stream->classes[row + 1] = BUSTER_TYPED_CLASS_U64;
        tier0_test_stream_judge(tally, "a callee's aggregate argument beside asm rows", stream, function, true, false, edge, taken);
        argument_sizes[2] = 0;
        argument_classes[2] = BUSTER_TYPED_CLASS_I32;
        stream->classes[row + 1] = BUSTER_TYPED_CLASS_I32;
        argument_sizes[1] = 8;
        tier0_test_stream_judge(tally, "an asm row's aggregate argument", stream, function, false, false, edge, taken);
        argument_sizes[1] = 0;
        // In an asm row's registers an aggregate argument's second register counts as taken only for an aggregate.
        argument_locations[1].registers[1] = X86_REGISTER_RAX;
        tier0_test_stream_judge(tally, "an asm row's value with a second register, its first argument's", stream, function, true, false, edge, taken);
        argument_locations[1].registers[1] = BUSTER_ABI_REGISTER_NONE;
        // The AVX-512 OpenCL convention's calls: a callee's row, one of the function's conventions; no asm body's row.
        uint32_t conventions[3] = { 0, 1, 0 };
        function->call_avx512_ocl = conventions;
        function->call_avx512_ocl_count = 1;
        tier0_test_stream_judge(tally, "a callee's row by the AVX-512 OpenCL convention", stream, function, true, false, edge, taken);
        conventions[1] = 2;
        tier0_test_stream_judge(tally, "a row by a convention past the function's", stream, function, false, false, edge, taken);
        conventions[1] = 0;
        conventions[0] = 1;
        tier0_test_stream_judge(tally, "an asm row by the AVX-512 OpenCL convention", stream, function, false, false, edge, taken);
        function->call_avx512_ocl = 0;
        function->call_avx512_ocl_count = 0;
        function->argument_sizes = 0;
        tier0_test_stream_judge(tally, "asm rows and a volatile local, restored again", stream, function, true, false, edge, taken);
    }
}

typedef struct Tier0TestMeta Tier0TestMeta;
struct Tier0TestMeta
{
    uint8_t local_classes[BUSTER_TIER0_TEST_SCAN_LOCALS];
    uint8_t local_flags[BUSTER_TIER0_TEST_SCAN_LOCALS];
    uint32_t local_sizes[BUSTER_TIER0_TEST_SCAN_LOCALS];
    uint8_t local_alignments[BUSTER_TIER0_TEST_SCAN_LOCALS];
    SymbolId call_targets[BUSTER_TIER0_TEST_SCAN_CALLS];
    uint32_t call_first[BUSTER_TIER0_TEST_SCAN_CALLS];
    uint32_t call_counts[BUSTER_TIER0_TEST_SCAN_CALLS];
    uint8_t call_variadic[BUSTER_TIER0_TEST_SCAN_CALLS];
    uint32_t call_objects[BUSTER_TIER0_TEST_SCAN_CALLS];
    AbiCall calls[BUSTER_TIER0_TEST_SCAN_CALLS];
    AbiLocation argument_locations[BUSTER_TIER0_TEST_SCAN_ARGUMENTS];
    uint8_t argument_classes[BUSTER_TIER0_TEST_SCAN_ARGUMENTS];
    uint32_t argument_sizes[BUSTER_TIER0_TEST_SCAN_ARGUMENTS];
    // A third place for the twins that count a third parameter (field 20).
    AbiLocation parameters[3];
    AbiCall incoming;
    uint8_t kinds[64];
    uint8_t classes[64];
    uint64_t values[64];
    Tier0Function function;
};

// The base tables: the fixture's locals, locals 0 and 1 parameters (an I32 in rdi, a U64 on the stack), call 0's arguments
// in rdi and rsi, call 3's in xmm0; and with `objects`, call 4's result through its hidden pointer into local 3. A
// third parameter's place, the stack's next slot, is there for the twins that count three.
static void tier0_test_meta_base(Tier0TestMeta* meta, bool objects)
{
    memcpy(meta->local_classes, tier0_test_scan_local_classes, sizeof(meta->local_classes));
    memcpy(meta->local_flags, tier0_test_scan_local_flags, sizeof(meta->local_flags));
    memcpy(meta->local_sizes, tier0_test_scan_local_sizes, sizeof(meta->local_sizes));
    memcpy(meta->local_alignments, tier0_test_scan_local_alignments, sizeof(meta->local_alignments));
    memcpy(meta->call_targets, tier0_test_scan_call_targets, sizeof(meta->call_targets));
    memcpy(meta->call_first, tier0_test_scan_call_first, sizeof(meta->call_first));
    memcpy(meta->call_counts, tier0_test_scan_call_counts, sizeof(meta->call_counts));
    memcpy(meta->call_variadic, tier0_test_scan_call_variadic, sizeof(meta->call_variadic));
    memcpy(meta->call_objects, tier0_test_scan_call_objects, sizeof(meta->call_objects));
    memcpy(meta->argument_classes, tier0_test_scan_argument_classes, sizeof(meta->argument_classes));
    Tier0TestScan scan;
    tier0_test_scan_function(&scan, 0, true);
    memcpy(meta->calls, scan.calls, sizeof(meta->calls));
    memcpy(meta->argument_locations, scan.argument_locations, sizeof(meta->argument_locations));
    if (!objects)
    {
        meta->calls[4].result.kind = BUSTER_ABI_RESULT_IGNORE;
    }
    meta->argument_locations[0] = (AbiLocation){ .registers = { BUSTER_ABI_RDI, BUSTER_ABI_REGISTER_NONE }, .kind = BUSTER_ABI_LOCATION_REGISTERS };
    meta->argument_locations[1] = (AbiLocation){ .registers = { BUSTER_ABI_RSI, BUSTER_ABI_REGISTER_NONE }, .kind = BUSTER_ABI_LOCATION_REGISTERS };
    meta->argument_locations[3] = (AbiLocation){ .registers = { BUSTER_ABI_REGISTER_VECTOR | 0, BUSTER_ABI_REGISTER_NONE }, .kind = BUSTER_ABI_LOCATION_REGISTERS };
    meta->parameters[0] = (AbiLocation){ .registers = { BUSTER_ABI_RDI, BUSTER_ABI_REGISTER_NONE }, .kind = BUSTER_ABI_LOCATION_REGISTERS };
    meta->parameters[1] = (AbiLocation){ .stack_offset = 0, .registers = { BUSTER_ABI_REGISTER_NONE, BUSTER_ABI_REGISTER_NONE }, .kind = BUSTER_ABI_LOCATION_STACK };
    meta->parameters[2] = (AbiLocation){ .stack_offset = 8, .registers = { BUSTER_ABI_REGISTER_NONE, BUSTER_ABI_REGISTER_NONE }, .kind = BUSTER_ABI_LOCATION_STACK };
    Tier0Function* function = &meta->function;
    *function = scan.function;
    function->kinds = meta->kinds;
    function->classes = meta->classes;
    function->values = meta->values;
    function->local_classes = meta->local_classes;
    function->local_flags = meta->local_flags;
    function->local_sizes = meta->local_sizes;
    function->local_alignments = meta->local_alignments;
    function->parameter_count = 2;
    function->parameters = meta->parameters;
    function->call_targets = meta->call_targets;
    function->call_first = meta->call_first;
    function->call_argument_counts = meta->call_counts;
    function->call_variadic = meta->call_variadic;
    function->calls = meta->calls;
    function->argument_locations = meta->argument_locations;
    function->argument_classes = meta->argument_classes;
    function->call_result_objects = objects ? meta->call_objects : 0;
    function->label_count = 0;
    function->label_entries = 0;
}

// A stream over the tables as they are: each local's value (or address, where it is taken), each call of operands of its
// arguments' classes (an indirect one's callee first), its result discarded, then the return.
static void tier0_test_meta_stream(Tier0TestMeta* meta)
{
    Tier0TestStream stream = { .kinds = meta->kinds, .classes = meta->classes, .values = meta->values, .count = 0, .capacity = 64 };
    const Tier0Function* function = &meta->function;
    for (uint32_t l = 0; l < BUSTER_TIER0_TEST_SCAN_LOCALS; l += 1)
    {
        const uint32_t class = meta->local_classes[l];
        if ((meta->local_flags[l] & BUSTER_TYPED_LOCAL_ADDRESS_TAKEN) != 0)
        {
            tier0_test_stream_add(&stream, BUSTER_TYPED_LOCAL_ADDRESS, BUSTER_TYPED_CLASS_U64, l);
            tier0_test_stream_add(&stream, BUSTER_TYPED_DISCARD, BUSTER_TYPED_CLASS_U64, 0);
        }
        else if (class != BUSTER_TYPED_CLASS_VOID && class < BUSTER_TYPED_CLASS_VECTOR)
        {
            tier0_test_stream_add(&stream, BUSTER_TYPED_LOCAL, class, l);
            tier0_test_stream_add(&stream, BUSTER_TYPED_DISCARD, class, 0);
        }
    }
    for (uint32_t c = 0; c < BUSTER_TIER0_TEST_SCAN_CALLS; c += 1)
    {
        if (meta->call_targets[c] == 0)
        {
            tier0_test_stream_add(&stream, BUSTER_TYPED_CONST, BUSTER_TYPED_CLASS_U64, 0);
        }
        const uint32_t first = meta->call_first[c];
        for (uint32_t a = 0; a < meta->call_counts[c] && a < 4 && first + a < BUSTER_TIER0_TEST_SCAN_ARGUMENTS; a += 1)
        {
            const uint32_t class = meta->argument_classes[first + a];
            tier0_test_stream_add(&stream, BUSTER_TYPED_CONST, class != 0 && class < BUSTER_TYPED_CLASS_VECTOR ? class : BUSTER_TYPED_CLASS_I32, 0);
        }
        const bool object = function->call_result_objects != 0 && meta->call_objects[c] != 0;
        const bool x87 = meta->calls[c].result.kind == BUSTER_ABI_RESULT_REGISTERS && meta->calls[c].result.registers[0] == BUSTER_ABI_REGISTER_X87;
        const uint32_t result = object ? BUSTER_TYPED_CLASS_VOID : x87 ? BUSTER_TYPED_CLASS_F80 : BUSTER_TYPED_CLASS_I64;
        tier0_test_stream_add(&stream, BUSTER_TYPED_CALL, result, c);
        if (result != BUSTER_TYPED_CLASS_VOID)
        {
            tier0_test_stream_add(&stream, BUSTER_TYPED_DISCARD, result, 0);
        }
    }
    // A function returning an aggregate leaves rax an address at its RETURN.
    if (function->result_size != 0 || function->result.kind == BUSTER_ABI_RESULT_MEMORY)
    {
        tier0_test_stream_add(&stream, BUSTER_TYPED_CONST, BUSTER_TYPED_CLASS_U64, 0);
        tier0_test_stream_add(&stream, BUSTER_TYPED_RETURN, BUSTER_TYPED_CLASS_U64, 0);
    }
    else if (function->result.kind == BUSTER_ABI_RESULT_REGISTERS && function->result.registers[0] == BUSTER_ABI_REGISTER_X87)
    {
        // And one whose result is in st0 returns a long double's value.
        tier0_test_stream_add(&stream, BUSTER_TYPED_CONST, BUSTER_TYPED_CLASS_F80, 0);
        tier0_test_stream_add(&stream, BUSTER_TYPED_RETURN, BUSTER_TYPED_CLASS_F80, 0);
    }
    else
    {
        tier0_test_stream_add(&stream, BUSTER_TYPED_RETURN, BUSTER_TYPED_CLASS_VOID, 0);
    }
    meta->function.count = stream.count;
}

// The twins on the tables with field `field` (and its subscript) at `value`, from the base ones. Returns whether the
// scalar validator took them.
static bool tier0_test_meta_check(Tier0TestTally* tally, bool objects, uint32_t field, uint32_t at, uint64_t value, uint64_t* taken)
{
    Tier0TestMeta meta;
    tier0_test_meta_base(&meta, objects);
    switch (field)
    {
    case 0: meta.local_classes[at] = (uint8_t)value; break;
    case 1: meta.local_flags[at] = (uint8_t)value; break;
    case 2: meta.local_sizes[at] = (uint32_t)value; break;
    case 3: meta.local_alignments[at] = (uint8_t)value; break;
    case 4: meta.call_targets[at] = (SymbolId)value; break;
    case 5: meta.call_first[at] = (uint32_t)value; break;
    case 6: meta.call_counts[at] = (uint32_t)value; break;
    case 7: meta.calls[at].stack_bytes = (uint32_t)value; break;
    case 8: meta.calls[at].stack_alignment_log2 = (uint8_t)value; break;
    case 9: meta.calls[at].result.kind = (uint8_t)value; break;
    case 10: meta.calls[at].result.registers[0] = (uint8_t)value; break;
    case 11: meta.argument_locations[at].kind = (uint8_t)value; break;
    case 12: meta.argument_locations[at].registers[0] = (uint8_t)value; break;
    case 13: meta.argument_locations[at].stack_offset = (uint32_t)value; break;
    case 14: meta.argument_classes[at] = (uint8_t)value; break;
    case 15: meta.parameters[at].kind = (uint8_t)value; break;
    case 16: meta.parameters[at].registers[0] = (uint8_t)value; break;
    case 17: meta.parameters[at].stack_offset = (uint32_t)value; break;
    case 18: meta.function.result.kind = (uint8_t)value; break;
    case 19: meta.function.result.registers[0] = (uint8_t)value; break;
    case 20: meta.function.parameter_count = (uint32_t)value; break;
    case 21: meta.function.x87_constant_count = (uint32_t)value; meta.function.x87_constants = at != 0 ? tier0_test_scan_x87_constants : 0; break;
    case 22: meta.calls[at].result.part_bytes = (uint8_t)value; break;
    case 23: meta.function.stack_protector = (uint8_t)value; meta.function.stack_check_fail = at; break;
    case 24: meta.function.context_call_registers = (uint16_t)value; break;
    case 25: meta.function.preserve_general = (uint16_t)value; break;
    case 26: meta.function.vector_bytes = (uint8_t)value; break;
    case 27: meta.argument_locations[at].flags = (uint8_t)value; break;
    case 28: meta.argument_locations[at].registers[1] = (uint8_t)value; break;
    case 29: meta.parameters[at].flags = (uint8_t)value; break;
    case 30: meta.parameters[at].registers[1] = (uint8_t)value; break;
    case 31: meta.function.preserve_vectors = (uint32_t)value; meta.function.preserve_vector_bytes = (uint8_t)at; break;
    case 32: meta.function.preserve_mask_bytes = (uint8_t)value; break;
    default: meta.function.interrupt = (uint8_t)value; break;
    }
    tier0_test_meta_stream(&meta);
    const bool vector = tier0_validate_accepts(&meta.function);
    const Tier0Check scalar = tier0_validate_scalar(&meta.function);
    taken[0] += vector ? 1 : 0;
    taken[1] += scalar.error == TIER0_OK ? 1 : 0;
    tier0_test_expect(tally, vector == (scalar.error == TIER0_OK), "validation", "metadata (%s) field %u [%u] = %" PRIu64 ": the vector path %s, the scalar validator %s (%s at %u)",
                      objects ? "with an object" : "plain", field, at, value, vector ? "takes it" : "leaves it", scalar.error == TIER0_OK ? "takes it" : "refuses it",
                      scalar.rule != 0 ? scalar.rule : "", scalar.node);
    return scalar.error == TIER0_OK;
}

static void tier0_test_scan_metadata(Tier0TestTally* tally, uint64_t* taken)
{
    static const uint64_t sizes[] = { 0, 1, 2, 3, 4, 7, 8, 15, 16, 17, 1u << 20, 1u << 30, 0xffffffffu };
    static const uint64_t alignments[] = { 0, 2, 4, 5, 12, 30, 31, 63, 64 };
    static const uint64_t registers[] = { BUSTER_ABI_RDI, BUSTER_ABI_RSI, BUSTER_ABI_RDX, BUSTER_ABI_RAX, 10, 15, 16, BUSTER_ABI_REGISTER_VECTOR | 0, BUSTER_ABI_REGISTER_VECTOR | 7,
                                          BUSTER_ABI_REGISTER_VECTOR | 8, BUSTER_ABI_REGISTER_VECTOR | 16, BUSTER_ABI_REGISTER_X87, BUSTER_ABI_REGISTER_NONE };
    static const uint64_t offsets[] = { 0, 4, 8, 12, 16, 24, 32, 1u << 31 };
    for (uint32_t objects = 0; objects < 2; objects += 1)
    {
        // The base tables, local 0's class as it is: valid, which the vector path must take too.
        tier0_test_expect(tally, tier0_test_meta_check(tally, objects != 0, 0, 0, BUSTER_TYPED_CLASS_I32, taken), "validation", "metadata (%s): the base tables are refused",
                          objects != 0 ? "with an object" : "plain");
        tier0_test_expect(tally, tier0_test_meta_check(tally, objects != 0, 1, 1, BUSTER_TYPED_LOCAL_ADDRESS_TAKEN | BUSTER_TYPED_LOCAL_VOLATILE, taken), "validation",
                          "metadata (%s): a volatile local with its address taken is refused", objects != 0 ? "with an object" : "plain");
        for (uint32_t l = 0; l < BUSTER_TIER0_TEST_SCAN_LOCALS; l += 1)
        {
            for (uint64_t v = 0; v < BUSTER_TYPED_CLASS_LIMIT + 2; v += 1)
            {
                tier0_test_meta_check(tally, objects != 0, 0, l, v, taken);
                tier0_test_meta_check(tally, objects != 0, 1, l, v < 16 ? v : v == 16 ? 0x10 : 0x80, taken);
            }
            // A volatile local (#3310) with each of the other flags: valid with its address taken.
            for (uint64_t v = 1; v < 16; v += 1)
            {
                tier0_test_meta_check(tally, objects != 0, 1, l, BUSTER_TYPED_LOCAL_VOLATILE | v, taken);
            }
            for (uint32_t v = 0; v < BUSTER_ARRAY_LENGTH(sizes); v += 1)
            {
                tier0_test_meta_check(tally, objects != 0, 2, l, sizes[v], taken);
            }
            for (uint32_t v = 0; v < BUSTER_ARRAY_LENGTH(alignments); v += 1)
            {
                tier0_test_meta_check(tally, objects != 0, 3, l, alignments[v], taken);
            }
        }
        for (uint32_t c = 0; c < BUSTER_TIER0_TEST_SCAN_CALLS; c += 1)
        {
            for (uint64_t v = 0; v < 6; v += 1)
            {
                tier0_test_meta_check(tally, objects != 0, 4, c, v, taken);
                tier0_test_meta_check(tally, objects != 0, 5, c, v, taken);
            }
            static const uint64_t counts[] = { 0, 1, 2, 3, 4, 5, 64, 65 };
            for (uint32_t v = 0; v < BUSTER_ARRAY_LENGTH(counts); v += 1)
            {
                tier0_test_meta_check(tally, objects != 0, 6, c, counts[v], taken);
            }
            static const uint64_t bytes[] = { 0, 8, 15, 16, 24, 32, 1u << 31 };
            for (uint32_t v = 0; v < BUSTER_ARRAY_LENGTH(bytes); v += 1)
            {
                tier0_test_meta_check(tally, objects != 0, 7, c, bytes[v], taken);
            }
            static const uint64_t log2s[] = { 0, 4, 30, 31 };
            for (uint32_t v = 0; v < BUSTER_ARRAY_LENGTH(log2s); v += 1)
            {
                tier0_test_meta_check(tally, objects != 0, 8, c, log2s[v], taken);
            }
            for (uint64_t v = 0; v < 4; v += 1)
            {
                tier0_test_meta_check(tally, objects != 0, 9, c, v, taken);
                tier0_test_meta_check(tally, objects != 0, 22, c, v * 8, taken);
            }
            for (uint32_t v = 0; v < BUSTER_ARRAY_LENGTH(registers); v += 1)
            {
                tier0_test_meta_check(tally, objects != 0, 10, c, registers[v], taken);
            }
        }
        for (uint32_t a = 0; a < BUSTER_TIER0_TEST_SCAN_ARGUMENTS; a += 1)
        {
            for (uint64_t v = 0; v < 5; v += 1)
            {
                tier0_test_meta_check(tally, objects != 0, 11, a, v, taken);
            }
            for (uint32_t v = 0; v < BUSTER_ARRAY_LENGTH(registers); v += 1)
            {
                tier0_test_meta_check(tally, objects != 0, 12, a, registers[v], taken);
            }
            for (uint32_t v = 0; v < BUSTER_ARRAY_LENGTH(offsets); v += 1)
            {
                tier0_test_meta_check(tally, objects != 0, 13, a, offsets[v], taken);
            }
            for (uint64_t v = 0; v < BUSTER_TYPED_CLASS_LIMIT + 1; v += 1)
            {
                tier0_test_meta_check(tally, objects != 0, 14, a, v, taken);
            }
        }
        for (uint32_t p = 0; p < 2; p += 1)
        {
            for (uint64_t v = 0; v < 5; v += 1)
            {
                tier0_test_meta_check(tally, objects != 0, 15, p, v, taken);
            }
            for (uint32_t v = 0; v < BUSTER_ARRAY_LENGTH(registers); v += 1)
            {
                tier0_test_meta_check(tally, objects != 0, 16, p, registers[v], taken);
            }
            for (uint32_t v = 0; v < BUSTER_ARRAY_LENGTH(offsets); v += 1)
            {
                tier0_test_meta_check(tally, objects != 0, 17, p, offsets[v], taken);
            }
        }
        for (uint64_t v = 0; v < 4; v += 1)
        {
            tier0_test_meta_check(tally, objects != 0, 18, 0, v, taken);
            tier0_test_meta_check(tally, objects != 0, 20, 0, v, taken);
            tier0_test_meta_check(tally, objects != 0, 21, v & 1, v / 2, taken);
        }
        for (uint32_t v = 0; v < BUSTER_ARRAY_LENGTH(registers); v += 1)
        {
            tier0_test_meta_check(tally, objects != 0, 19, 0, registers[v], taken);
        }
        // The frame's own fields: a guard with and without its report's symbol, the registers a call keeps and the
        // ones the frame preserves, the vectors' transport.
        for (uint64_t v = 0; v < 4; v += 1)
        {
            tier0_test_meta_check(tally, objects != 0, 23, 0, v, taken);
            tier0_test_meta_check(tally, objects != 0, 23, 5, v, taken);
        }
        static const uint64_t kept[] = { 0, 1u << X86_REGISTER_R12, 1u << X86_REGISTER_R13, 1u << X86_REGISTER_R14, 1u << X86_REGISTER_R15, 1u << X86_REGISTER_RDI, 0x7000 };
        for (uint32_t v = 0; v < BUSTER_ARRAY_LENGTH(kept); v += 1)
        {
            tier0_test_meta_check(tally, objects != 0, 24, 0, kept[v], taken);
            tier0_test_meta_check(tally, objects != 0, 25, 0, kept[v], taken);
        }
        // What the frame preserves beyond general registers, each alone: vector registers (none, xmm0, xmm0 to xmm15,
        // zmm16) with each width, the mask registers' bytes, and an interrupt's kind, which preserves.
        static const uint64_t kept_vectors[] = { 0, 1, 0xffff, 0x10000 };
        static const uint32_t kept_widths[] = { 0, 8, 16, 32, 64 };
        for (uint32_t v = 0; v < BUSTER_ARRAY_LENGTH(kept_vectors) * BUSTER_ARRAY_LENGTH(kept_widths); v += 1)
        {
            tier0_test_meta_check(tally, objects != 0, 31, kept_widths[v / BUSTER_ARRAY_LENGTH(kept_vectors)], kept_vectors[v % BUSTER_ARRAY_LENGTH(kept_vectors)], taken);
        }
        for (uint64_t v = 0; v < 10; v += 1)
        {
            tier0_test_meta_check(tally, objects != 0, 32, 0, v, taken);
        }
        for (uint64_t v = 0; v < 4; v += 1)
        {
            tier0_test_meta_check(tally, objects != 0, 33, 0, v, taken);
        }
        static const uint64_t transports[] = { 0, 8, 16, 24, 32, 64, 128 };
        for (uint32_t v = 0; v < BUSTER_ARRAY_LENGTH(transports); v += 1)
        {
            tier0_test_meta_check(tally, objects != 0, 26, 0, transports[v], taken);
        }
        // A location's flags and its second register, of each argument and parameter.
        static const uint64_t flags[] = { 0, 1, 2, 3, 4, 8, 0x10, 0x20, 0x40, 0x80, 0x84, 0x88, 0x90, 0xff };
        for (uint32_t v = 0; v < BUSTER_ARRAY_LENGTH(flags); v += 1)
        {
            for (uint32_t a = 0; a < BUSTER_TIER0_TEST_SCAN_ARGUMENTS; a += 1)
            {
                tier0_test_meta_check(tally, objects != 0, 27, a, flags[v], taken);
            }
            tier0_test_meta_check(tally, objects != 0, 29, 0, flags[v], taken);
            tier0_test_meta_check(tally, objects != 0, 29, 1, flags[v], taken);
        }
        for (uint32_t v = 0; v < BUSTER_ARRAY_LENGTH(registers); v += 1)
        {
            for (uint32_t a = 0; a < BUSTER_TIER0_TEST_SCAN_ARGUMENTS; a += 1)
            {
                tier0_test_meta_check(tally, objects != 0, 28, a, registers[v], taken);
            }
            tier0_test_meta_check(tally, objects != 0, 30, 0, registers[v], taken);
            tier0_test_meta_check(tally, objects != 0, 30, 1, registers[v], taken);
        }
    }
}

// The twins on prepared tables: the vector path takes nothing the scalar validator refuses, and where the tables are of
// what the vector tables decide (`decided`: every table but an aggregate's location with flags or of a kind past the
// stack's, and a result object's parts in registers with flags or of other bytes than eightbytes', long doubles' and
// vectors'), it takes what the scalar validator takes. Returns whether the scalar validator took them.
static bool tier0_test_meta_judge(Tier0TestTally* tally, Tier0TestMeta* meta, bool decided, uint64_t* taken, const char* what, uint64_t first, uint64_t second)
{
    tier0_test_meta_stream(meta);
    const bool vector = tier0_validate_accepts(&meta->function);
    const Tier0Check scalar = tier0_validate_scalar(&meta->function);
    const bool valid = scalar.error == TIER0_OK;
    taken[0] += vector ? 1 : 0;
    taken[1] += valid ? 1 : 0;
    tier0_test_expect(tally, !vector || valid, "validation", "records: %s (%#" PRIx64 ", %#" PRIx64 "): the vector path takes what the scalar validator refuses (%s at %u)", what, first, second,
                      scalar.rule != 0 ? scalar.rule : "", scalar.node);
    tier0_test_expect(tally, !decided || vector || !valid, "validation", "records: %s (%#" PRIx64 ", %#" PRIx64 "): the vector path leaves what the scalar validator takes", what, first, second);
    return valid;
}

// A location's qword, for a failure's line.
static uint64_t tier0_test_location_bits(AbiLocation location)
{
    uint64_t bits = 0;
    memcpy(&bits, &location, sizeof(bits));
    return bits;
}

// The aggregates' tables (#3450), which the vector tables decide 8 places and 16 calls at a time: the base tables with
// one argument or one parameter an aggregate of each size at each location, one call's result into an object by each
// result, the incoming variadic area's fields and the locals' roles in it, the function's own aggregate result, and
// the frame's Swift parts.
static void tier0_test_scan_records(Tier0TestTally* tally, uint64_t* taken)
{
    static const uint32_t sizes[] = { 1, 7, 8, 9, 16, 17, 24, 32, 64, 65, 1u << 16, (1u << 16) + 1 };
    static const uint8_t firsts[] = { BUSTER_ABI_RDI, BUSTER_ABI_RSI, BUSTER_ABI_RDX, BUSTER_ABI_RAX, 13, 16, BUSTER_ABI_REGISTER_VECTOR | 0, BUSTER_ABI_REGISTER_VECTOR | 1,
                                      BUSTER_ABI_REGISTER_VECTOR | 8, BUSTER_ABI_REGISTER_X87, BUSTER_ABI_REGISTER_NONE };
    static const uint8_t seconds[] = { BUSTER_ABI_REGISTER_NONE, BUSTER_ABI_RDI, BUSTER_ABI_RSI, BUSTER_ABI_RDX, 13, 17, BUSTER_ABI_REGISTER_VECTOR | 0, BUSTER_ABI_REGISTER_VECTOR | 1,
                                       BUSTER_ABI_REGISTER_X87 | 1 };
    static const uint8_t flags[] = { 0, BUSTER_ABI_FLAG_SWIFT_PAIR, BUSTER_ABI_FLAG_HIGH, BUSTER_ABI_FLAG_PACKED_I32, BUSTER_ABI_FLAG_LOW, BUSTER_ABI_FLAG_PAYLOAD, BUSTER_ABI_FLAG_FIRST,
                                     BUSTER_ABI_FLAG_PREFIX | 8, BUSTER_ABI_FLAG_PREFIX | 16 };
    static const uint32_t offsets[] = { 0, 4, 8, 16, 24 };
    uint64_t shapes[2] = { 0, 0 };
    // An argument's aggregate: call 0's first and second (beside a value in rsi, or in rdi), and call 3's only one.
    for (uint32_t a = 0; a < BUSTER_TIER0_TEST_SCAN_ARGUMENTS; a += 1)
    {
        for (uint32_t s = 0; a != 2 && s < BUSTER_ARRAY_LENGTH(sizes); s += 1)
        {
            for (uint32_t k = 0; k <= BUSTER_ABI_LOCATION_STACK_PARTS + 1; k += 1)
            {
                for (uint32_t f = 0; f < BUSTER_ARRAY_LENGTH(flags); f += 1)
                {
                    for (uint32_t r = 0; r < BUSTER_ARRAY_LENGTH(firsts) * BUSTER_ARRAY_LENGTH(seconds); r += 1)
                    {
                        for (uint32_t o = 0; o < BUSTER_ARRAY_LENGTH(offsets); o += 1)
                        {
                            // The offsets matter on the stack alone, and the registers off it: one of each elsewhere.
                            const bool stacked = k == BUSTER_ABI_LOCATION_STACK || k == BUSTER_ABI_LOCATION_SPLIT || k == BUSTER_ABI_LOCATION_STACK_PARTS;
                            const bool registered = k == BUSTER_ABI_LOCATION_REGISTERS || k == BUSTER_ABI_LOCATION_SPLIT || k == BUSTER_ABI_LOCATION_STACK_PARTS;
                            // A fifth of the registers' pairs at the kinds past the stack's, which the vector tables leave.
                            if ((stacked || o == 0) && (registered || r == 0 || r == 9) && (k <= BUSTER_ABI_LOCATION_STACK || r % 5 == 0))
                            {
                                Tier0TestMeta meta;
                                tier0_test_meta_base(&meta, true);
                                memset(meta.argument_sizes, 0, sizeof(meta.argument_sizes));
                                meta.function.argument_sizes = meta.argument_sizes;
                                meta.argument_sizes[a] = sizes[s];
                                meta.argument_classes[a] = BUSTER_TYPED_CLASS_U64;
                                meta.argument_locations[a] = (AbiLocation){
                                    .stack_offset = offsets[o],
                                    .registers = { firsts[r % BUSTER_ARRAY_LENGTH(firsts)], seconds[r / BUSTER_ARRAY_LENGTH(firsts)] },
                                    .kind = (uint8_t)k,
                                    .flags = flags[f],
                                };
                                // Call 0's area holds two 16-byte slots, call 3's one; a third of the cases have more.
                                meta.calls[a < 2 ? 0 : 3].stack_bytes += (s % 3) * 16;
                                const bool decided = flags[f] == 0 && k <= BUSTER_ABI_LOCATION_STACK;
                                const bool valid = tier0_test_meta_judge(tally, &meta, decided, taken, "an aggregate argument's size and location",
                                                                         (uint64_t)sizes[s] << 8 | a, tier0_test_location_bits(meta.argument_locations[a]));
                                shapes[0] += decided && valid ? 1 : 0;
                                // The context registers the call keeps take an aggregate of 8 bytes too.
                                meta.function.context_call_registers = BUSTER_TIER0_CONTEXT_REGISTERS;
                                tier0_test_meta_judge(tally, &meta, decided, taken, "an aggregate argument's size and location, the context registers kept", (uint64_t)sizes[s] << 8 | a,
                                                      tier0_test_location_bits(meta.argument_locations[a]));
                                // An aggregate's class is its address's, U64.
                                meta.function.context_call_registers = 0;
                                meta.argument_classes[a] = BUSTER_TYPED_CLASS_I64;
                                tier0_test_expect(tally, !tier0_test_meta_judge(tally, &meta, decided, taken, "an aggregate argument of class I64", (uint64_t)sizes[s] << 8 | a,
                                                                                tier0_test_location_bits(meta.argument_locations[a])),
                                                  "validation", "records: an aggregate argument of class I64 is taken");
                            }
                        }
                    }
                }
            }
        }
    }
    tier0_test_expect(tally, shapes[0] != 0, "validation", "records: no aggregate argument's shape is valid");
    // A parameter's object: parameter 0's and parameter 1's (beside a value in rdi, or on the stack), in a function
    // with and without an incoming variadic area of 32 bytes.
    for (uint32_t p = 0; p < 2; p += 1)
    {
        for (uint32_t s = 0; s < BUSTER_ARRAY_LENGTH(sizes); s += 1)
        {
            for (uint32_t k = 0; k <= BUSTER_ABI_LOCATION_STACK_PARTS + 1; k += 1)
            {
                for (uint32_t f = 0; f < BUSTER_ARRAY_LENGTH(flags); f += 1)
                {
                    for (uint32_t r = 0; r < BUSTER_ARRAY_LENGTH(firsts) * BUSTER_ARRAY_LENGTH(seconds); r += 1)
                    {
                        for (uint32_t o = 0; o < BUSTER_ARRAY_LENGTH(offsets); o += 1)
                        {
                            const bool stacked = k == BUSTER_ABI_LOCATION_STACK || k == BUSTER_ABI_LOCATION_SPLIT || k == BUSTER_ABI_LOCATION_STACK_PARTS;
                            const bool registered = k == BUSTER_ABI_LOCATION_REGISTERS || k == BUSTER_ABI_LOCATION_SPLIT || k == BUSTER_ABI_LOCATION_STACK_PARTS;
                            // A fifth of the registers' pairs at the kinds past the stack's, which the vector tables leave.
                            if ((stacked || o == 0) && (registered || r == 0 || r == 9) && (k <= BUSTER_ABI_LOCATION_STACK || r % 5 == 0))
                            {
                                Tier0TestMeta meta;
                                tier0_test_meta_base(&meta, (s & 1) != 0);
                                meta.local_classes[p] = BUSTER_TYPED_CLASS_VOID;
                                meta.local_flags[p] = BUSTER_TYPED_LOCAL_ADDRESS_TAKEN;
                                meta.local_sizes[p] = sizes[s];
                                meta.local_alignments[p] = 3;
                                meta.parameters[p] = (AbiLocation){
                                    .stack_offset = offsets[o],
                                    .registers = { firsts[r % BUSTER_ARRAY_LENGTH(firsts)], seconds[r / BUSTER_ARRAY_LENGTH(firsts)] },
                                    .kind = (uint8_t)k,
                                    .flags = flags[f],
                                };
                                const bool decided = flags[f] == 0 && k <= BUSTER_ABI_LOCATION_STACK;
                                const bool valid = tier0_test_meta_judge(tally, &meta, decided, taken, "a parameter's object's size and location", (uint64_t)sizes[s] << 8 | p,
                                                                         tier0_test_location_bits(meta.parameters[p]));
                                shapes[1] += decided && valid ? 1 : 0;
                                meta.incoming = (AbiCall){ .stack_bytes = 32, .stack_alignment_log2 = BUSTER_ABI_STACK_ALIGNMENT_LOG2, .integer_registers = 1 };
                                meta.function.incoming_variadic = &meta.incoming;
                                tier0_test_meta_judge(tally, &meta, decided, taken, "a parameter's object's size and location, in a variadic function", (uint64_t)sizes[s] << 8 | p,
                                                      tier0_test_location_bits(meta.parameters[p]));
                            }
                        }
                    }
                }
            }
        }
    }
    tier0_test_expect(tally, shapes[1] != 0, "validation", "records: no parameter's object's shape is valid");
    // A parameter's object on the stack where int32 ends: its bytes, rounded up to 8, end within it.
    for (uint32_t v = 0; v < 2 * 3 * 2; v += 1)
    {
        static const uint32_t edge_sizes[] = { 1, 8, 9 };
        Tier0TestMeta meta;
        tier0_test_meta_base(&meta, (v & 1) != 0);
        meta.local_classes[1] = BUSTER_TYPED_CLASS_VOID;
        meta.local_flags[1] = BUSTER_TYPED_LOCAL_ADDRESS_TAKEN;
        meta.local_sizes[1] = edge_sizes[v / 2 % 3];
        meta.local_alignments[1] = 3;
        meta.parameters[1] = (AbiLocation){ .stack_offset = 0x7ffffff8u - 8 * (v / 6), .registers = { BUSTER_ABI_REGISTER_NONE, BUSTER_ABI_REGISTER_NONE }, .kind = BUSTER_ABI_LOCATION_STACK };
        const bool valid = tier0_test_meta_judge(tally, &meta, true, taken, "a parameter's object where int32 ends", v, 0);
        tier0_test_expect(tally, valid == (v / 6 == 1 && edge_sizes[v / 2 % 3] <= 8), "validation", "records: a parameter's object where int32 ends is judged by other bytes than its slots'");
    }
    // A call's result into an object: call 4's (no arguments) and call 0's (arguments in rdi and rsi, the first where a
    // hidden pointer goes), into local 3 of each size, into a local that isn't an object, past the locals, and through
    // the function's own hidden pointer.
    static const uint8_t result_flags[] = { 0, BUSTER_ABI_FLAG_SWIFT_PAIR, BUSTER_ABI_FLAG_HIGH, BUSTER_ABI_RESULT_SWIFT_INDIRECT };
    static const uint8_t result_parts[] = { 0, 4, 8, 16, 24, 32, 64 };
    static const uint8_t result_firsts[] = { BUSTER_ABI_RAX, BUSTER_ABI_RDX, BUSTER_ABI_RCX, BUSTER_ABI_REGISTER_VECTOR | 0, BUSTER_ABI_REGISTER_VECTOR | 1, BUSTER_ABI_REGISTER_VECTOR | 2,
                                             BUSTER_ABI_REGISTER_X87, BUSTER_ABI_REGISTER_NONE };
    static const uint8_t result_seconds[] = { BUSTER_ABI_REGISTER_NONE, BUSTER_ABI_RAX, BUSTER_ABI_RDX, BUSTER_ABI_REGISTER_VECTOR | 0, BUSTER_ABI_REGISTER_VECTOR | 1, BUSTER_ABI_REGISTER_X87 | 1,
                                              BUSTER_ABI_REGISTER_X87 | 2 };
    static const uint8_t result_rest[][2] = {
        { BUSTER_ABI_REGISTER_NONE, BUSTER_ABI_REGISTER_NONE },
        { BUSTER_ABI_RCX, BUSTER_ABI_REGISTER_NONE },
        { BUSTER_ABI_REGISTER_X87, BUSTER_ABI_REGISTER_NONE },
        { BUSTER_ABI_REGISTER_VECTOR | 2, BUSTER_ABI_REGISTER_VECTOR | 3 },
        { BUSTER_ABI_REGISTER_VECTOR | 2, BUSTER_ABI_REGISTER_NONE },
    };
    static const uint32_t object_sizes[] = { 1, 8, 9, 16, 17, 24, 25, 32, 33, 64, 128, 129, 256 };
    static const uint32_t objects[] = { 1 + 3, 1 + 0, 1 + BUSTER_TIER0_TEST_SCAN_LOCALS, BUSTER_TIER0_RESULT_HIDDEN };
    uint64_t results = 0;
    for (uint32_t c = 0; c < 5; c += 4)
    {
        for (uint32_t k = 0; k < 4; k += 1)
        {
            for (uint32_t f = 0; f < BUSTER_ARRAY_LENGTH(result_flags); f += 1)
            {
                for (uint32_t b = 0; b < BUSTER_ARRAY_LENGTH(result_parts); b += 1)
                {
                    for (uint32_t r = 0; r < BUSTER_ARRAY_LENGTH(result_firsts) * BUSTER_ARRAY_LENGTH(result_seconds) * BUSTER_ARRAY_LENGTH(result_rest); r += 1)
                    {
                        for (uint32_t z = 0; z < BUSTER_ARRAY_LENGTH(object_sizes) + BUSTER_ARRAY_LENGTH(objects) - 1; z += 1)
                        {
                            // The registers and the parts matter to a result in registers alone: one of each elsewhere.
                            if (k == BUSTER_ABI_RESULT_REGISTERS || (r == 0 && b == 0))
                            {
                                const uint32_t rest = r / (BUSTER_ARRAY_LENGTH(result_firsts) * BUSTER_ARRAY_LENGTH(result_seconds));
                                Tier0TestMeta meta;
                                tier0_test_meta_base(&meta, true);
                                // The function's own result through a hidden pointer, for the calls that pass it on: parameter 0 a U64 in rdi.
                                meta.local_classes[0] = BUSTER_TYPED_CLASS_U64;
                                meta.function.result.kind = BUSTER_ABI_RESULT_MEMORY;
                                meta.function.hidden_size = 16;
                                meta.function.hidden_alignment = 3;
                                meta.call_objects[4] = 0;
                                meta.calls[4].result.kind = BUSTER_ABI_RESULT_IGNORE;
                                meta.calls[c].result = (AbiReturn){
                                    .kind = (uint8_t)k,
                                    .flags = result_flags[f],
                                    .part_bytes = result_parts[b],
                                    .registers = { result_firsts[r % BUSTER_ARRAY_LENGTH(result_firsts)],
                                                   result_seconds[r / BUSTER_ARRAY_LENGTH(result_firsts) % BUSTER_ARRAY_LENGTH(result_seconds)], result_rest[rest][0], result_rest[rest][1] },
                                };
                                const bool sized = z < BUSTER_ARRAY_LENGTH(object_sizes);
                                meta.call_objects[c] = sized ? objects[0] : objects[z - BUSTER_ARRAY_LENGTH(object_sizes) + 1];
                                meta.local_sizes[3] = sized ? object_sizes[z] : 16;
                                const AbiReturn result = meta.calls[c].result;
                                const bool two = result.registers[2] == BUSTER_ABI_REGISTER_NONE && result.registers[3] == BUSTER_ABI_REGISTER_NONE;
                                const bool decided = k != BUSTER_ABI_RESULT_REGISTERS || (result.flags == 0 && ((result.part_bytes == 8 && two) || tier0_vector_bytes_valid(result.part_bytes)));
                                uint64_t bits = 0;
                                memcpy(&bits, &result, sizeof(bits));
                                results += tier0_test_meta_judge(tally, &meta, decided, taken, "a call's result into an object", (uint64_t)meta.local_sizes[3] << 32 | meta.call_objects[c] << 4 | c, bits) && decided ? 1 : 0;
                                // And in a function whose own result isn't through a hidden pointer, which has none to pass on.
                                meta.function.result.kind = BUSTER_ABI_RESULT_IGNORE;
                                tier0_test_meta_judge(tally, &meta, decided, taken, "a call's result into an object, the function's own in no object",
                                                      (uint64_t)meta.local_sizes[3] << 32 | meta.call_objects[c] << 4 | c, bits);
                            }
                        }
                    }
                }
            }
        }
    }
    tier0_test_expect(tally, results != 0, "validation", "records: no call's result into an object is valid");
    // The hidden pointer's target's size and alignment, of a call that passes the function's own on; and a function
    // whose own result is in rax, which has no pointer to pass on.
    for (uint32_t v = 0; v < 16; v += 1)
    {
        Tier0TestMeta meta;
        tier0_test_meta_base(&meta, true);
        meta.local_classes[0] = BUSTER_TYPED_CLASS_U64;
        meta.function.result.kind = BUSTER_ABI_RESULT_MEMORY;
        if ((v & 8) != 0)
        {
            meta.function.result = (AbiReturn){
                .kind = BUSTER_ABI_RESULT_REGISTERS,
                .part_bytes = 8,
                .registers = { BUSTER_ABI_RAX, BUSTER_ABI_REGISTER_NONE, BUSTER_ABI_REGISTER_NONE, BUSTER_ABI_REGISTER_NONE },
            };
        }
        meta.function.hidden_size = (v & 1) != 0 ? 16 : 0;
        meta.function.hidden_alignment = (v & 2) != 0 ? 31 : 4;
        meta.function.result_size = (v & 4) != 0 ? 16 : 0;
        meta.call_objects[4] = BUSTER_TIER0_RESULT_HIDDEN;
        tier0_test_expect(tally, tier0_test_meta_judge(tally, &meta, true, taken, "the hidden pointer's target", v, 0) == (v == 1), "validation",
                          "records: a call through the function's own hidden pointer, case %u, is %s", v, v == 1 ? "refused" : "taken");
    }
    // The incoming variadic area: its counts, alignment and bytes, the locals' roles in it and the stack parameter inside it.
    static const uint8_t roles[] = { 0, BUSTER_TYPED_LOCAL_VA_LIST, BUSTER_TYPED_LOCAL_REGISTER_SAVE_AREA, BUSTER_TYPED_LOCAL_OVERFLOW_ARG_AREA,
                                     BUSTER_TYPED_LOCAL_VA_LIST | BUSTER_TYPED_LOCAL_REGISTER_SAVE_AREA, BUSTER_TYPED_LOCAL_ADDRESS_ONLY };
    static const uint32_t areas[] = { 0, 8, 12, 16, 32, 1u << 31 };
    static const uint8_t area_alignments[] = { 3, 4, 5, 30, 31 };
    for (uint32_t v = 0; v < 2 * BUSTER_ARRAY_LENGTH(roles) * BUSTER_ARRAY_LENGTH(areas) * BUSTER_ARRAY_LENGTH(area_alignments) * 9; v += 1)
    {
        uint32_t rest = v;
        const bool variadic = rest % 2 != 0;
        rest /= 2;
        const uint8_t role = roles[rest % BUSTER_ARRAY_LENGTH(roles)];
        rest /= BUSTER_ARRAY_LENGTH(roles);
        const uint32_t area = areas[rest % BUSTER_ARRAY_LENGTH(areas)];
        rest /= BUSTER_ARRAY_LENGTH(areas);
        const uint8_t alignment = area_alignments[rest % BUSTER_ARRAY_LENGTH(area_alignments)];
        rest /= BUSTER_ARRAY_LENGTH(area_alignments);
        Tier0TestMeta meta;
        tier0_test_meta_base(&meta, (v & 4) != 0);
        meta.incoming = (AbiCall){
            .stack_bytes = area,
            .stack_alignment_log2 = alignment,
            .integer_registers = (uint8_t)(5 + rest % 3),
            .vector_registers = (uint8_t)(7 + rest / 3),
        };
        meta.function.incoming_variadic = variadic ? &meta.incoming : 0;
        // Local 6 is a U64 past the parameters, its address taken.
        meta.local_flags[6] = (uint8_t)(BUSTER_TYPED_LOCAL_ADDRESS_TAKEN | role);
        tier0_test_meta_judge(tally, &meta, true, taken, "the incoming variadic area and a local's role", v, 0);
    }
    // The function's own aggregate result: in registers by each result, and through a hidden pointer that parameter 0
    // brings; and what a Swift asynchronous function pops, its Swift error parameter and its indirect result's rax.
    uint64_t long_doubles = 0;
    for (uint32_t k = 0; k < 4; k += 1)
    {
        for (uint32_t b = 0; b < BUSTER_ARRAY_LENGTH(result_parts); b += 1)
        {
            for (uint32_t r = 0; r < BUSTER_ARRAY_LENGTH(result_firsts) * BUSTER_ARRAY_LENGTH(result_seconds); r += 1)
            {
                for (uint32_t z = 0; z < 5; z += 1)
                {
                    Tier0TestMeta meta;
                    tier0_test_meta_base(&meta, (r & 1) != 0);
                    meta.local_classes[0] = BUSTER_TYPED_CLASS_U64;
                    meta.function.result = (AbiReturn){
                        .kind = (uint8_t)k,
                        .part_bytes = result_parts[b],
                        .registers = { result_firsts[r % BUSTER_ARRAY_LENGTH(result_firsts)], result_seconds[r / BUSTER_ARRAY_LENGTH(result_firsts)], BUSTER_ABI_REGISTER_NONE,
                                       BUSTER_ABI_REGISTER_NONE },
                    };
                    meta.function.result_size = z * 8;
                    uint64_t bits = 0;
                    memcpy(&bits, &meta.function.result, sizeof(bits));
                    // One long double's value in st0 (which the function's stream returns then) is a result too.
                    const bool own = tier0_test_meta_judge(tally, &meta, true, taken, "the function's own result", z * 8, bits);
                    long_doubles += own && k == BUSTER_ABI_RESULT_REGISTERS && z == 0 && meta.function.result.registers[0] == BUSTER_ABI_REGISTER_X87 ? 1 : 0;
                    // The hidden pointer's parameter anywhere but in its register, or not a U64.
                    meta.parameters[0].registers[0] = BUSTER_ABI_RSI;
                    tier0_test_meta_judge(tally, &meta, true, taken, "the function's own result, parameter 0 in rsi", z * 8, bits);
                    meta.parameters[0].registers[0] = BUSTER_ABI_RDI;
                    meta.local_classes[0] = BUSTER_TYPED_CLASS_I64;
                    tier0_test_meta_judge(tally, &meta, true, taken, "the function's own result, parameter 0 an I64", z * 8, bits);
                    meta.local_classes[0] = BUSTER_TYPED_CLASS_U64;
                    // The hidden pointer's parameter on the stack, its register's number still in its location, and no
                    // parameter at all.
                    meta.parameters[0].kind = BUSTER_ABI_LOCATION_STACK;
                    meta.parameters[0].stack_offset = 8;
                    tier0_test_meta_judge(tally, &meta, true, taken, "the function's own result, parameter 0 on the stack", z * 8, bits);
                    meta.parameters[0].kind = BUSTER_ABI_LOCATION_REGISTERS;
                    meta.parameters[0].stack_offset = 0;
                    meta.function.parameter_count = 0;
                    tier0_test_meta_judge(tally, &meta, true, taken, "the function's own result, no parameters", z * 8, bits);
                }
            }
        }
    }
    tier0_test_expect(tally, long_doubles != 0, "validation", "records: no function with x87 returns a long double in st0");
    uint64_t object_pops = 0;
    uint64_t error_parameters = 0;
    uint64_t error_locals = 0;
    uint64_t variadic_pops = 0;
    for (uint32_t v = 0; v < 4 * 5 * 4 * 2; v += 1)
    {
        Tier0TestMeta meta;
        tier0_test_meta_base(&meta, (v & 1) != 0);
        // What the function pops, with its stack parameter at each slot.
        meta.function.result.callee_pop_slots = (uint8_t)(v % 4);
        meta.parameters[1].stack_offset = 8 * (v / 4 % 5);
        // The Swift error parameter: none, parameter 1 (on the stack: not in r12), parameter 2 (in r12 below), past them.
        meta.function.swift_error_parameter = v / 20 % 4;
        meta.function.parameter_count = 3;
        meta.local_classes[2] = BUSTER_TYPED_CLASS_U64;
        meta.local_flags[2] = BUSTER_TYPED_LOCAL_ADDRESS_TAKEN;
        AbiLocation parameters[4] = {
            meta.parameters[0],
            meta.parameters[1],
            // A register's location has no slot, whatever its offset says.
            { .stack_offset = 64, .registers = { (uint8_t)(v / 80 != 0 ? BUSTER_ABI_R12 : BUSTER_ABI_RSI), BUSTER_ABI_REGISTER_NONE }, .kind = BUSTER_ABI_LOCATION_REGISTERS },
            // Past the parameters: no parameter's location.
            { .registers = { BUSTER_ABI_R12, BUSTER_ABI_REGISTER_NONE }, .kind = BUSTER_ABI_LOCATION_REGISTERS },
        };
        meta.function.parameters = parameters;
        const bool swift = tier0_test_meta_judge(tally, &meta, true, taken, "a Swift function's pops and error parameter", v, 0);
        error_parameters += swift && meta.function.swift_error_parameter == 3 ? 1 : 0;
        // In a variadic function, which pops nothing: the same tables with an incoming area that holds the parameters.
        meta.incoming = (AbiCall){ .stack_bytes = 64, .stack_alignment_log2 = BUSTER_ABI_STACK_ALIGNMENT_LOG2 };
        meta.function.incoming_variadic = &meta.incoming;
        const bool variadic = tier0_test_meta_judge(tally, &meta, true, taken, "a Swift function's pops in a variadic function", v, 0);
        tier0_test_expect(tally, !variadic || meta.function.result.callee_pop_slots == 0, "validation", "records: a variadic function that pops, case %u, is taken", v);
        variadic_pops += variadic ? 1 : 0;
        meta.function.incoming_variadic = 0;
        if (meta.function.swift_error_parameter == 3 && v / 80 != 0)
        {
            // The error parameter on the stack, r12's number still in its location.
            parameters[2].kind = BUSTER_ABI_LOCATION_STACK;
            parameters[2].stack_offset = 48;
            tier0_test_meta_judge(tally, &meta, true, taken, "a Swift error parameter on the stack", v, 0);
            parameters[2].kind = BUSTER_ABI_LOCATION_REGISTERS;
            parameters[2].stack_offset = 64;
        }
        if (meta.function.swift_error_parameter == 3)
        {
            // The error parameter of another class, and without its address taken.
            meta.local_classes[2] = BUSTER_TYPED_CLASS_I64;
            tier0_test_meta_judge(tally, &meta, true, taken, "a Swift error parameter that is an I64", v, 0);
            meta.local_classes[2] = BUSTER_TYPED_CLASS_U64;
            meta.local_flags[2] = 0;
            tier0_test_meta_judge(tally, &meta, true, taken, "a Swift error parameter whose address isn't taken", v, 0);
            meta.local_flags[2] = BUSTER_TYPED_LOCAL_ADDRESS_TAKEN;
        }
        if (meta.function.swift_error_parameter == 3 && (v & 1) == 0)
        {
            // And a local past the parameters as the error parameter: local 3, a U64 with its address taken here, where
            // the locations' array goes on with r12.
            meta.local_classes[3] = BUSTER_TYPED_CLASS_U64;
            meta.local_flags[3] = BUSTER_TYPED_LOCAL_ADDRESS_TAKEN;
            meta.local_sizes[3] = 0;
            meta.local_alignments[3] = 0;
            meta.function.swift_error_parameter = 4;
            parameters[2].registers[0] = BUSTER_ABI_RSI;
            tier0_test_meta_judge(tally, &meta, true, taken, "a Swift error parameter past the parameters", v, 0);
            // The same tables without an error parameter are a function's.
            meta.function.swift_error_parameter = 0;
            error_locals += tier0_test_meta_judge(tally, &meta, true, taken, "a Swift function's pops, local 3 a U64", v, 0) ? 1 : 0;
            parameters[2].registers[0] = (uint8_t)(v / 80 != 0 ? BUSTER_ABI_R12 : BUSTER_ABI_RSI);
            meta.function.swift_error_parameter = 3;
            meta.local_classes[3] = tier0_test_scan_local_classes[3];
            meta.local_flags[3] = tier0_test_scan_local_flags[3];
            meta.local_sizes[3] = tier0_test_scan_local_sizes[3];
            meta.local_alignments[3] = tier0_test_scan_local_alignments[3];
        }
        // Its stack parameter an object of 24 bytes: what the function pops reaches the object's end.
        const uint8_t value_class = meta.local_classes[1];
        const uint8_t value_flags = meta.local_flags[1];
        meta.local_classes[1] = BUSTER_TYPED_CLASS_VOID;
        meta.local_flags[1] = BUSTER_TYPED_LOCAL_ADDRESS_TAKEN;
        meta.local_sizes[1] = 24;
        meta.local_alignments[1] = 3;
        object_pops += tier0_test_meta_judge(tally, &meta, true, taken, "a Swift function's pops, its stack parameter an object", v, 0) ? 1 : 0;
        meta.local_classes[1] = value_class;
        meta.local_flags[1] = value_flags;
        meta.local_sizes[1] = 0;
        meta.local_alignments[1] = 0;
        // A Swift indirect result's pointer, parameter 0's, in rax.
        meta.function.swift_error_parameter = 0;
        meta.function.result.callee_pop_slots = 0;
        meta.function.result.kind = BUSTER_ABI_RESULT_MEMORY;
        meta.function.result.flags = (v & 2) != 0 ? BUSTER_ABI_RESULT_SWIFT_INDIRECT : 0;
        meta.local_classes[0] = BUSTER_TYPED_CLASS_U64;
        parameters[0].registers[0] = (v & 4) != 0 ? BUSTER_ABI_RAX : BUSTER_ABI_RDI;
        parameters[2].registers[0] = (v & 8) != 0 ? BUSTER_ABI_RAX : BUSTER_ABI_RSI;
        tier0_test_meta_judge(tally, &meta, true, taken, "a Swift indirect result's pointer in rax", v, 0);
    }
    tier0_test_expect(tally, object_pops != 0, "validation", "records: no Swift function pops its object parameter's slots");
    tier0_test_expect(tally, error_parameters != 0 && error_locals != 0, "validation", "records: no Swift function has an error parameter in r12 (%" PRIu64 "), or none is valid without one (%" PRIu64 ")",
                      error_parameters, error_locals);
    tier0_test_expect(tally, variadic_pops != 0, "validation", "records: no variadic function with the Swift fixture's parameters is valid");
    // A packed i32's 4-byte slot, and a prefix's flags, which are its bytes: a value's 8-byte slot. In an area of 8
    // bytes at offset 4 the first fits, the second doesn't.
    for (uint32_t v = 0; v < 2 * 4 * 3; v += 1)
    {
        static const uint8_t slot_flags[] = { 0, BUSTER_ABI_FLAG_PACKED_I32, BUSTER_ABI_FLAG_PREFIX | BUSTER_ABI_FLAG_PACKED_I32, BUSTER_ABI_FLAG_PREFIX | 4 };
        Tier0TestMeta meta;
        tier0_test_meta_base(&meta, (v & 1) != 0);
        meta.calls[3].stack_bytes = 8;
        meta.argument_locations[3] = (AbiLocation){ .stack_offset = 4 * (v / 8), .registers = { BUSTER_ABI_REGISTER_NONE, BUSTER_ABI_REGISTER_NONE }, .kind = BUSTER_ABI_LOCATION_STACK, .flags = slot_flags[v / 2 % 4] };
        meta.argument_classes[3] = BUSTER_TYPED_CLASS_I32;
        tier0_test_meta_judge(tally, &meta, true, taken, "a value's slot by its flags", v, 0);
        meta.parameters[1] = meta.argument_locations[3];
        meta.incoming = (AbiCall){ .stack_bytes = 8, .stack_alignment_log2 = BUSTER_ABI_STACK_ALIGNMENT_LOG2 };
        meta.function.incoming_variadic = &meta.incoming;
        tier0_test_meta_judge(tally, &meta, true, taken, "a parameter's slot by its flags", v, 0);
    }
    printf("records: valid and decided by the vector tables, %" PRIu64 " aggregate arguments' shapes, %" PRIu64 " parameters' objects' and %" PRIu64 " results into objects\n", shapes[0], shapes[1],
           results);
}

// A call of 20 arguments, more than one vector of the places' lanes: values in registers and on the stack, and with
// `records` aggregates among them, each pair of them in one register (which no call may have) across the vectors.
static void tier0_test_scan_wide_call(Tier0TestTally* tally, uint64_t* taken)
{
    enum { ARGUMENTS = 20 };
    static const uint8_t wide_registers[] = { BUSTER_ABI_RDI, BUSTER_ABI_RSI, BUSTER_ABI_RDX, BUSTER_ABI_RCX, BUSTER_ABI_R8, BUSTER_ABI_REGISTER_VECTOR | 0, BUSTER_ABI_REGISTER_VECTOR | 1 };
    for (uint32_t records = 0; records < 2; records += 1)
    {
        for (uint32_t i = 0; i < ARGUMENTS; i += 1)
        {
            for (uint32_t j = 0; j < ARGUMENTS; j += 1)
            {
                for (uint32_t r = 0; r < BUSTER_ARRAY_LENGTH(wide_registers) * BUSTER_ARRAY_LENGTH(wide_registers); r += 1)
                {
                    Tier0TestMeta meta;
                    tier0_test_meta_base(&meta, false);
                    AbiLocation locations[ARGUMENTS];
                    uint8_t classes[ARGUMENTS];
                    uint32_t sizes[ARGUMENTS];
                    static const uint32_t first[BUSTER_TIER0_TEST_SCAN_CALLS] = { 0, 0, 0, 0, 0, 0 };
                    uint32_t counts[BUSTER_TIER0_TEST_SCAN_CALLS] = { ARGUMENTS, 0, 0, 0, 0, 0 };
                    for (uint32_t a = 0; a < ARGUMENTS; a += 1)
                    {
                        locations[a] = (AbiLocation){ .stack_offset = 8 * a, .registers = { BUSTER_ABI_REGISTER_NONE, BUSTER_ABI_REGISTER_NONE }, .kind = BUSTER_ABI_LOCATION_STACK };
                        classes[a] = BUSTER_TYPED_CLASS_U64;
                        sizes[a] = 0;
                    }
                    // Argument i in one register (an aggregate of 8 bytes, or a value), argument j in two (an aggregate of 16, its
                    // second in r8, which i's may be too), or as i is.
                    const uint8_t one = wide_registers[r % BUSTER_ARRAY_LENGTH(wide_registers)];
                    const uint8_t other = wide_registers[r / BUSTER_ARRAY_LENGTH(wide_registers)];
                    const bool floating = (one & BUSTER_ABI_REGISTER_VECTOR) != 0;
                    locations[i] = (AbiLocation){ .registers = { one, BUSTER_ABI_REGISTER_NONE }, .kind = BUSTER_ABI_LOCATION_REGISTERS };
                    sizes[i] = records != 0 && (i & 1) != 0 ? 8 : 0;
                    classes[i] = sizes[i] == 0 && floating ? BUSTER_TYPED_CLASS_F64 : BUSTER_TYPED_CLASS_U64;
                    if (j != i)
                    {
                        const bool pair = records != 0 && (j & 1) == 0;
                        locations[j] = (AbiLocation){ .registers = { other, pair ? BUSTER_ABI_R8 : BUSTER_ABI_REGISTER_NONE }, .kind = BUSTER_ABI_LOCATION_REGISTERS };
                        sizes[j] = pair ? 16 : 0;
                        classes[j] = !pair && (other & BUSTER_ABI_REGISTER_VECTOR) != 0 ? BUSTER_TYPED_CLASS_F64 : BUSTER_TYPED_CLASS_U64;
                    }
                    meta.calls[0].stack_bytes = 8 * ARGUMENTS;
                    Tier0Function* function = &meta.function;
                    function->call_first = first;
                    function->call_argument_counts = counts;
                    function->argument_locations = locations;
                    function->argument_classes = classes;
                    function->argument_sizes = records != 0 ? sizes : 0;
                    function->argument_count = ARGUMENTS;
                    // The stream: the arguments' values, the call, its result discarded, the return.
                    Tier0TestStream stream = { .kinds = meta.kinds, .classes = meta.classes, .values = meta.values, .count = 0, .capacity = 64 };
                    for (uint32_t a = 0; a < ARGUMENTS; a += 1)
                    {
                        tier0_test_stream_add(&stream, BUSTER_TYPED_CONST, classes[a], 0);
                    }
                    tier0_test_stream_add(&stream, BUSTER_TYPED_CALL, BUSTER_TYPED_CLASS_I64, 0);
                    tier0_test_stream_add(&stream, BUSTER_TYPED_DISCARD, BUSTER_TYPED_CLASS_I64, 0);
                    tier0_test_stream_add(&stream, BUSTER_TYPED_RETURN, BUSTER_TYPED_CLASS_VOID, 0);
                    function->count = stream.count;
                    const bool vector = tier0_validate_accepts(function);
                    const bool valid = tier0_validate_scalar(function).error == TIER0_OK;
                    taken[0] += vector ? 1 : 0;
                    taken[1] += valid ? 1 : 0;
                    tier0_test_expect(tally, vector == valid, "validation", "a call of %u arguments (%s), arguments %u and %u in registers %#x and %#x: the vector path %s, the scalar validator %s",
                                      (uint32_t)ARGUMENTS, records != 0 ? "aggregates among them" : "values", i, j, one, other, vector ? "takes it" : "leaves it", valid ? "takes it" : "refuses it");
                    // Each argument's registers its own: j's two differ from each other and from i's.
                    const bool second_taken = records != 0 && (j & 1) == 0 && (one == BUSTER_ABI_R8 || other == BUSTER_ABI_R8);
                    tier0_test_expect(tally, valid == (i == j || (one != other && !second_taken)), "validation", "a call of %u arguments (%s), arguments %u and %u in registers %#x and %#x: %s",
                                      (uint32_t)ARGUMENTS, records != 0 ? "aggregates among them" : "values", i, j, one, other, valid ? "taken" : "refused");
                }
            }
        }
    }
}

// The validation's checks but the programs' (tier0_test_build's): the entries' matrix with and without the memory
// classes, the arrivals and the blocks, in place and at a page's end, and the large function.
static void tier0_test_validation(Tier0TestTally* tally)
{
    uint64_t checked = 0;
    uint64_t taken[2] = { 0, 0 };
    tier0_test_scan_entries(tally, true, &checked, taken);
    tier0_test_scan_entries(tally, false, &checked, taken);
    Arena arena = arena_reserve(1ull << 30);
    Tier0TestStream stream;
    stream.capacity = 1u << 14;
    stream.count = 0;
    stream.kinds = BUSTER_ARENA_PUSH_ARRAY(&arena, uint8_t, stream.capacity);
    stream.classes = BUSTER_ARENA_PUSH_ARRAY(&arena, uint8_t, stream.capacity);
    stream.values = BUSTER_ARENA_PUSH_ARRAY(&arena, uint64_t, stream.capacity);
    // One readable page and one guard per stream column.
    uint8_t* pages = mmap(0, 6 * BUSTER_TIER0_TEST_PAGE, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    bool guarded = pages != MAP_FAILED;
    for (uint32_t column = 0; guarded && column < 3; column += 1)
    {
        guarded = mprotect(pages + (column * 2 + 1) * BUSTER_TIER0_TEST_PAGE, BUSTER_TIER0_TEST_PAGE, PROT_NONE) == 0;
    }
    if (tier0_test_expect(tally, stream.values != 0 && guarded, "validation", "no memory or no guard page for the streams"))
    {
        uint8_t* guard = pages + BUSTER_TIER0_TEST_PAGE;
        tier0_test_scan_arrivals(tally, &stream, guard, taken);
        tier0_test_scan_blocks(tally, &stream, guard, taken);
        tier0_test_scan_groups(tally, &stream, taken);
        tier0_test_scan_review_regressions(tally, &stream, guard, taken);
        tier0_test_scan_large(tally, &stream, &arena, 200, 200, taken);
        tier0_test_scan_large(tally, &stream, &arena, 100, 100, taken);
        tier0_test_scan_metadata(tally, taken);
        tier0_test_scan_records(tally, taken);
        tier0_test_scan_wide_call(tally, taken);
        tier0_test_scan_asm(tally, &stream, guard, taken);
    }
    if (pages != MAP_FAILED)
    {
        munmap(pages, 6 * BUSTER_TIER0_TEST_PAGE);
    }
    arena_release(&arena);
    printf("validation: %" PRIu64 " entries' streams; of every stream, %" PRIu64 " taken by the vector path and %" PRIu64 " by the scalar validator\n", checked, taken[0],
           taken[1]);
}
