// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Handwritten execution and failure oracles for #176. Include after interpreter.c, interpreter_native.c and tier0_test.c.
// Native-code comparison uses the same production engine from tier0_test.c; these cases exercise its independent
// arithmetic boundaries, recursive frames, allocation lifetimes, undefined reads, exact input tails and budgets.
// interpreter_copy_test.c below also reuses that engine's Tier0TestTally, tier0_test_build and tier0_test_run.

typedef struct InterpreterTestTally InterpreterTestTally;
struct InterpreterTestTally
{
    uint64_t checks;
    uint64_t failures;
};

static void interpreter_test_expect(InterpreterTestTally* tally, bool condition, const char* name)
{
    tally->checks += 1;
    if (!condition)
    {
        if (tally->failures < 20)
        {
            fprintf(stderr, "test-interpreter: %s\n", name);
        }
        tally->failures += 1;
    }
}

static InterpreterResult interpreter_test_run(const Tier0Function* function, Arena* scratch, const InterpreterOptions* options)
{
    const SymbolId symbol = 1;
    const InterpreterProgram program = {
        .functions = function,
        .function_symbols = &symbol,
        .function_count = 1,
    };
    InterpreterResult result;
    const uint64_t start = scratch->length;
    const bool ran = interpreter_typed_run(&program, 1, 0, 0, scratch, options, &result);
    if (ran != (result.status == INTERPRETER_OK) || scratch->length != start)
    {
        result.status = INTERPRETER_INVALID;
    }
    return result;
}

static void interpreter_test_arithmetic(InterpreterTestTally* tally, Arena* scratch)
{
    uint8_t kinds[] = {
        BUSTER_TYPED_CONST,
        BUSTER_TYPED_CONST,
        BUSTER_TYPED_ADD,
        BUSTER_TYPED_RETURN,
    };
    uint8_t classes[] = {
        BUSTER_TYPED_CLASS_I64,
        BUSTER_TYPED_CLASS_I64,
        BUSTER_TYPED_CLASS_I64,
        BUSTER_TYPED_CLASS_I64,
    };
    uint64_t values[] = {
        (uint64_t)-19,
        4,
        0,
        0,
    };
    const Tier0Function function = {
        .kinds = kinds,
        .classes = classes,
        .values = values,
        .count = 4,
    };
    const uint8_t operations[] = {
        BUSTER_TYPED_ADD,
        BUSTER_TYPED_SUB,
        BUSTER_TYPED_MUL,
        BUSTER_TYPED_DIV,
        BUSTER_TYPED_MOD,
        BUSTER_TYPED_AND,
        BUSTER_TYPED_OR,
        BUSTER_TYPED_XOR,
        BUSTER_TYPED_SHL,
        BUSTER_TYPED_SHR,
    };
    const uint64_t expected[] = {
        (uint64_t)-15,
        (uint64_t)-23,
        (uint64_t)-76,
        (uint64_t)-4,
        (uint64_t)-3,
        4,
        (uint64_t)-19,
        (uint64_t)-23,
        (uint64_t)-304,
        (uint64_t)-2,
    };
    for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(operations); i += 1)
    {
        kinds[2] = operations[i];
        const InterpreterResult result = interpreter_test_run(&function, scratch, 0);
        interpreter_test_expect(tally, result.status == INTERPRETER_OK && result.value.low == expected[i] && result.value.high == 0, "signed arithmetic");
    }
    kinds[2] = BUSTER_TYPED_DIV;
    values[1] = (uint64_t)-1;
    InterpreterResult result = interpreter_test_run(&function, scratch, 0);
    interpreter_test_expect(tally, result.status == INTERPRETER_OK && result.value.low == 19, "ordinary negative-one divisor");
    values[0] = 0x8000000000000000ull;
    result = interpreter_test_run(&function, scratch, 0);
    interpreter_test_expect(tally, result.status == INTERPRETER_ARITHMETIC, "signed division overflow");
    values[0] = 19;
    values[1] = 0;
    result = interpreter_test_run(&function, scratch, 0);
    interpreter_test_expect(tally, result.status == INTERPRETER_ARITHMETIC, "division by zero");
    values[0] = 255;
    values[1] = 2;
    kinds[2] = BUSTER_TYPED_ADD;
    for (uint32_t i = 0; i < 4; i += 1)
    {
        classes[i] = BUSTER_TYPED_CLASS_U8;
    }
    result = interpreter_test_run(&function, scratch, 0);
    interpreter_test_expect(tally, result.status == INTERPRETER_OK && result.value.low == 1, "narrow arithmetic wraps");
    values[0] = 127;
    values[1] = 1;
    for (uint32_t i = 0; i < 4; i += 1)
    {
        classes[i] = BUSTER_TYPED_CLASS_I8;
    }
    result = interpreter_test_run(&function, scratch, 0);
    interpreter_test_expect(tally, result.status == INTERPRETER_OK && result.value.low == (uint64_t)-128, "narrow signed normalization");
    for (uint32_t i = 0; i < 2; i += 1)
    {
        classes[i] = BUSTER_TYPED_CLASS_F64;
    }
    classes[2] = BUSTER_TYPED_CLASS_I32;
    classes[3] = BUSTER_TYPED_CLASS_I32;
    values[0] = 0x7ff8000000000000ull;
    values[1] = 0x3ff0000000000000ull;
    for (uint32_t operation = BUSTER_TYPED_EQ; operation <= BUSTER_TYPED_GE; operation += 1)
    {
        kinds[2] = (uint8_t)operation;
        result = interpreter_test_run(&function, scratch, 0);
        interpreter_test_expect(tally, result.status == INTERPRETER_OK && result.value.low == (operation == BUSTER_TYPED_NE), "NaN comparison");
    }
}

static void interpreter_test_conversions(InterpreterTestTally* tally, Arena* scratch)
{
    const uint8_t kinds[] = {
        BUSTER_TYPED_CONST,
        BUSTER_TYPED_CONVERT,
        BUSTER_TYPED_RETURN,
    };
    uint8_t classes[] = {
        BUSTER_TYPED_CLASS_I32,
        BUSTER_TYPED_CLASS_F64,
        BUSTER_TYPED_CLASS_F64,
    };
    uint64_t values[] = {
        11,
        0,
        0,
    };
    const long double extended = 11.0L;
    uint64_t constants[2] = { 0 };
    memcpy(constants, &extended, 10);
    const Tier0Function function = {
        .kinds = kinds,
        .classes = classes,
        .values = values,
        .count = 3,
        .x87 = true,
        .x87_constants = constants,
        .x87_constant_count = 1,
    };
    // Every scalar pair, including both words of I128/U128 and the ten meaningful bytes of F80. Vector and mask
    // constants/conversions are not part of this scalar operation; their dedicated operations are tested separately.
    for (uint32_t from = BUSTER_TYPED_CLASS_I8; from < BUSTER_TYPED_CLASSES; from += 1)
    {
        classes[0] = (uint8_t)from;
        values[0] = from == BUSTER_TYPED_CLASS_F32 ? 0x41300000ull : from == BUSTER_TYPED_CLASS_F64 ? 0x4026000000000000ull : from == BUSTER_TYPED_CLASS_F80 ? 0 : 11;
        for (uint32_t to = BUSTER_TYPED_CLASS_I8; to < BUSTER_TYPED_CLASSES; to += 1)
        {
            classes[1] = (uint8_t)to;
            classes[2] = (uint8_t)to;
            const bool unsupported = from >= BUSTER_TYPED_CLASS_VECTOR || to >= BUSTER_TYPED_CLASS_VECTOR;
            const uint64_t expected_low = to == BUSTER_TYPED_CLASS_F32 ? 0x41300000ull : to == BUSTER_TYPED_CLASS_F64 ? 0x4026000000000000ull : to == BUSTER_TYPED_CLASS_F80 ? constants[0] : 11;
            const uint64_t expected_high = to == BUSTER_TYPED_CLASS_F80 ? constants[1] : 0;
            const InterpreterResult result = interpreter_test_run(&function, scratch, 0);
            interpreter_test_expect(tally, unsupported ? result.status == INTERPRETER_INVALID : result.status == INTERPRETER_OK && result.value.low == expected_low && result.value.high == expected_high,
                                    "every scalar conversion pair");
        }
    }
    classes[0] = BUSTER_TYPED_CLASS_F64;
    classes[1] = BUSTER_TYPED_CLASS_U64;
    classes[2] = BUSTER_TYPED_CLASS_U64;
    values[0] = 0x43e0000000000000ull;
    InterpreterResult result = interpreter_test_run(&function, scratch, 0);
    interpreter_test_expect(tally, result.status == INTERPRETER_OK && result.value.low == 0x8000000000000000ull, "unsigned floating conversion above signed range");
    values[0] = 0x7ff0000000000000ull;
    result = interpreter_test_run(&function, scratch, 0);
    interpreter_test_expect(tally, result.status == INTERPRETER_ARITHMETIC, "infinite floating conversion");
}

static void interpreter_test_recursion(InterpreterTestTally* tally, Arena* scratch)
{
    const uint8_t kinds[] = {
        BUSTER_TYPED_LOCAL,
        BUSTER_TYPED_CONST,
        BUSTER_TYPED_LE,
        BUSTER_TYPED_BRANCH_FALSE,
        BUSTER_TYPED_CONST,
        BUSTER_TYPED_RETURN,
        BUSTER_TYPED_LOCAL,
        BUSTER_TYPED_LOCAL,
        BUSTER_TYPED_CONST,
        BUSTER_TYPED_SUB,
        BUSTER_TYPED_CALL,
        BUSTER_TYPED_MUL,
        BUSTER_TYPED_RETURN,
    };
    const uint8_t classes[] = {
        BUSTER_TYPED_CLASS_I64,
        BUSTER_TYPED_CLASS_I64,
        BUSTER_TYPED_CLASS_I32,
        BUSTER_TYPED_CLASS_I32,
        BUSTER_TYPED_CLASS_I64,
        BUSTER_TYPED_CLASS_I64,
        BUSTER_TYPED_CLASS_I64,
        BUSTER_TYPED_CLASS_I64,
        BUSTER_TYPED_CLASS_I64,
        BUSTER_TYPED_CLASS_I64,
        BUSTER_TYPED_CLASS_I64,
        BUSTER_TYPED_CLASS_I64,
        BUSTER_TYPED_CLASS_I64,
    };
    const uint64_t values[] = {
        0,
        1,
        0,
        6,
        1,
        0,
        0,
        0,
        1,
        0,
        0,
        0,
        0,
    };
    const uint8_t local_class = BUSTER_TYPED_CLASS_I64;
    const uint32_t first = 0;
    const uint32_t count = 1;
    const uint8_t variadic = 0;
    const SymbolId symbol = 1;
    const Tier0Function function = {
        .kinds = kinds,
        .classes = classes,
        .values = values,
        .count = BUSTER_ARRAY_LENGTH(kinds),
        .local_classes = &local_class,
        .local_count = 1,
        .parameter_count = 1,
        .call_targets = &symbol,
        .call_first = &first,
        .call_argument_counts = &count,
        .call_variadic = &variadic,
        .argument_classes = &local_class,
        .call_count = 1,
        .argument_count = 1,
    };
    const InterpreterProgram program = {
        .functions = &function,
        .function_symbols = &symbol,
        .function_count = 1,
    };
    const InterpreterValue argument = {
        .low = 10,
    };
    InterpreterResult result;
    bool ok = interpreter_typed_run(&program, 1, &argument, 1, scratch, 0, &result);
    interpreter_test_expect(tally, ok && result.value.low == 3628800, "recursive factorial preserves caller stack");
    InterpreterOptions options = interpreter_default_options();
    options.max_frames = 4;
    ok = interpreter_typed_run(&program, 1, &argument, 1, scratch, &options, &result);
    interpreter_test_expect(tally, !ok && result.status == INTERPRETER_FRAME_LIMIT, "recursive frame limit");
    options = interpreter_default_options();
    options.max_locals = 4;
    ok = interpreter_typed_run(&program, 1, &argument, 1, scratch, &options, &result);
    interpreter_test_expect(tally, !ok && result.status == INTERPRETER_RESOURCE, "recursive local capacity");
    ok = interpreter_typed_run(&program, 1, 0, 0, scratch, 0, &result);
    interpreter_test_expect(tally, !ok && result.status == INTERPRETER_INVALID, "entry argument count");
    Tier0Function mismatched[] = {
        function,
        function,
    };
    const SymbolId symbols[] = {
        1,
        2,
    };
    const SymbolId target = 2;
    const uint8_t floating = BUSTER_TYPED_CLASS_F64;
    mismatched[0].call_targets = &target;
    mismatched[1].local_classes = &floating;
    const InterpreterProgram bad_program = {
        .functions = mismatched,
        .function_symbols = symbols,
        .function_count = 2,
    };
    ok = interpreter_typed_run(&bad_program, 1, &argument, 1, scratch, 0, &result);
    interpreter_test_expect(tally, !ok && result.status == INTERPRETER_INVALID, "callee parameter class mismatch");
}

static void interpreter_test_memory(InterpreterTestTally* tally, Arena* scratch)
{
    uint8_t kinds[] = {
        BUSTER_TYPED_LOCAL_ADDRESS,
        BUSTER_TYPED_CONST,
        BUSTER_TYPED_SET,
        BUSTER_TYPED_LOCAL,
        BUSTER_TYPED_RETURN,
    };
    uint8_t classes[] = {
        BUSTER_TYPED_CLASS_U64,
        BUSTER_TYPED_CLASS_I32,
        BUSTER_TYPED_CLASS_I32,
        BUSTER_TYPED_CLASS_I32,
        BUSTER_TYPED_CLASS_I32,
    };
    uint64_t values[] = {
        0,
        77,
        0,
        0,
        0,
    };
    const uint8_t local_class = BUSTER_TYPED_CLASS_I32;
    Tier0Function function = {
        .kinds = kinds,
        .classes = classes,
        .values = values,
        .count = BUSTER_ARRAY_LENGTH(kinds),
        .local_classes = &local_class,
        .local_count = 1,
    };
    InterpreterResult result = interpreter_test_run(&function, scratch, 0);
    interpreter_test_expect(tally, result.status == INTERPRETER_OK && result.value.low == 77, "pointer writes initialize aliased locals");
    // A seq_cst store can initialize undefined bytes. Its native xchg must not make the typed operation read them.
    values[2] = BUSTER_TYPED_ACCESS_ATOMIC | BUSTER_TYPED_FENCE_SEQ_CST;
    result = interpreter_test_run(&function, scratch, 0);
    interpreter_test_expect(tally, result.status == INTERPRETER_OK && result.value.low == 77, "a seq_cst SET initializes undefined bytes with memory checks enabled");
    kinds[2] = BUSTER_TYPED_STORE;
    kinds[3] = BUSTER_TYPED_RETURN;
    function.count = 4;
    result = interpreter_test_run(&function, scratch, 0);
    interpreter_test_expect(tally, result.status == INTERPRETER_OK && result.value.low == 77, "a seq_cst STORE returns its desired value without reading undefined bytes");
    kinds[2] = BUSTER_TYPED_SET;
    kinds[3] = BUSTER_TYPED_LOCAL;
    values[2] = 0;
    function.kinds = kinds + 3;
    function.classes = classes + 3;
    function.values = values + 3;
    function.count = 2;
    result = interpreter_test_run(&function, scratch, 0);
    interpreter_test_expect(tally, result.status == INTERPRETER_UNDEFINED, "uninitialized local read");
    InterpreterOptions options = interpreter_default_options();
    options.check_undefined = false;
    result = interpreter_test_run(&function, scratch, &options);
    interpreter_test_expect(tally, result.status == INTERPRETER_OK && result.value.low == 0 && result.value.high == 0, "undefined checking can be disabled without changing an unwritten local's zero value");
    const uint8_t load_kinds[] = {
        BUSTER_TYPED_CONST,
        BUSTER_TYPED_LOAD,
        BUSTER_TYPED_RETURN,
    };
    const uint8_t load_classes[] = {
        BUSTER_TYPED_CLASS_U64,
        BUSTER_TYPED_CLASS_I32,
        BUSTER_TYPED_CLASS_I32,
    };
    const uint64_t load_values[] = {
        1,
        0,
        0,
    };
    function.kinds = load_kinds;
    function.classes = load_classes;
    function.values = load_values;
    function.count = 3;
    result = interpreter_test_run(&function, scratch, 0);
    interpreter_test_expect(tally, result.status == INTERPRETER_MEMORY, "unknown pointer rejected before host access");
    uint64_t bytes = 5;
    InterpreterMemory memories[2];
    uint8_t defined[8] = { 0 };
    InterpreterRuntime runtime = {
        .memories = memories,
        .memory_capacity = 2,
        .check_memory = true,
        .check_undefined = true,
    };
    bool added = interpreter_memory_add(&runtime, (uint8_t*)&bytes, 8, defined, false, 1);
    interpreter_test_expect(tally, added, "memory registration");
    const uint64_t address = (uint64_t)(uintptr_t)&bytes;
    interpreter_test_expect(tally, interpreter_memory_access(&runtime, address, 4, true) == INTERPRETER_MEMORY, "readonly write");
    interpreter_test_expect(tally, interpreter_memory_access(&runtime, address + 8, 1, false) == INTERPRETER_MEMORY, "one-past access");
    interpreter_test_expect(tally, interpreter_memory_access(&runtime, address + 7, 2, false) == INTERPRETER_MEMORY, "allocation crossing");
    interpreter_test_expect(tally, interpreter_memory_access(&runtime, UINT64_MAX, 2, false) == INTERPRETER_MEMORY, "address overflow");
    interpreter_test_expect(tally, interpreter_memory_access(&runtime, address, 4, false) == INTERPRETER_UNDEFINED, "defined-byte read checking");
    runtime.recent[interpreter_memory_recent(address)] = runtime.memory_count;
    runtime.evicted[interpreter_memory_recent(address)] = 0;
    interpreter_test_expect(tally, interpreter_memory_access(&runtime, address, 4, false) == INTERPRETER_UNDEFINED, "defined-byte read through a displaced hint");
    interpreter_test_expect(tally, interpreter_memory_access(&runtime, address, 4, true) == INTERPRETER_MEMORY, "read-only write through a displaced hint");
    interpreter_memory_remove_owner(&runtime, 1);
    interpreter_test_expect(tally, interpreter_memory_access(&runtime, address, 1, false) == INTERPRETER_MEMORY, "returned frame allocation lifetime");
    added = interpreter_memory_add(&runtime, (uint8_t*)&bytes, 8, 0, true, 0);
    interpreter_test_expect(tally, interpreter_memory_access(&runtime, address, 4, true) == INTERPRETER_OK, "a reused address has its new registration's permissions");
    interpreter_memory_remove(&runtime, (uint8_t*)&bytes);
    interpreter_test_expect(tally, added && runtime.memory_count == 0, "heap allocation removal");
}

// Both execution modes retain the same objects, bytes and memory permissions. Only checked execution retains the
// byte maps: its representation copies must still transport undefined padding, and an unchecked frame must accept
// a null scalar map without deriving an address from it (#2758).
static void interpreter_test_optional_maps(InterpreterTestTally* tally, Arena* scratch)
{
    const uint8_t local_classes[] = {
        BUSTER_TYPED_CLASS_U64,
        BUSTER_TYPED_CLASS_U64,
        BUSTER_TYPED_CLASS_VOID,
    };
    const uint8_t local_flags[] = {
        0,
        0,
        BUSTER_TYPED_LOCAL_ADDRESS_TAKEN,
    };
    const uint32_t local_sizes[] = {
        0,
        0,
        17,
    };
    const uint8_t local_alignments[] = {
        0,
        0,
        4,
    };
    const Tier0Function function = {
        .local_classes = local_classes,
        .local_flags = local_flags,
        .local_sizes = local_sizes,
        .local_alignments = local_alignments,
        .local_count = BUSTER_ARRAY_LENGTH(local_classes),
        .parameter_count = 1,
    };
    const InterpreterValue argument = {
        .low = UINT64_C(0x123456789abcdef0),
    };
    const InterpreterValue stored = {
        .low = 0x5a,
    };
    uint64_t used[2] = { 0 };
    for (uint32_t checked = 0; checked < 2; checked += 1)
    {
        const uint64_t mark = scratch->length;
        InterpreterValue locals[3] = { 0 };
        uint8_t defined[sizeof(locals)];
        InterpreterMemory memories[4];
        uint64_t read_only = 13;
        InterpreterRuntime runtime = {
            .memories = memories,
            .memory_capacity = BUSTER_ARRAY_LENGTH(memories),
            .check_memory = true,
            .check_undefined = checked != 0,
        };
        const bool added = interpreter_memory_add(&runtime, (uint8_t*)&read_only, sizeof(read_only), 0, false, 0);
        const InterpreterStatus status = interpreter_typed_enter(&function, locals, checked != 0 ? defined : 0, 0, &argument, 1, 0, &runtime, 1, scratch);
        interpreter_test_expect(tally, added && status == INTERPRETER_OK && runtime.memory_count == 4, "optional maps: frame registration succeeds in both modes");
        if (status == INTERPRETER_OK)
        {
            used[checked] = scratch->length - mark;
            const uint64_t parameter = (uintptr_t)&locals[0];
            const uint64_t scalar = (uintptr_t)&locals[1];
            const uint64_t object = locals[2].low;
            bool maps = true;
            for (uint32_t m = 1; m < runtime.memory_count; m += 1)
            {
                maps = maps && ((memories[m].defined != 0) == (checked != 0));
            }
            bool zeroed = locals[1].low == 0 && locals[1].high == 0 && locals[2].high == 0;
            for (uint32_t b = 0; b < local_sizes[2]; b += 1)
            {
                zeroed = zeroed && ((const uint8_t*)(uintptr_t)object)[b] == 0;
            }
            interpreter_test_expect(tally, maps && zeroed && locals[0].low == argument.low && locals[0].high == 0,
                                    "optional maps: parameters and zeroed storage agree, maps exist only with undefined checks");
            const InterpreterStatus unread = checked != 0 ? INTERPRETER_UNDEFINED : INTERPRETER_OK;
            interpreter_test_expect(tally, interpreter_memory_access(&runtime, parameter, 8, false) == INTERPRETER_OK &&
                                          interpreter_memory_access(&runtime, scalar, 8, false) == unread &&
                                          interpreter_memory_access(&runtime, object, 8, false) == unread,
                                    "optional maps: only checked reads diagnose unwritten scalar and object bytes");
            const InterpreterStatus write = interpreter_memory_access(&runtime, object, 1, true);
            interpreter_store_value(object, stored, 1, false);
            const InterpreterStatus copied = interpreter_representation_copy(&runtime, scalar, object, 8, false);
            interpreter_test_expect(tally, write == INTERPRETER_OK && copied == INTERPRETER_OK && locals[1].low == 0x5a &&
                                          interpreter_memory_access(&runtime, scalar, 1, false) == INTERPRETER_OK &&
                                          interpreter_memory_access(&runtime, scalar, 8, false) == unread,
                                    "optional maps: representation copies retain bytes and checked undefined padding");
            interpreter_test_expect(tally, interpreter_memory_access(&runtime, object + 17, 1, false) == INTERPRETER_MEMORY &&
                                          interpreter_memory_access(&runtime, object + 16, 2, true) == INTERPRETER_MEMORY &&
                                          interpreter_memory_access(&runtime, (uintptr_t)&read_only, 8, true) == INTERPRETER_MEMORY && read_only == 13,
                                    "optional maps: exact bounds and read-only permissions remain enforced in both modes");
            interpreter_memory_remove_owner(&runtime, 1);
            interpreter_test_expect(tally, runtime.memory_count == 1 && interpreter_memory_access(&runtime, object, 1, false) == INTERPRETER_MEMORY,
                                    "optional maps: returned-frame storage is inaccessible in both modes");
        }
        arena_pop_to(scratch, mark);
    }
    interpreter_test_expect(tally, used[1] == used[0] + local_sizes[2], "optional maps: unchecked object storage omits exactly its byte map");
}

static void interpreter_test_optional_map_capacity(InterpreterTestTally* tally)
{
    const uint8_t kinds[] = {
        BUSTER_TYPED_CONST,
        BUSTER_TYPED_SET_LOCAL,
        BUSTER_TYPED_LOCAL,
        BUSTER_TYPED_RETURN,
    };
    const uint8_t classes[] = {
        BUSTER_TYPED_CLASS_U64,
        BUSTER_TYPED_CLASS_U64,
        BUSTER_TYPED_CLASS_U64,
        BUSTER_TYPED_CLASS_U64,
    };
    const uint64_t values[] = {
        7,
        0,
        0,
        0,
    };
    const uint8_t local_class = BUSTER_TYPED_CLASS_U64;
    const Tier0Function function = {
        .kinds = kinds,
        .classes = classes,
        .values = values,
        .count = BUSTER_ARRAY_LENGTH(kinds),
        .local_classes = &local_class,
        .local_count = 1,
    };
    InterpreterOptions limits = interpreter_default_options();
    limits.max_frames = 1;
    limits.max_values = 1;
    limits.max_locals = 1024;
    limits.max_memories = 1;
    uint64_t peaks[2] = { 0 };
    for (uint32_t checked = 0; checked < 2; checked += 1)
    {
        Arena scratch = arena_reserve(64ull << 10);
        limits.check_undefined = checked != 0;
        const InterpreterResult result = interpreter_test_run(&function, &scratch, &limits);
        peaks[checked] = scratch.peak;
        interpreter_test_expect(tally, result.status == INTERPRETER_OK && result.value.low == 7 && result.value.high == 0 && result.steps == 4,
                                "optional maps: checked and unchecked typed runs agree on value and steps");
        arena_release(&scratch);
    }
    interpreter_test_expect(tally, peaks[1] == peaks[0] + (uint64_t)limits.max_locals * sizeof(InterpreterValue),
                            "optional maps: unchecked typed run omits the scalar locals' byte map");
    Arena bounded = arena_reserve(64ull << 10);
    bounded.capacity = peaks[0];
    limits.check_undefined = false;
    InterpreterResult result = interpreter_test_run(&function, &bounded, &limits);
    interpreter_test_expect(tally, result.status == INTERPRETER_OK && result.value.low == 7 && bounded.length == 0,
                            "optional maps: unchecked execution fits at its measured arena peak");
    limits.check_undefined = true;
    result = interpreter_test_run(&function, &bounded, &limits);
    interpreter_test_expect(tally, result.status == INTERPRETER_RESOURCE && bounded.length == 0,
                            "optional maps: checked execution still requires its map and releases failed allocations");
    bounded.capacity = peaks[0] != 0 ? peaks[0] - 1 : 0;
    limits.check_undefined = false;
    result = interpreter_test_run(&function, &bounded, &limits);
    interpreter_test_expect(tally, result.status == INTERPRETER_RESOURCE && bounded.length == 0,
                            "optional maps: unchecked execution still obeys its arena bound");
    arena_release(&bounded);
}

// #1059's atomic read/modify/writes as one thread runs them: an addition and an exchange of an int return its old values
// and leave the sum and the operand, a byte's exchange returns its old value as its class normalizes it, and the object
// is checked as a load's and a store's: reading its undefined bytes, a misaligned object and a value that is no
// ATOMIC_RMW's are refused.
static void interpreter_test_atomic_rmw(InterpreterTestTally* tally, Arena* scratch)
{
    // x = 5; old = atomic x += 3 (5, x 8); old += atomic x <- 40 (8, x 40); c = -1; old += atomic c <- 1 (-1); x + old.
    const uint8_t kinds[] = {
        BUSTER_TYPED_LOCAL_ADDRESS,
        BUSTER_TYPED_CONST,
        BUSTER_TYPED_SET,
        BUSTER_TYPED_LOCAL_ADDRESS,
        BUSTER_TYPED_CONST,
        BUSTER_TYPED_ATOMIC_RMW,
        BUSTER_TYPED_LOCAL_ADDRESS,
        BUSTER_TYPED_CONST,
        BUSTER_TYPED_ATOMIC_RMW,
        BUSTER_TYPED_ADD,
        BUSTER_TYPED_LOCAL_ADDRESS,
        BUSTER_TYPED_CONST,
        BUSTER_TYPED_SET,
        BUSTER_TYPED_LOCAL_ADDRESS,
        BUSTER_TYPED_CONST,
        BUSTER_TYPED_ATOMIC_RMW,
        BUSTER_TYPED_CONVERT,
        BUSTER_TYPED_ADD,
        BUSTER_TYPED_LOCAL,
        BUSTER_TYPED_ADD,
        BUSTER_TYPED_RETURN,
    };
    const uint8_t classes[] = {
        BUSTER_TYPED_CLASS_U64,
        BUSTER_TYPED_CLASS_I32,
        BUSTER_TYPED_CLASS_I32,
        BUSTER_TYPED_CLASS_U64,
        BUSTER_TYPED_CLASS_I32,
        BUSTER_TYPED_CLASS_I32,
        BUSTER_TYPED_CLASS_U64,
        BUSTER_TYPED_CLASS_I32,
        BUSTER_TYPED_CLASS_I32,
        BUSTER_TYPED_CLASS_I32,
        BUSTER_TYPED_CLASS_U64,
        BUSTER_TYPED_CLASS_I8,
        BUSTER_TYPED_CLASS_I8,
        BUSTER_TYPED_CLASS_U64,
        BUSTER_TYPED_CLASS_I8,
        BUSTER_TYPED_CLASS_I8,
        BUSTER_TYPED_CLASS_I32,
        BUSTER_TYPED_CLASS_I32,
        BUSTER_TYPED_CLASS_I32,
        BUSTER_TYPED_CLASS_I32,
        BUSTER_TYPED_CLASS_I32,
    };
    uint64_t values[] = {
        0,
        5,
        0,
        0,
        3,
        BUSTER_TYPED_RMW_ADD | BUSTER_TYPED_FENCE_SEQ_CST,
        0,
        40,
        0,
        0,
        1,
        (uint64_t)-1,
        0,
        1,
        1,
        BUSTER_TYPED_FENCE_SEQ_CST,
        0,
        0,
        0,
        0,
        0,
    };
    const uint8_t local_classes[] = {
        BUSTER_TYPED_CLASS_I32,
        BUSTER_TYPED_CLASS_I8,
    };
    Tier0Function function = {
        .kinds = kinds,
        .classes = classes,
        .values = values,
        .count = BUSTER_ARRAY_LENGTH(kinds),
        .local_classes = local_classes,
        .local_count = 2,
    };
    InterpreterResult result = interpreter_test_run(&function, scratch, 0);
    interpreter_test_expect(tally, result.status == INTERPRETER_OK && result.value.low == 52, "atomic addition and exchanges return old values and leave the sum and the operands");
    values[5] = 0x40;
    result = interpreter_test_run(&function, scratch, 0);
    interpreter_test_expect(tally, result.status == INTERPRETER_INVALID, "an atomic read/modify/write of no operation rejected");
    values[5] = BUSTER_TYPED_RMW_ADD | BUSTER_TYPED_FENCE_SEQ_CST;
    // The int's read/modify/write before any store: its bytes are undefined.
    const uint8_t undefined_kinds[] = {
        BUSTER_TYPED_LOCAL_ADDRESS,
        BUSTER_TYPED_CONST,
        BUSTER_TYPED_ATOMIC_RMW,
        BUSTER_TYPED_RETURN,
    };
    const uint8_t undefined_classes[] = {
        BUSTER_TYPED_CLASS_U64,
        BUSTER_TYPED_CLASS_I32,
        BUSTER_TYPED_CLASS_I32,
        BUSTER_TYPED_CLASS_I32,
    };
    const uint64_t undefined_values[] = {
        0,
        3,
        BUSTER_TYPED_RMW_ADD,
        0,
    };
    function.kinds = undefined_kinds;
    function.classes = undefined_classes;
    function.values = undefined_values;
    function.count = BUSTER_ARRAY_LENGTH(undefined_kinds);
    result = interpreter_test_run(&function, scratch, 0);
    interpreter_test_expect(tally, result.status == INTERPRETER_UNDEFINED, "an atomic read/modify/write of undefined bytes diagnosed");
    InterpreterOptions options = interpreter_default_options();
    options.check_undefined = false;
    result = interpreter_test_run(&function, scratch, &options);
    interpreter_test_expect(tally, result.status == INTERPRETER_OK, "an atomic read/modify/write's undefined-byte check can be disabled");
    // An int's addition at a long's address plus one, inside its object but misaligned.
    const uint8_t misaligned_kinds[] = {
        BUSTER_TYPED_LOCAL_ADDRESS,
        BUSTER_TYPED_CONST,
        BUSTER_TYPED_SET,
        BUSTER_TYPED_LOCAL_ADDRESS,
        BUSTER_TYPED_CONST,
        BUSTER_TYPED_PTR_ADD,
        BUSTER_TYPED_CONST,
        BUSTER_TYPED_ATOMIC_RMW,
        BUSTER_TYPED_RETURN,
    };
    const uint8_t misaligned_classes[] = {
        BUSTER_TYPED_CLASS_U64,
        BUSTER_TYPED_CLASS_U64,
        BUSTER_TYPED_CLASS_U64,
        BUSTER_TYPED_CLASS_U64,
        BUSTER_TYPED_CLASS_U64,
        BUSTER_TYPED_CLASS_U64,
        BUSTER_TYPED_CLASS_I32,
        BUSTER_TYPED_CLASS_I32,
        BUSTER_TYPED_CLASS_I32,
    };
    const uint64_t misaligned_values[] = {
        0,
        0,
        0,
        0,
        1,
        1,
        7,
        BUSTER_TYPED_RMW_ADD,
        0,
    };
    const uint8_t long_class = BUSTER_TYPED_CLASS_U64;
    function.kinds = misaligned_kinds;
    function.classes = misaligned_classes;
    function.values = misaligned_values;
    function.count = BUSTER_ARRAY_LENGTH(misaligned_kinds);
    function.local_classes = &long_class;
    function.local_count = 1;
    result = interpreter_test_run(&function, scratch, 0);
    interpreter_test_expect(tally, result.status == INTERPRETER_MEMORY, "a misaligned atomic read/modify/write rejected");
}

// #1059's atomic compare-exchanges as one thread runs them: x = 5; cas x, 5, 9 (5, x 9); cas x, 5, 7 (9, x 9); their
// old values plus x, 23 (21 had the second stored, 15 had the first not), the address in a U64 local the entry names; and
// an address local of another class refused.
static void interpreter_test_atomic_cas(InterpreterTestTally* tally, Arena* scratch)
{
    const uint8_t kinds[] = {
        BUSTER_TYPED_LOCAL_ADDRESS,
        BUSTER_TYPED_CONST,
        BUSTER_TYPED_SET,
        BUSTER_TYPED_LOCAL_ADDRESS,
        BUSTER_TYPED_SET_LOCAL,
        BUSTER_TYPED_CONST,
        BUSTER_TYPED_CONST,
        BUSTER_TYPED_ATOMIC_CAS,
        BUSTER_TYPED_CONST,
        BUSTER_TYPED_CONST,
        BUSTER_TYPED_ATOMIC_CAS,
        BUSTER_TYPED_ADD,
        BUSTER_TYPED_LOCAL_ADDRESS,
        BUSTER_TYPED_LOAD,
        BUSTER_TYPED_ADD,
        BUSTER_TYPED_RETURN,
    };
    const uint8_t classes[] = {
        BUSTER_TYPED_CLASS_U64,
        BUSTER_TYPED_CLASS_I32,
        BUSTER_TYPED_CLASS_I32,
        BUSTER_TYPED_CLASS_U64,
        BUSTER_TYPED_CLASS_U64,
        BUSTER_TYPED_CLASS_I32,
        BUSTER_TYPED_CLASS_I32,
        BUSTER_TYPED_CLASS_I32,
        BUSTER_TYPED_CLASS_I32,
        BUSTER_TYPED_CLASS_I32,
        BUSTER_TYPED_CLASS_I32,
        BUSTER_TYPED_CLASS_I32,
        BUSTER_TYPED_CLASS_U64,
        BUSTER_TYPED_CLASS_I32,
        BUSTER_TYPED_CLASS_I32,
        BUSTER_TYPED_CLASS_I32,
    };
    uint64_t values[] = {
        0,
        5,
        0,
        0,
        1,
        5,
        9,
        BUSTER_TYPED_FENCE_SEQ_CST | UINT64_C(1) << BUSTER_TYPED_CAS_LOCAL_SHIFT,
        5,
        7,
        2 | UINT64_C(1) << BUSTER_TYPED_CAS_LOCAL_SHIFT,
        0,
        0,
        0,
        0,
        0,
    };
    const uint8_t local_classes[] = {
        BUSTER_TYPED_CLASS_I32,
        BUSTER_TYPED_CLASS_U64,
    };
    Tier0Function function = {
        .kinds = kinds,
        .classes = classes,
        .values = values,
        .count = BUSTER_ARRAY_LENGTH(kinds),
        .local_classes = local_classes,
        .local_count = 2,
    };
    InterpreterResult result = interpreter_test_run(&function, scratch, 0);
    interpreter_test_expect(tally, result.status == INTERPRETER_OK && result.value.low == 23,
                            "atomic compare-exchanges return old values and store the desired one where the old one is the expected one alone");
    // The address in local 0, the int itself: no U64's.
    values[10] = 2;
    result = interpreter_test_run(&function, scratch, 0);
    interpreter_test_expect(tally, result.status == INTERPRETER_INVALID, "an atomic compare-exchange whose address's local isn't a U64's rejected");
}

// The memories' disjoint prefix (InterpreterRuntime.disjoint_count, #1229) never changes which memory an access finds,
// the first that holds it: a memory that overlaps one in the prefix stays past it, and the prefix's one, found first,
// decides; a recent match that a removal left pointing at another memory isn't taken; the prefix stops growing at
// BUSTER_INTERPRETER_DISJOINT_PREFIX memories, past which the lookup still finds each; and a removal keeps from the
// prefix exactly the memories it kept from it.
static void interpreter_test_lookup(InterpreterTestTally* tally)
{
    static InterpreterMemory memories[BUSTER_INTERPRETER_DISJOINT_PREFIX + 8];
    static uint8_t cells[BUSTER_INTERPRETER_DISJOINT_PREFIX + 8];
    uint8_t first[16] = { 0 };
    uint8_t second[16] = { 0 };
    uint8_t third[16] = { 0 };
    InterpreterRuntime runtime = {
        .memories = memories,
        .memory_capacity = BUSTER_ARRAY_LENGTH(memories),
        .check_memory = true,
    };
    const uint64_t at_first = (uint64_t)(uintptr_t)first;
    const uint64_t at_second = (uint64_t)(uintptr_t)second;
    const uint64_t at_third = (uint64_t)(uintptr_t)third;
    // 0: first, read-only, and 1: second, writable, are the prefix. 2: a writable view of first's bytes 4 to 8 overlaps
    // it, and from it on nothing joins the prefix: 3: third, and 4: a writable view of first's bytes 8 to 12.
    bool added = interpreter_memory_add(&runtime, first, sizeof(first), 0, false, 1);
    added = added && interpreter_memory_add(&runtime, second, sizeof(second), 0, true, 2);
    added = added && interpreter_memory_add(&runtime, first + 4, 4, 0, true, 3);
    added = added && interpreter_memory_add(&runtime, third, sizeof(third), 0, true, 4);
    added = added && interpreter_memory_add(&runtime, first + 8, 4, 0, true, 5);
    interpreter_test_expect(tally, added && runtime.memory_count == 5 && runtime.disjoint_count == 2, "lookup: from an overlapping memory on, none joins the prefix");
    interpreter_test_expect(tally, interpreter_memory_access(&runtime, at_second, 4, true) == INTERPRETER_OK, "lookup: the prefix's newest memory");
    interpreter_test_expect(tally, interpreter_memory_access(&runtime, at_first + 4, 4, true) == INTERPRETER_MEMORY,
                            "lookup: the first memory that holds a range decides, not a later overlapping one");
    interpreter_test_expect(tally, interpreter_memory_access(&runtime, at_third, 8, true) == INTERPRETER_OK && runtime.recent[interpreter_memory_recent(at_third)] == 3,
                            "lookup: a memory past the prefix, found in order, is the hint");
    // With second removed, index 3, the hint, is the view of first's bytes 8 to 12, past the prefix: first, still
    // before it, decides. The hint is the one at first's bytes 8 to 12's own entry.
    interpreter_memory_remove(&runtime, second);
    runtime.recent[interpreter_memory_recent(at_first + 8)] = 3;
    interpreter_test_expect(tally, runtime.memory_count == 4 && runtime.disjoint_count == 1, "lookup: a removal keeps the prefix's memories it kept");
    interpreter_test_expect(tally, interpreter_memory_access(&runtime, at_first + 8, 4, true) == INTERPRETER_MEMORY,
                            "lookup: a hint past the prefix isn't taken over an earlier memory that holds the range");
    const uint32_t entry = interpreter_memory_recent(at_first + 8);
    runtime.recent[entry] = runtime.memory_count;
    runtime.evicted[entry] = 3;
    interpreter_test_expect(tally, interpreter_memory_access(&runtime, at_first + 8, 4, true) == INTERPRETER_MEMORY,
                            "lookup: a displaced hint past the prefix cannot bypass the first read-only registration");
    // With first removed, its views decide for its bytes 4 to 12, and nothing for its others.
    interpreter_memory_remove(&runtime, first);
    interpreter_test_expect(tally, runtime.memory_count == 3 && runtime.disjoint_count == 0, "lookup: no prefix once its memories are gone");
    interpreter_test_expect(tally, interpreter_memory_access(&runtime, at_first + 4, 4, true) == INTERPRETER_OK &&
                                   interpreter_memory_access(&runtime, at_first + 8, 4, true) == INTERPRETER_OK,
                            "lookup: the views a removal uncovered are found");
    interpreter_test_expect(tally, interpreter_memory_access(&runtime, at_first, 4, false) == INTERPRETER_MEMORY &&
                                   interpreter_memory_access(&runtime, at_second, 1, false) == INTERPRETER_MEMORY,
                            "lookup: a removed memory's bytes");
    for (uint32_t owner = 1; owner <= 5; owner += 1)
    {
        interpreter_memory_remove_owner(&runtime, owner);
    }
    interpreter_test_expect(tally, runtime.memory_count == 0 && runtime.disjoint_count == 0, "lookup: no memories, no prefix");
    // A memory each cell, owner 1 to the prefix's end and 2 past it: the prefix stops at its limit, and every cell is
    // found, before and past it, the last ones by the in-order search.
    bool registered = true;
    for (uint32_t i = 0; registered && i < BUSTER_ARRAY_LENGTH(cells); i += 1)
    {
        registered = interpreter_memory_add(&runtime, cells + i, 1, 0, i % 2 == 0, i < BUSTER_INTERPRETER_DISJOINT_PREFIX ? 1 : 2);
    }
    interpreter_test_expect(tally, registered && runtime.disjoint_count == BUSTER_INTERPRETER_DISJOINT_PREFIX, "lookup: the prefix stops at its limit");
    bool found = registered;
    for (uint32_t i = 0; found && i < BUSTER_ARRAY_LENGTH(cells); i += 1)
    {
        const InterpreterStatus expected = i % 2 == 0 ? INTERPRETER_OK : INTERPRETER_MEMORY;
        found = interpreter_memory_access(&runtime, (uint64_t)(uintptr_t)(cells + i), 1, true) == expected;
    }
    interpreter_test_expect(tally, found, "lookup: each memory found, in the prefix and past it");
    interpreter_memory_remove_owner(&runtime, 2);
    interpreter_test_expect(tally, runtime.memory_count == BUSTER_INTERPRETER_DISJOINT_PREFIX && runtime.disjoint_count == runtime.memory_count,
                            "lookup: removing the memories past the prefix leaves it whole");
    interpreter_memory_remove_owner(&runtime, 1);
}

// A local's entry's facts are decoded once a run, for every entry (interpreter_typed_decode, #2758), but an entry the
// step refuses (a local past the function's, or a class neither the local's nor an object's view) is still refused only
// at its own step: one jumped over refuses nothing, and one run stops the run there, at its entry.
static void interpreter_test_decoded_locals(InterpreterTestTally* tally, Arena* scratch)
{
    const uint8_t local_class = BUSTER_TYPED_CLASS_I32;
    uint8_t kinds[] = {
        BUSTER_TYPED_JUMP,
        BUSTER_TYPED_LOCAL,
        BUSTER_TYPED_CONST,
        BUSTER_TYPED_SET_LOCAL,
        BUSTER_TYPED_LOCAL,
        BUSTER_TYPED_RETURN,
    };
    uint8_t classes[] = {
        BUSTER_TYPED_CLASS_VOID,
        BUSTER_TYPED_CLASS_I32,
        BUSTER_TYPED_CLASS_I32,
        BUSTER_TYPED_CLASS_I32,
        BUSTER_TYPED_CLASS_I32,
        BUSTER_TYPED_CLASS_I32,
    };
    uint64_t values[] = {
        2,
        99,
        7,
        0,
        0,
        0,
    };
    const Tier0Function function = {
        .kinds = kinds,
        .classes = classes,
        .values = values,
        .count = BUSTER_ARRAY_LENGTH(kinds),
        .local_classes = &local_class,
        .local_count = 1,
    };
    InterpreterResult result = interpreter_test_run(&function, scratch, 0);
    interpreter_test_expect(tally, result.status == INTERPRETER_OK && result.value.low == 7 && result.steps == 5, "decoded locals: a refused entry jumped over refuses nothing");
    kinds[0] = BUSTER_TYPED_CONST;
    classes[0] = BUSTER_TYPED_CLASS_I32;
    kinds[2] = BUSTER_TYPED_ADD;
    result = interpreter_test_run(&function, scratch, 0);
    interpreter_test_expect(tally, result.status == INTERPRETER_INVALID && result.entry == 1 && result.steps == 2, "decoded locals: a local past the function's refused at its step");
    kinds[0] = BUSTER_TYPED_JUMP;
    classes[0] = BUSTER_TYPED_CLASS_VOID;
    kinds[2] = BUSTER_TYPED_CONST;
    classes[3] = BUSTER_TYPED_CLASS_I64;
    classes[2] = BUSTER_TYPED_CLASS_I64;
    result = interpreter_test_run(&function, scratch, 0);
    interpreter_test_expect(tally, result.status == INTERPRETER_INVALID && result.entry == 3 && result.steps == 3, "decoded locals: a store of another class refused at its step");
    classes[2] = BUSTER_TYPED_CLASS_I32;
    classes[3] = BUSTER_TYPED_CLASS_I32;
    for (uint32_t checked = 0; checked < 2; checked += 1)
    {
        InterpreterOptions options = interpreter_default_options();
        options.check_undefined = checked != 0;
        result = interpreter_test_run(&function, scratch, &options);
        interpreter_test_expect(tally, result.status == INTERPRETER_OK && result.value.low == 7, "decoded locals: a local's cell stores and loads, checked or not");
    }
}

static void interpreter_test_limits(InterpreterTestTally* tally, Arena* scratch)
{
    uint8_t kind = BUSTER_TYPED_JUMP;
    uint8_t class = BUSTER_TYPED_CLASS_VOID;
    uint64_t value = 0;
    Tier0Function function = {
        .kinds = &kind,
        .classes = &class,
        .values = &value,
        .count = 1,
    };
    InterpreterOptions options = interpreter_default_options();
    options.max_steps = 19;
    InterpreterResult result = interpreter_test_run(&function, scratch, &options);
    interpreter_test_expect(tally, result.status == INTERPRETER_STEP_LIMIT && result.steps == 19, "bounded infinite loop");
    kind = BUSTER_TYPED_ADD;
    class = BUSTER_TYPED_CLASS_I64;
    result = interpreter_test_run(&function, scratch, 0);
    interpreter_test_expect(tally, result.status == INTERPRETER_INVALID, "stack underflow");
    kind = BUSTER_TYPED_JUMP;
    class = BUSTER_TYPED_CLASS_VOID;
    value = UINT64_MAX;
    result = interpreter_test_run(&function, scratch, 0);
    interpreter_test_expect(tally, result.status == INTERPRETER_INVALID, "invalid branch target");
    {
        // An indirect jump to a label (#133), which an interpreted function has no code at: a valid stream, refused.
        const uint8_t indirect_kinds[] = {
            BUSTER_TYPED_CONST,
            BUSTER_TYPED_JUMP_INDIRECT,
            BUSTER_TYPED_RETURN,
        };
        const uint8_t indirect_classes[] = {
            BUSTER_TYPED_CLASS_U64,
            BUSTER_TYPED_CLASS_U64,
            BUSTER_TYPED_CLASS_VOID,
        };
        const uint64_t indirect_values[] = {
            7,
            0,
            0,
        };
        const uint32_t indirect_labels[] = {
            2,
        };
        const Tier0Function indirect = {
            .kinds = indirect_kinds,
            .classes = indirect_classes,
            .values = indirect_values,
            .count = 3,
            .label_entries = indirect_labels,
            .label_count = 1,
        };
        result = interpreter_test_run(&indirect, scratch, 0);
        interpreter_test_expect(tally, tier0_validate(&indirect).error == TIER0_OK && result.status == INTERPRETER_INVALID, "indirect jump refused");
    }
    {
        // A frame's address (#148), whose return address and caller's frame an interpreted function hasn't: a valid
        // stream, refused.
        const uint8_t frame_kinds[] = {
            BUSTER_TYPED_FRAME_ADDRESS,
            BUSTER_TYPED_DISCARD,
            BUSTER_TYPED_RETURN,
        };
        const uint8_t frame_classes[] = {
            BUSTER_TYPED_CLASS_U64,
            BUSTER_TYPED_CLASS_U64,
            BUSTER_TYPED_CLASS_VOID,
        };
        const uint64_t frame_values[] = {
            0,
            0,
            0,
        };
        const Tier0Function frame = {
            .kinds = frame_kinds,
            .classes = frame_classes,
            .values = frame_values,
            .count = 3,
        };
        result = interpreter_test_run(&frame, scratch, 0);
        interpreter_test_expect(tally, tier0_validate(&frame).error == TIER0_OK && result.status == INTERPRETER_INVALID, "frame address refused");
    }
    function.count = 0;
    result = interpreter_test_run(&function, scratch, 0);
    interpreter_test_expect(tally, result.status == INTERPRETER_OK && result.value.low == 0, "empty void function");
    const uint8_t kinds[] = {
        BUSTER_TYPED_CONST,
        BUSTER_TYPED_DUP,
        BUSTER_TYPED_RETURN,
    };
    const uint8_t classes[] = {
        BUSTER_TYPED_CLASS_I32,
        BUSTER_TYPED_CLASS_I32,
        BUSTER_TYPED_CLASS_I32,
    };
    const uint64_t values[] = {
        1,
        0,
        0,
    };
    function.kinds = kinds;
    function.classes = classes;
    function.values = values;
    function.count = 3;
    options = interpreter_default_options();
    options.max_values = 1;
    result = interpreter_test_run(&function, scratch, &options);
    interpreter_test_expect(tally, result.status == INTERPRETER_VALUE_LIMIT, "value stack capacity");
    Arena tiny = arena_reserve(4096);
    result = interpreter_test_run(&function, &tiny, 0);
    interpreter_test_expect(tally, result.status == INTERPRETER_RESOURCE && tiny.length == 0, "arena exhaustion releases scratch");
    arena_release(&tiny);
}

static double interpreter_test_native_mixed(int64_t a, double b, int64_t c, double d)
{
    const double result = (double)a + b + (double)c + d;
    return result;
}

// A callback-taking native's stand-in: it records any entry without invoking or registering the supplied value.
// Refusal tests can therefore prove the host was never entered without risking a signal or exit-handler side effect.
static uint64_t interpreter_test_native_callback_spy(uint64_t value, uint64_t* calls)
{
    *calls += 1;
    return value;
}

static void interpreter_test_native_callbacks(InterpreterTestTally* tally, Arena* scratch)
{
    const uint8_t kinds[] = {
        BUSTER_TYPED_GLOBAL_ADDRESS,
        BUSTER_TYPED_GLOBAL_ADDRESS,
        BUSTER_TYPED_GLOBAL_ADDRESS,
        BUSTER_TYPED_CALL,
        BUSTER_TYPED_RETURN,
    };
    const uint8_t classes[] = {
        BUSTER_TYPED_CLASS_U64,
        BUSTER_TYPED_CLASS_U64,
        BUSTER_TYPED_CLASS_U64,
        BUSTER_TYPED_CLASS_U64,
        BUSTER_TYPED_CLASS_U64,
    };
    uint64_t values[] = { 3, 2, 4, 0, 0 };
    SymbolId target = 3;
    const uint32_t first = 0;
    const uint32_t count = 2;
    const uint8_t variadic = 0;
    const uint8_t arguments[] = { BUSTER_TYPED_CLASS_U64, BUSTER_TYPED_CLASS_U64 };
    Tier0Function functions[] = {
        {
            .call_targets = &target,
            .call_first = &first,
            .call_argument_counts = &count,
            .call_variadic = &variadic,
            .argument_classes = arguments,
            .call_count = 1,
            .argument_count = 2,
        },
        { 0 },
        { 0 },
    };
    const SymbolId symbols[] = { 1, 2, 5 };
    uint64_t tokens[2] = { 0 };
    const uint64_t addresses[] = { (uintptr_t)&tokens[0], (uintptr_t)&tokens[1], (uintptr_t)&tokens[1] };
    uint64_t calls = 0;
    const InterpreterNativeBinding native = { .symbol = 3, .address = (void*)interpreter_test_native_callback_spy };
    const InterpreterBinding binding = { .symbol = 4, .bytes = (uint8_t*)&calls, .size = sizeof(calls), .writable = true };
    InterpreterProgram program = {
        .functions = functions,
        .function_symbols = symbols,
        .function_count = BUSTER_ARRAY_LENGTH(functions),
        .bindings = &binding,
        .binding_count = 1,
        .natives = &native,
        .native_count = 1,
    };
    const SymbolId arguments_symbols[] = { 2, 5, 4, 3 };
    for (uint32_t canonical = 0; canonical < 2; canonical += 1)
    {
        program.function_addresses = canonical != 0 ? addresses : 0;
        for (uint32_t indirect = 0; indirect < 2; indirect += 1)
        {
            const uint32_t start = indirect != 0 ? 0 : 1;
            target = indirect != 0 ? 0 : 3;
            functions[0].kinds = kinds + start;
            functions[0].classes = classes + start;
            functions[0].values = values + start;
            functions[0].count = BUSTER_ARRAY_LENGTH(kinds) - start;
            for (uint32_t a = 0; a < BUSTER_ARRAY_LENGTH(arguments_symbols); a += 1)
            {
                values[1] = arguments_symbols[a];
                calls = 0;
                const uint64_t mark = scratch->length;
                InterpreterResult result;
                const bool ran = interpreter_typed_run(&program, 1, 0, 0, scratch, 0, &result);
                const bool callback = a < 2;
                const uint64_t expected = a == 2 ? (uintptr_t)&calls : (uintptr_t)native.address;
                interpreter_test_expect(tally, callback ? !ran && result.status == INTERPRETER_NATIVE && calls == 0 :
                                                        ran && result.status == INTERPRETER_OK && result.value.low == expected && calls == 1,
                                        "typed native calls refuse function tokens and aliases before host entry; data and native addresses remain accepted");
                interpreter_test_expect(tally, scratch->length == mark, "typed native callback refusal releases scratch");
            }
        }
    }

    target = 3;
    values[1] = 4;
    functions[0].kinds = kinds + 1;
    functions[0].classes = classes + 1;
    functions[0].values = values + 1;
    functions[0].count = BUSTER_ARRAY_LENGTH(kinds) - 1;
    calls = 0;
    InterpreterResult result;
    const bool ordinary = interpreter_typed_run(&program, 1, 0, 0, scratch, 0, &result);
    interpreter_test_expect(tally, ordinary && result.status == INTERPRETER_OK && result.value.low == (uintptr_t)&calls && calls == 1,
                            "typed interpreter still enters an ordinary foreign callee");
    const uint32_t ocl_call = 1;
    functions[0].call_avx512_ocl = &ocl_call;
    functions[0].call_avx512_ocl_count = 1;
    calls = 0;
    const bool ocl = interpreter_typed_run(&program, 1, 0, 0, scratch, 0, &result);
    interpreter_test_expect(tally, !ocl && result.status == INTERPRETER_NATIVE && calls == 0,
                            "typed interpreter refuses AVX-512 OpenCL before entering the foreign callee");
}

static void interpreter_test_native(InterpreterTestTally* tally, Arena* scratch)
{
    const uint8_t kinds[] = {
        BUSTER_TYPED_CONST,
        BUSTER_TYPED_CONST,
        BUSTER_TYPED_CONST,
        BUSTER_TYPED_CONST,
        BUSTER_TYPED_CALL,
        BUSTER_TYPED_RETURN,
    };
    const uint8_t classes[] = {
        BUSTER_TYPED_CLASS_I64,
        BUSTER_TYPED_CLASS_F64,
        BUSTER_TYPED_CLASS_I64,
        BUSTER_TYPED_CLASS_F64,
        BUSTER_TYPED_CLASS_F64,
        BUSTER_TYPED_CLASS_F64,
    };
    const uint64_t values[] = {
        2,
        0x400c000000000000ull,
        4,
        0xbff4000000000000ull,
        0,
        0,
    };
    const SymbolId symbol = 1;
    const SymbolId native_symbol = 2;
    const uint32_t first = 0;
    const uint32_t count = 4;
    const uint8_t variadic = 0;
    const Tier0Function function = {
        .kinds = kinds,
        .classes = classes,
        .values = values,
        .count = BUSTER_ARRAY_LENGTH(kinds),
        .call_targets = &native_symbol,
        .call_first = &first,
        .call_argument_counts = &count,
        .call_variadic = &variadic,
        .argument_classes = classes,
        .call_count = 1,
        .argument_count = 4,
    };
    const InterpreterNativeBinding native = {
        .symbol = native_symbol,
        .address = (void*)interpreter_test_native_mixed,
    };
    InterpreterProgram program = {
        .functions = &function,
        .function_symbols = &symbol,
        .function_count = 1,
        .natives = &native,
        .native_count = 1,
    };
    InterpreterResult result;
    bool ok = interpreter_typed_run(&program, 1, 0, 0, scratch, 0, &result);
    interpreter_test_expect(tally, ok && result.value.low == 0x4020800000000000ull, "typed mixed integer and floating native call");
    program.native_count = 0;
    ok = interpreter_typed_run(&program, 1, 0, 0, scratch, 0, &result);
    interpreter_test_expect(tally, !ok && result.status == INTERPRETER_SYMBOL, "unresolved native symbol");
}

// The static chain's sum with its argument (#148): r10, where a chained call passes it, plus rdi.
static __attribute__((naked, noinline)) int64_t interpreter_test_chain_plus(int64_t x __attribute__((unused)))
{
    __asm__("leaq (%r10,%rdi), %rax\n\tret\n");
}

// A call with a static chain (#148, tier0_call_chain): its argument 0 in r10, which a native callee gets there and an
// interpreted one, whose C parameters don't include it, doesn't; the stack loses it either way.
static void interpreter_test_chain(InterpreterTestTally* tally, Arena* scratch)
{
    // f: 100 + (chain 40 and argument 2 to the native, 42) + (chain 1 and argument 3 to g, 3); g(x) returns x.
    const uint8_t kinds[] = {
        BUSTER_TYPED_CONST,
        BUSTER_TYPED_CONST,
        BUSTER_TYPED_CONST,
        BUSTER_TYPED_CALL,
        BUSTER_TYPED_ADD,
        BUSTER_TYPED_CONST,
        BUSTER_TYPED_CONST,
        BUSTER_TYPED_CALL,
        BUSTER_TYPED_ADD,
        BUSTER_TYPED_RETURN,
    };
    const uint8_t classes[] = {
        BUSTER_TYPED_CLASS_I64,
        BUSTER_TYPED_CLASS_U64,
        BUSTER_TYPED_CLASS_I64,
        BUSTER_TYPED_CLASS_I64,
        BUSTER_TYPED_CLASS_I64,
        BUSTER_TYPED_CLASS_U64,
        BUSTER_TYPED_CLASS_I64,
        BUSTER_TYPED_CLASS_I64,
        BUSTER_TYPED_CLASS_I64,
        BUSTER_TYPED_CLASS_I64,
    };
    const uint64_t values[] = {
        100,
        40,
        2,
        0,
        0,
        1,
        3,
        1,
        0,
        0,
    };
    const uint8_t g_kinds[] = {
        BUSTER_TYPED_LOCAL,
        BUSTER_TYPED_RETURN,
    };
    const uint8_t g_classes[] = {
        BUSTER_TYPED_CLASS_I64,
        BUSTER_TYPED_CLASS_I64,
    };
    const uint64_t g_values[] = {
        0,
        0,
    };
    const uint8_t argument_classes[] = {
        BUSTER_TYPED_CLASS_U64,
        BUSTER_TYPED_CLASS_I64,
        BUSTER_TYPED_CLASS_U64,
        BUSTER_TYPED_CLASS_I64,
    };
    const AbiLocation chain = { .registers = { BUSTER_ABI_R10, BUSTER_ABI_REGISTER_NONE }, .kind = BUSTER_ABI_LOCATION_REGISTERS };
    const AbiLocation first_integer = { .registers = { BUSTER_ABI_RDI, BUSTER_ABI_REGISTER_NONE }, .kind = BUSTER_ABI_LOCATION_REGISTERS };
    const AbiLocation locations[] = {
        chain,
        first_integer,
        chain,
        first_integer,
    };
    const uint8_t local_class = BUSTER_TYPED_CLASS_I64;
    const uint8_t local_flags = 0;
    const SymbolId symbols[] = {
        1,
        2,
    };
    const SymbolId native_symbol = 3;
    const SymbolId targets[] = {
        native_symbol,
        2,
    };
    const uint32_t firsts[] = {
        0,
        2,
    };
    const uint32_t counts[] = {
        2,
        2,
    };
    const uint8_t variadic[] = {
        0,
        0,
    };
    const Tier0Function functions[] = {
        {
            .kinds = kinds,
            .classes = classes,
            .values = values,
            .count = BUSTER_ARRAY_LENGTH(kinds),
            .call_targets = targets,
            .call_first = firsts,
            .call_argument_counts = counts,
            .call_variadic = variadic,
            .argument_locations = locations,
            .argument_classes = argument_classes,
            .call_count = 2,
            .argument_count = 4,
        },
        {
            .kinds = g_kinds,
            .classes = g_classes,
            .values = g_values,
            .count = BUSTER_ARRAY_LENGTH(g_kinds),
            .local_classes = &local_class,
            .local_flags = &local_flags,
            .local_count = 1,
            .parameter_count = 1,
            .parameters = &first_integer,
        },
    };
    const InterpreterNativeBinding native = {
        .symbol = native_symbol,
        .address = (void*)interpreter_test_chain_plus,
    };
    const InterpreterProgram program = {
        .functions = functions,
        .function_symbols = symbols,
        .function_count = 2,
        .natives = &native,
        .native_count = 1,
    };
    InterpreterResult result;
    const bool ok = interpreter_typed_run(&program, 1, 0, 0, scratch, 0, &result);
    interpreter_test_expect(tally, ok && result.value.low == 145, "typed calls with a static chain: r10 to a native, none to an interpreted callee");
}

static void interpreter_test_heap(InterpreterTestTally* tally, Arena* scratch)
{
    const uint8_t kinds[] = {
        BUSTER_TYPED_CONST,
        BUSTER_TYPED_CALL,
        BUSTER_TYPED_SET_LOCAL,
        BUSTER_TYPED_LOCAL,
        BUSTER_TYPED_CONST,
        BUSTER_TYPED_CONST,
        BUSTER_TYPED_CALL,
        BUSTER_TYPED_DISCARD,
        BUSTER_TYPED_LOCAL,
        BUSTER_TYPED_LOAD,
        BUSTER_TYPED_SET_LOCAL,
        BUSTER_TYPED_LOCAL,
        BUSTER_TYPED_CALL,
        BUSTER_TYPED_LOCAL,
        BUSTER_TYPED_RETURN,
    };
    const uint8_t classes[] = {
        BUSTER_TYPED_CLASS_U64,
        BUSTER_TYPED_CLASS_U64,
        BUSTER_TYPED_CLASS_U64,
        BUSTER_TYPED_CLASS_U64,
        BUSTER_TYPED_CLASS_I32,
        BUSTER_TYPED_CLASS_U64,
        BUSTER_TYPED_CLASS_U64,
        BUSTER_TYPED_CLASS_U64,
        BUSTER_TYPED_CLASS_U64,
        BUSTER_TYPED_CLASS_U64,
        BUSTER_TYPED_CLASS_U64,
        BUSTER_TYPED_CLASS_U64,
        BUSTER_TYPED_CLASS_VOID,
        BUSTER_TYPED_CLASS_U64,
        BUSTER_TYPED_CLASS_U64,
    };
    const uint64_t values[] = {
        8,
        0,
        0,
        0,
        0x5a,
        8,
        1,
        0,
        0,
        0,
        1,
        0,
        2,
        1,
        0,
    };
    const uint8_t local_classes[] = {
        BUSTER_TYPED_CLASS_U64,
        BUSTER_TYPED_CLASS_U64,
    };
    const SymbolId symbol = 1;
    const SymbolId targets[] = {
        2,
        3,
        4,
    };
    const uint32_t first[] = {
        0,
        1,
        4,
    };
    const uint32_t counts[] = {
        1,
        3,
        1,
    };
    const uint8_t variadic[] = {
        0,
        0,
        0,
    };
    const uint8_t arguments[] = {
        BUSTER_TYPED_CLASS_U64,
        BUSTER_TYPED_CLASS_U64,
        BUSTER_TYPED_CLASS_I32,
        BUSTER_TYPED_CLASS_U64,
        BUSTER_TYPED_CLASS_U64,
    };
    const Tier0Function function = {
        .kinds = kinds,
        .classes = classes,
        .values = values,
        .count = BUSTER_ARRAY_LENGTH(kinds),
        .local_classes = local_classes,
        .local_count = 2,
        .call_targets = targets,
        .call_first = first,
        .call_argument_counts = counts,
        .call_variadic = variadic,
        .argument_classes = arguments,
        .call_count = 3,
        .argument_count = 5,
    };
    const InterpreterNativeBinding natives[] = {
        {
            .symbol = 2,
            .address = (void*)malloc,
            .flags = BUSTER_INTERPRETER_NATIVE_ALLOCATE,
        },
        {
            .symbol = 3,
            .address = (void*)memset,
            .flags = BUSTER_INTERPRETER_NATIVE_SET,
        },
        {
            .symbol = 4,
            .address = (void*)free,
            .flags = BUSTER_INTERPRETER_NATIVE_FREE,
        },
    };
    const InterpreterProgram program = {
        .functions = &function,
        .function_symbols = &symbol,
        .function_count = 1,
        .natives = natives,
        .native_count = BUSTER_ARRAY_LENGTH(natives),
    };
    InterpreterResult result;
    const bool ok = interpreter_typed_run(&program, 1, 0, 0, scratch, 0, &result);
    interpreter_test_expect(tally, ok && result.value.low == 0x5a5a5a5a5a5a5a5aull, "typed malloc memset load and free with allocation checks");
}

static void interpreter_test_mappings(InterpreterTestTally* tally, Arena* scratch)
{
    const Tier0Function functions[] = {
        { 0 },
        { 0 },
    };
    SymbolId symbols[] = {
        1,
        2,
    };
    uint64_t bytes = 0;
    InterpreterBinding bindings[] = {
        {
            .symbol = 3,
            .bytes = (uint8_t*)&bytes,
            .size = sizeof(bytes),
            .writable = true,
        },
        {
            .symbol = 4,
            .bytes = (uint8_t*)&bytes,
            .size = sizeof(bytes),
            .writable = true,
        },
    };
    InterpreterNativeBinding natives[] = {
        {
            .symbol = 5,
            .address = (void*)interpreter_test_native_mixed,
        },
        {
            .symbol = 6,
            .address = (void*)interpreter_test_native_mixed,
        },
    };
    const InterpreterProgram program = {
        .functions = functions,
        .function_symbols = symbols,
        .function_count = BUSTER_ARRAY_LENGTH(functions),
        .bindings = bindings,
        .binding_count = BUSTER_ARRAY_LENGTH(bindings),
        .natives = natives,
        .native_count = BUSTER_ARRAY_LENGTH(natives),
    };
    InterpreterResult result;
    bool ok = interpreter_typed_run(&program, 1, 0, 0, scratch, 0, &result);
    interpreter_test_expect(tally, ok && result.status == INTERPRETER_OK, "distinct IDs may alias memory and native addresses");
    SymbolId* ids[] = {
        &symbols[0],
        &symbols[1],
        &bindings[0].symbol,
        &bindings[1].symbol,
        &natives[0].symbol,
        &natives[1].symbol,
    };
    const SymbolId reserved[] = {
        0,
        UINT32_MAX,
    };
    for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(ids); i += 1)
    {
        const SymbolId saved = *ids[i];
        for (uint32_t r = 0; r < BUSTER_ARRAY_LENGTH(reserved); r += 1)
        {
            *ids[i] = reserved[r];
            const uint64_t mark = scratch->length;
            ok = interpreter_typed_run(&program, 1, 0, 0, scratch, 0, &result);
            interpreter_test_expect(tally, !ok && result.status == INTERPRETER_INVALID && scratch->length == mark, "reserved IDs rejected before execution");
        }
        *ids[i] = saved;
    }
    for (uint32_t i = 1; i < BUSTER_ARRAY_LENGTH(ids); i += 1)
    {
        const SymbolId saved = *ids[i];
        for (uint32_t p = 0; p < i; p += 1)
        {
            *ids[i] = *ids[p];
            ok = interpreter_typed_run(&program, 1, 0, 0, scratch, 0, &result);
            interpreter_test_expect(tally, !ok && result.status == INTERPRETER_INVALID, "duplicate and cross-kind IDs rejected before execution");
        }
        *ids[i] = saved;
    }
    interpreter_test_expect(tally, interpreter_mappings_valid(0, 0, 0, 0, 0, 0, 0), "empty mapping slices");
    interpreter_test_expect(tally, !interpreter_mappings_valid(symbols, 1, 0, 0, 0, 0, 0), "undersized function-symbol stride");
    interpreter_test_expect(tally, !interpreter_mappings_valid((const void*)(uintptr_t)(UINT64_MAX - 3), 1, sizeof(SymbolId), 0, 0, 0, 0), "function-symbol address overflow");
}

static void interpreter_test_function_addresses(InterpreterTestTally* tally, Arena* scratch)
{
    uint8_t kinds[] = {
        BUSTER_TYPED_GLOBAL_ADDRESS,
        BUSTER_TYPED_RETURN,
        BUSTER_TYPED_EQ,
        BUSTER_TYPED_RETURN,
    };
    uint8_t classes[] = {
        BUSTER_TYPED_CLASS_U64,
        BUSTER_TYPED_CLASS_U64,
        BUSTER_TYPED_CLASS_I32,
        BUSTER_TYPED_CLASS_I32,
    };
    uint64_t values[] = {
        2,
        0,
        0,
        0,
    };
    Tier0Function functions[] = {
        {
            .kinds = kinds,
            .classes = classes,
            .values = values,
            .count = 2,
        },
        { 0 },
    };
    const SymbolId symbols[] = {
        1,
        2,
    };
    const InterpreterNativeBinding native = {
        .symbol = 3,
        .address = (void*)interpreter_test_native_mixed,
    };
    uint64_t bytes = 7;
    const InterpreterBinding binding = {
        .symbol = 4,
        .bytes = (uint8_t*)&bytes,
        .size = sizeof(bytes),
        .writable = true,
    };
    const InterpreterProgram program = {
        .functions = functions,
        .function_symbols = symbols,
        .function_count = BUSTER_ARRAY_LENGTH(functions),
        .bindings = &binding,
        .binding_count = 1,
        .natives = &native,
        .native_count = 1,
    };
    const uint64_t addresses[] = {
        (uint64_t)(uintptr_t)&functions[1],
        (uint64_t)(uintptr_t)native.address,
        (uint64_t)(uintptr_t)binding.bytes,
    };
    InterpreterResult result;
    for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(addresses); i += 1)
    {
        values[0] = i + 2;
        const bool ok = interpreter_typed_run(&program, 1, 0, 0, scratch, 0, &result);
        interpreter_test_expect(tally, ok && result.value.low == addresses[i] && result.value.high == 0, "function native and data addresses retain identity on return");
    }
    functions[0].count = 4;
    kinds[1] = BUSTER_TYPED_GLOBAL_ADDRESS;
    for (uint32_t symbol = 2; symbol <= 3; symbol += 1)
    {
        values[0] = symbol;
        values[1] = symbol;
        const bool ok = interpreter_typed_run(&program, 1, 0, 0, scratch, 0, &result);
        interpreter_test_expect(tally, ok && result.value.low == 1, "repeated function address compares equal");
    }
    values[0] = 2;
    values[1] = 3;
    bool ok = interpreter_typed_run(&program, 1, 0, 0, scratch, 0, &result);
    interpreter_test_expect(tally, ok && result.value.low == 0, "internal and native function addresses differ");
    functions[0].count = 2;
    kinds[1] = BUSTER_TYPED_RETURN;
    values[0] = 99;
    ok = interpreter_typed_run(&program, 1, 0, 0, scratch, 0, &result);
    interpreter_test_expect(tally, !ok && result.status == INTERPRETER_SYMBOL, "unknown address symbol");
    kinds[0] = BUSTER_TYPED_GLOBAL;
    for (uint32_t symbol = 2; symbol <= 3; symbol += 1)
    {
        values[0] = symbol;
        ok = interpreter_typed_run(&program, 1, 0, 0, scratch, 0, &result);
        interpreter_test_expect(tally, !ok && result.status == INTERPRETER_SYMBOL, "function identity does not grant global data access");
    }
}

// A typed run's symbols (InterpreterTypedSymbol, #2758) where two data symbols share an entry: their globals read in turn,
// each filling the entry the other held, give each one's bytes, and a symbol of that entry that names nothing stays
// INTERPRETER_SYMBOL after the entry held a symbol that names something.
static void interpreter_test_symbols(InterpreterTestTally* tally, Arena* scratch)
{
    const SymbolId first = 30;
    const uint32_t entry = interpreter_typed_symbol_entry(first);
    SymbolId second = first + 1;
    while (interpreter_typed_symbol_entry(second) != entry)
    {
        second += 1;
    }
    SymbolId third = second + 1;
    while (interpreter_typed_symbol_entry(third) != entry)
    {
        third += 1;
    }
    uint8_t kinds[] = {
        BUSTER_TYPED_GLOBAL,
        BUSTER_TYPED_GLOBAL,
        BUSTER_TYPED_ADD,
        BUSTER_TYPED_GLOBAL,
        BUSTER_TYPED_MUL,
        BUSTER_TYPED_RETURN,
    };
    uint8_t classes[] = {
        BUSTER_TYPED_CLASS_U8,
        BUSTER_TYPED_CLASS_U8,
        BUSTER_TYPED_CLASS_U8,
        BUSTER_TYPED_CLASS_U8,
        BUSTER_TYPED_CLASS_U8,
        BUSTER_TYPED_CLASS_U8,
    };
    uint64_t values[] = {
        first,
        second,
        0,
        first,
        0,
        0,
    };
    const Tier0Function function = {
        .kinds = kinds,
        .classes = classes,
        .values = values,
        .count = BUSTER_ARRAY_LENGTH(kinds),
    };
    const SymbolId symbols[] = {
        1,
    };
    uint8_t bytes[] = {
        3,
        5,
    };
    const InterpreterBinding bindings[] = {
        {
            .symbol = first,
            .bytes = &bytes[0],
            .size = 1,
        },
        {
            .symbol = second,
            .bytes = &bytes[1],
            .size = 1,
        },
    };
    const InterpreterProgram program = {
        .functions = &function,
        .function_symbols = symbols,
        .function_count = 1,
        .bindings = bindings,
        .binding_count = BUSTER_ARRAY_LENGTH(bindings),
    };
    InterpreterResult result;
    bool ok = interpreter_typed_run(&program, 1, 0, 0, scratch, 0, &result);
    interpreter_test_expect(tally, ok && result.value.low == (3 + 5) * 3, "globals sharing a run's symbol entry each give their own bytes");
    // The third symbol, which names nothing, at the second's place: the entry the first holds then answers for none.
    values[1] = third;
    ok = interpreter_typed_run(&program, 1, 0, 0, scratch, 0, &result);
    interpreter_test_expect(tally, !ok && result.status == INTERPRETER_SYMBOL, "a global naming nothing stays unresolved in a shared entry");
}

static void interpreter_test_guarded(InterpreterTestTally* tally, Arena* scratch)
{
    const uint32_t counts[] = {
        0,
        1,
        2,
        15,
        16,
        17,
        63,
        64,
        65,
    };
    const uint64_t page = (uint64_t)sysconf(_SC_PAGESIZE);
    uint8_t* mapping = mmap(0, page * 6, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    bool protected = mapping != MAP_FAILED;
    if (protected)
    {
        protected = mprotect(mapping + page, page, PROT_NONE) == 0 && mprotect(mapping + 3 * page, page, PROT_NONE) == 0 && mprotect(mapping + 5 * page, page, PROT_NONE) == 0;
    }
    interpreter_test_expect(tally, protected, "guarded input allocation");
    for (uint32_t c = 0; protected && c < BUSTER_ARRAY_LENGTH(counts); c += 1)
    {
        const uint32_t count = counts[c];
        uint8_t* kinds = mapping + page - count;
        uint8_t* classes = mapping + 3 * page - count;
        uint64_t* values = (uint64_t*)(mapping + 5 * page - (uint64_t)count * 8);
        for (uint32_t i = 0; i < count; i += 1)
        {
            kinds[i] = i % 2 == 0 ? BUSTER_TYPED_CONST : BUSTER_TYPED_DISCARD;
            classes[i] = BUSTER_TYPED_CLASS_I32;
            values[i] = i;
        }
        if (count % 2 != 0)
        {
            kinds[count - 1] = BUSTER_TYPED_RETURN;
            classes[count - 1] = BUSTER_TYPED_CLASS_VOID;
        }
        const Tier0Function function = {
            .kinds = kinds,
            .classes = classes,
            .values = values,
            .count = count,
        };
        const InterpreterResult result = interpreter_test_run(&function, scratch, 0);
        interpreter_test_expect(tally, result.status == INTERPRETER_OK, "exact unpadded columns at guarded tails");
    }
    if (mapping != MAP_FAILED)
    {
        munmap(mapping, page * 6);
    }
}

static void interpreter_test_programs(InterpreterTestTally* tally, Arena* scratch, uint64_t seed, uint32_t count)
{
    Arena arena = arena_reserve(1ull << 30);
    Tier0Tables tables;
    bool ready = x86_encoder_initialize() && x86_semantics_initialize() && tier0_initialize() && tier0_tables_open(&tables);
    interpreter_test_expect(tally, ready, "generated-program tables");
    Tier0TestCode* code = BUSTER_ARENA_PUSH_ARRAY(&arena, Tier0TestCode, 1);
    uint8_t* code_bytes = BUSTER_ARENA_PUSH_ARRAY(&arena, uint8_t, BUSTER_TIER0_TEST_CODE_BYTES);
    uint8_t* globals = BUSTER_ARENA_PUSH_ARRAY(&arena, uint8_t, BUSTER_TIER0_GENERATE_MAX_GLOBALS * BUSTER_TIER0_GENERATE_ARRAY_ELEMENTS * 8 + 64);
    const bool allocated = code != 0 && code_bytes != 0 && globals != 0;
    interpreter_test_expect(tally, allocated, "generated-program memory");
    const Tier0ProgramOptions shape = {
        .functions = 4,
        .statements = 16,
        .expression_nodes = 14,
        .calls = true,
        .loops = true,
        .floating = true,
        .pointers = true,
        .defined = true,
    };
    for (uint32_t p = 0; ready && allocated && p < count; p += 1)
    {
        const uint64_t mark = arena.length;
        const uint64_t program_seed = seed + p;
        Tier0Program* source = BUSTER_ARENA_PUSH_ARRAY(&arena, Tier0Program, 1);
        Tier0Functions* functions = BUSTER_ARENA_PUSH_ARRAY(&arena, Tier0Functions, 1);
        bool ok = source != 0 && functions != 0 && tier0_generate_program(source, &arena, program_seed, shape, "oracle_");
        ok = ok && tier0_program_functions(source, &tables, &arena, functions);
        interpreter_test_expect(tally, ok, "generated typed streams");
        Tier0TestTally native_tally = { 0 };
        if (ok)
        {
            *code = (Tier0TestCode){
                .code = code_bytes,
            };
            ok = tier0_test_build(&native_tally, functions, &arena, code, program_seed);
            interpreter_test_expect(tally, ok && native_tally.failures == 0, "both Tier 0 compilers agree");
        }
        if (ok)
        {
            const Tier0TestData data = tier0_test_layout(source);
            uint64_t inputs[BUSTER_TIER0_TEST_INPUTS][3];
            tier0_test_inputs(program_seed, inputs);
            Tier0TestOutcome native[BUSTER_TIER0_TEST_INPUTS];
            int status = 0;
            ok = tier0_test_run(source, code, &data, inputs, native, &status);
            interpreter_test_expect(tally, ok, "generated native program executes");
            InterpreterBinding bindings[BUSTER_TIER0_GENERATE_MAX_GLOBALS];
            SymbolId symbols[BUSTER_TIER0_GENERATE_MAX_FUNCTIONS];
            for (uint32_t g = 0; g < source->global_count; g += 1)
            {
                bindings[g] = (InterpreterBinding){
                    .symbol = g + 1,
                    .bytes = globals + data.offsets[g],
                    .size = (uint64_t)tier0_class_bytes(source->global_classes[g]) * source->global_elements[g],
                    .writable = true,
                };
            }
            for (uint32_t f = 0; f < source->function_count; f += 1)
            {
                symbols[f] = source->global_count + f + 1;
            }
            const InterpreterProgram program = {
                .functions = functions->functions,
                .function_symbols = symbols,
                .function_count = source->function_count,
                .bindings = bindings,
                .binding_count = source->global_count,
            };
            InterpreterOptions limits = interpreter_default_options();
            // The existing generator and native loader deliberately initialize every local to zero.
            limits.check_undefined = false;
            for (uint32_t r = 0; ok && r < BUSTER_TIER0_TEST_INPUTS; r += 1)
            {
                tier0_test_initial(source, &data, globals);
                InterpreterValue arguments[3] = { 0 };
                for (uint32_t a = 0; a < 3; a += 1)
                {
                    arguments[a].low = inputs[r][a];
                }
                InterpreterResult result;
                const uint32_t parameters = functions->functions[source->function_count - 1].parameter_count;
                const bool ran = interpreter_typed_run(&program, symbols[source->function_count - 1], arguments, parameters, scratch, &limits, &result);
                const uint64_t hash = tier0_test_hash(globals, data.size);
                const bool same = ran && result.value.low == native[r].result && hash == native[r].globals;
                if (!same && tally->failures < 20)
                {
                    fprintf(stderr, "test-interpreter: seed %" PRIu64 " input %u status %u function %u entry %u, result %016" PRIx64 " expected %016" PRIx64 "\n", program_seed, r, (unsigned)result.status, result.function, result.entry, result.value.low, native[r].result);
                }
                interpreter_test_expect(tally, same, "production oracle agrees with native result and global bytes");
            }
        }
        arena_pop_to(&arena, mark);
    }
    if (ready)
    {
        tier0_tables_close(&tables);
    }
    arena_release(&arena);
}

static void interpreter_test_text_native(InterpreterTestTally* tally, Arena* scratch)
{
    Arena source = arena_reserve(1ull << 20);
    Arena arena = arena_reserve(32ull << 20);
    String8 text = { 0 };
    bool ok = ir_parse_test_read("tests/ir/tier0-add.ir", &source, &text);
    IrFunction parsed = { 0 };
    if (ok)
    {
        const IrParseResult result = ir_parse(text, &arena, scratch, &parsed);
        ok = result.error == IR_PARSE_OK;
    }
    interpreter_test_expect(tally, ok, "handwritten IR fixture parses");
    const uint8_t kinds[] = {
        BUSTER_TYPED_LOCAL,
        BUSTER_TYPED_LOCAL,
        BUSTER_TYPED_ADD,
        BUSTER_TYPED_RETURN,
    };
    const uint8_t classes[] = {
        BUSTER_TYPED_CLASS_I64,
        BUSTER_TYPED_CLASS_I64,
        BUSTER_TYPED_CLASS_I64,
        BUSTER_TYPED_CLASS_I64,
    };
    const uint64_t values[] = {
        0,
        1,
        0,
        0,
    };
    const uint8_t locals[] = {
        BUSTER_TYPED_CLASS_I64,
        BUSTER_TYPED_CLASS_I64,
    };
    const uint8_t flags[] = {
        0,
        0,
    };
    const AbiLocation parameters[] = {
        {
            .registers = {
                BUSTER_ABI_RDI,
                BUSTER_ABI_REGISTER_NONE,
            },
            .kind = BUSTER_ABI_LOCATION_REGISTERS,
        },
        {
            .registers = {
                BUSTER_ABI_RSI,
                BUSTER_ABI_REGISTER_NONE,
            },
            .kind = BUSTER_ABI_LOCATION_REGISTERS,
        },
    };
    const Tier0Function typed = {
        .kinds = kinds,
        .classes = classes,
        .values = values,
        .count = 4,
        .local_classes = locals,
        .local_flags = flags,
        .local_count = 2,
        .parameter_count = 2,
        .parameters = parameters,
        .result = {
            .kind = BUSTER_ABI_RESULT_REGISTERS,
            .part_bytes = 8,
            .registers = {
                BUSTER_ABI_RAX,
                BUSTER_ABI_REGISTER_NONE,
                BUSTER_ABI_REGISTER_NONE,
                BUSTER_ABI_REGISTER_NONE,
            },
        },
    };
    Tier0Functions* functions = BUSTER_ARENA_PUSH_ARRAY(&arena, Tier0Functions, 1);
    Tier0TestCode* code = BUSTER_ARENA_PUSH_ARRAY(&arena, Tier0TestCode, 1);
    uint8_t* code_bytes = BUSTER_ARENA_PUSH_ARRAY(&arena, uint8_t, BUSTER_TIER0_TEST_CODE_BYTES);
    Tier0Program* generated = BUSTER_ARENA_PUSH_ARRAY(&arena, Tier0Program, 1);
    ok = ok && functions != 0 && code != 0 && code_bytes != 0 && generated != 0;
    if (ok)
    {
        *functions = (Tier0Functions){
            .count = 1,
        };
        functions->functions[0] = typed;
        *code = (Tier0TestCode){
            .code = code_bytes,
        };
        *generated = (Tier0Program){
            .function_count = 1,
        };
        Tier0TestTally native_tally = { 0 };
        ok = x86_encoder_initialize() && x86_semantics_initialize() && tier0_initialize() && tier0_test_build(&native_tally, functions, &arena, code, 175);
        interpreter_test_expect(tally, ok && native_tally.failures == 0, "handwritten equivalent typed function compiles in both paths");
    }
    if (ok)
    {
        const Tier0TestData data = { 0 };
        uint64_t inputs[BUSTER_TIER0_TEST_INPUTS][3];
        tier0_test_inputs(175, inputs);
        Tier0TestOutcome native[BUSTER_TIER0_TEST_INPUTS];
        int status = 0;
        ok = tier0_test_run(generated, code, &data, inputs, native, &status);
        interpreter_test_expect(tally, ok, "handwritten typed function executes natively");
        const IrInterpreterFunction function = {
            .symbol = 1,
            .function = &parsed,
        };
        const IrInterpreterProgram program = {
            .functions = &function,
            .function_count = 1,
        };
        for (uint32_t r = 0; ok && r < BUSTER_TIER0_TEST_INPUTS; r += 1)
        {
            const InterpreterValue arguments[] = {
                {
                    .low = inputs[r][0],
                },
                {
                    .low = inputs[r][1],
                },
            };
            const InterpreterResult result = ir_interpret(&program, 1, arguments, 2, 0, scratch);
            interpreter_test_expect(tally, result.status == INTERPRETER_OK && result.value.low == native[r].result, "text IR oracle agrees with both Tier 0 compilers and native output");
        }
    }
    arena_release(&arena);
    arena_release(&source);
}

#include "interpreter_copy_test.c"
#include "interpreter_object_test.c"
#include "interpreter_wide_test.c"

// The scalar transfers interpreter.c's loads, stores and locals take (#2758): interpreter_load_value and
// interpreter_store_value against memcpy of the value's low bytes, plain and volatile, at every size from 1 to 16 and
// every offset in a line, the store's neighbouring bytes left alone, and interpreter_define_bytes against memset.
static void interpreter_test_scalar_bytes(InterpreterTestTally* tally)
{
    uint8_t memory[64];
    uint8_t expected[64];
    uint64_t state = UINT64_C(0x9e3779b97f4a7c15);
    for (uint32_t b = 0; b < sizeof(memory); b += 1)
    {
        state = state * UINT64_C(6364136223846793005) + UINT64_C(1442695040888963407);
        memory[b] = (uint8_t)(state >> 56);
    }
    bool loads = true;
    bool stores = true;
    bool defines = true;
    for (uint32_t bytes = 1; bytes <= 16; bytes += 1)
    {
        for (uint32_t offset = 0; offset < 32; offset += 1)
        {
            for (uint32_t observable = 0; observable < 2; observable += 1)
            {
                InterpreterValue reference = { 0 };
                memcpy(&reference, memory + offset, bytes);
                const InterpreterValue loaded = interpreter_load_value((uintptr_t)(memory + offset), bytes, observable != 0);
                loads = loads && loaded.low == reference.low && loaded.high == reference.high;
                state = state * UINT64_C(6364136223846793005) + UINT64_C(1442695040888963407);
                const InterpreterValue stored = {
                    .low = state,
                    .high = state * UINT64_C(0xff51afd7ed558ccd),
                };
                memcpy(expected, memory, sizeof(memory));
                memcpy(expected + offset, &stored, bytes);
                interpreter_store_value((uintptr_t)(memory + offset), stored, bytes, observable != 0);
                stores = stores && memcmp(memory, expected, sizeof(memory)) == 0;
            }
        }
    }
    for (uint32_t bytes = 0; bytes <= 40; bytes += 1)
    {
        for (uint32_t offset = 0; offset < 16; offset += 1)
        {
            uint8_t defined[64] = { 0 };
            uint8_t reference[64] = { 0 };
            memset(reference + offset, 1, bytes);
            interpreter_define_bytes(defined + offset, bytes);
            defines = defines && memcmp(defined, reference, sizeof(defined)) == 0;
        }
    }
    interpreter_test_expect(tally, loads, "scalar loads take a value's low bytes, plain and volatile");
    interpreter_test_expect(tally, stores, "scalar stores write a value's low bytes alone, plain and volatile");
    interpreter_test_expect(tally, defines, "defined bytes are marked as memset marks them");
}

static int run_interpreter_tests(int argc, char** argv)
{
    uint64_t seed = 176;
    uint32_t count = 32;
    bool valid = true;
    for (int i = 0; i < argc && valid; i += 1)
    {
        if ((strcmp(argv[i], "--seed") == 0 || strcmp(argv[i], "--count") == 0) && i + 1 < argc)
        {
            const bool is_seed = strcmp(argv[i], "--seed") == 0;
            char* end = 0;
            errno = 0;
            const uint64_t value = strtoull(argv[++i], &end, 0);
            valid = errno == 0 && end != argv[i] && *end == 0 && argv[i][0] != '-' && (is_seed || (value != 0 && value <= 100000));
            if (valid && is_seed)
            {
                seed = value;
            }
            else if (valid)
            {
                count = (uint32_t)value;
            }
        }
        else
        {
            valid = false;
        }
    }
    int result = 1;
    if (!valid)
    {
        fprintf(stderr, "usage: test-interpreter [--seed N] [--count N]\n");
    }
    else
    {
        InterpreterTestTally tally = { 0 };
        Arena scratch = arena_reserve(16ull << 20);
        interpreter_test_arithmetic(&tally, &scratch);
        interpreter_test_conversions(&tally, &scratch);
        interpreter_test_recursion(&tally, &scratch);
        interpreter_test_memory(&tally, &scratch);
        interpreter_test_optional_maps(&tally, &scratch);
        interpreter_test_optional_map_capacity(&tally);
        interpreter_test_scalar_bytes(&tally);
        interpreter_test_atomic_rmw(&tally, &scratch);
        interpreter_test_atomic_cas(&tally, &scratch);
        interpreter_test_lookup(&tally);
        interpreter_test_copy(&tally, &scratch);
        interpreter_test_objects(&tally, &scratch);
        interpreter_test_wide(&tally, &scratch);
        interpreter_test_limits(&tally, &scratch);
        interpreter_test_decoded_locals(&tally, &scratch);
        interpreter_test_native(&tally, &scratch);
        interpreter_test_native_callbacks(&tally, &scratch);
        interpreter_test_chain(&tally, &scratch);
        interpreter_test_heap(&tally, &scratch);
        interpreter_test_mappings(&tally, &scratch);
        interpreter_test_function_addresses(&tally, &scratch);
        interpreter_test_symbols(&tally, &scratch);
        interpreter_test_guarded(&tally, &scratch);
        interpreter_test_text_native(&tally, &scratch);
        interpreter_test_programs(&tally, &scratch, seed, count);
        arena_release(&scratch);
        printf("test-interpreter: %" PRIu64 " checks, %" PRIu64 " failed\n", tally.checks, tally.failures);
        result = tally.failures != 0;
    }
    return result;
}
