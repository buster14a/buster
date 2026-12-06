// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Independent C callees and the host libc exercise the interpreter's native boundary. The mixed variadic fixture
// reads its own va_list, including both register classes, overflow slots, and aligned i128/long-double arguments.

#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>

typedef struct InterpreterNativeTestTally InterpreterNativeTestTally;
struct InterpreterNativeTestTally
{
    uint64_t checks;
    uint64_t failures;
};

static void interpreter_native_test_expect(InterpreterNativeTestTally* tally, bool condition, const char* message)
{
    tally->checks += 1;
    if (!condition)
    {
        if (tally->failures < 12)
        {
            fprintf(stderr, "interpreter-native: %s\n", message);
        }
        tally->failures += 1;
    }
}

static InterpreterValue interpreter_native_test_value(const void* bytes, uint32_t size)
{
    InterpreterValue result = {
        0
    };
    memcpy(&result, bytes, size);
    return result;
}

static bool interpreter_native_test_call(void* address, uint32_t flags, const uint16_t* types, const InterpreterValue* arguments, uint32_t count, uint32_t named, uint16_t result_type, InterpreterRuntime* runtime, InterpreterValue* result)
{
    const InterpreterNativeBinding binding = {
        .address = address,
        .flags = flags,
    };
    const InterpreterNativeRequest request = {
        .binding = &binding,
        .types = types,
        .arguments = arguments,
        .argument_count = count,
        .named_count = named,
        .result_type = result_type,
        .variadic = named < count,
        .runtime = runtime,
    };
    const bool ok = interpreter_native_invoke(&request, result);
    return ok;
}

static __attribute__((noinline)) uint64_t interpreter_native_test_integers(uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f, uint64_t g, uint64_t h, uint64_t i)
{
    const uint64_t result = a + 3 * b + 5 * c + 7 * d + 11 * e + 13 * f + 17 * g + 19 * h + 23 * i;
    return result;
}

static __attribute__((noinline)) double interpreter_native_test_vectors(double a, double b, double c, double d, double e, double f, double g, double h, double i, double j)
{
    const double result = a + 3 * b + 5 * c + 7 * d + 11 * e + 13 * f + 17 * g + 19 * h + 23 * i + 29 * j;
    return result;
}

static __attribute__((noinline)) float interpreter_native_test_float(float a, float b)
{
    const float result = a * 3.0f + b;
    return result;
}

static __attribute__((noinline)) __int128 interpreter_native_test_pair(uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e, __int128 pair, uint64_t f)
{
    const __int128 result = pair + a + 3 * b + 5 * c + 7 * d + 11 * e + 13 * f;
    return result;
}

static __attribute__((noinline)) __int128 interpreter_native_test_pair_registers(__int128 a, __int128 b)
{
    const __int128 result = a ^ b;
    return result;
}

static __attribute__((noinline)) long double interpreter_native_test_long_double(uint64_t a, long double b, double c)
{
    const long double result = a + b * 3.0L + c;
    return result;
}

typedef struct InterpreterNativeTestRecord InterpreterNativeTestRecord;
struct InterpreterNativeTestRecord
{
    uint64_t value;
    uint64_t* calls;
};

typedef struct InterpreterNativeTestExtended InterpreterNativeTestExtended;
struct InterpreterNativeTestExtended
{
    long double value;
};

static __attribute__((noinline)) long double interpreter_native_test_record_extended(InterpreterNativeTestRecord argument)
{
    *argument.calls += 1;
    const long double result = argument.value + 0.5L;
    return result;
}

static __attribute__((noinline)) InterpreterNativeTestExtended interpreter_native_test_extended_record(InterpreterNativeTestRecord argument)
{
    const InterpreterNativeTestExtended result = { .value = interpreter_native_test_record_extended(argument) };
    return result;
}

// Argument records do not make a scalar x87 result an aggregate. Discard more than a stack's worth of returns,
// checking TOP and the stack-fault flag after every call. Save/restore the full x87 state, including tags and values:
// fesetenv restores exception/rounding state, not a broken bridge's leaked register stack.
static void interpreter_native_test_typed_x87(InterpreterNativeTestTally* tally)
{
    uint64_t calls = 0;
    const InterpreterNativeTestRecord argument = { .value = 11, .calls = &calls };
    const InterpreterValue value = { .low = (uintptr_t)&argument };
    const uint16_t type = IR_PTR;
    const uint32_t size = sizeof(argument);
    const AbiLocation place = {
        .registers = { BUSTER_ABI_RDI, BUSTER_ABI_RSI },
        .kind = BUSTER_ABI_LOCATION_REGISTERS,
    };
    const AbiCall call = {
        .result = {
            .kind = BUSTER_ABI_RESULT_REGISTERS,
            .part_bytes = 16,
            .registers = { BUSTER_ABI_REGISTER_X87, BUSTER_ABI_REGISTER_NONE, BUSTER_ABI_REGISTER_NONE, BUSTER_ABI_REGISTER_NONE },
        },
        .integer_registers = 2,
        .stack_alignment_log2 = BUSTER_ABI_STACK_ALIGNMENT_LOG2,
    };
    const Tier0Function function = {
        .calls = &call,
        .argument_sizes = &size,
        .argument_locations = &place,
    };
    InterpreterNativeBinding binding = { .address = (void*)interpreter_native_test_record_extended };
    InterpreterNativeRequest request = {
        .binding = &binding,
        .types = &type,
        .arguments = &value,
        .argument_count = 1,
        .named_count = 1,
        .result_type = IR_VOID,
    };
    InterpreterValue result = { 0 };
    struct
    {
        uint8_t bytes[108];
    } state;
    // FNSAVE's 32-bit operand form writes 108 bytes and initializes a masked, empty x87 stack.
    __asm__ volatile("fnsave %0" : "=m"(state) : : "st", "st(1)", "st(2)", "st(3)", "st(4)", "st(5)", "st(6)", "st(7)", "memory");
    uint16_t before = 0;
    __asm__ volatile("fnstsw %0" : "=m"(before));
    bool ran = true;
    bool balanced = true;
    for (uint32_t i = 0; i < 17; i += 1)
    {
        ran &= interpreter_typed_native(&request, &function, 0, 0, 0, 0, &result);
        uint16_t after = 0;
        __asm__ volatile("fnstsw %0" : "=m"(after));
        balanced &= ((before ^ after) & 0x3840) == 0;
    }
    __asm__ volatile("frstor %0" : : "m"(state) : "st", "st(1)", "st(2)", "st(3)", "st(4)", "st(5)", "st(6)", "st(7)", "memory");
    interpreter_native_test_expect(tally, ran && calls == 17, "repeated ignored native long-double returns with a by-value struct argument execute");
    interpreter_native_test_expect(tally, balanced, "ignored scalar x87 returns with argument records leave TOP and the stack-fault flag unchanged");
    const long double expected = 11.5L;
    const InterpreterValue expected_bits = interpreter_native_test_value(&expected, 10);
    request.result_type = IR_F80;
    bool ok = interpreter_typed_native(&request, &function, 0, 0, 0, 0, &result);
    interpreter_native_test_expect(tally, ok && result.low == expected_bits.low && result.high == expected_bits.high,
                                   "consumed scalar x87 result with a by-value struct argument retains its payload");
    struct
    {
        uint64_t before;
        InterpreterNativeTestExtended result;
        uint64_t after;
    } returned = { .before = UINT64_C(0x0123456789abcdef), .after = UINT64_C(0xfedcba9876543210) };
    binding.address = (void*)interpreter_native_test_extended_record;
    request.result_type = IR_VOID;
    ok = interpreter_typed_native(&request, &function, 0, 0, (uintptr_t)&returned.result, sizeof(returned.result), &result);
    interpreter_native_test_expect(tally, ok && memcmp(&returned.result, &expected, 10) == 0 && returned.before == UINT64_C(0x0123456789abcdef) &&
                                           returned.after == UINT64_C(0xfedcba9876543210),
                                   "aggregate x87 result with a by-value struct argument preserves its destination and canaries");
}

static __attribute__((noinline)) long double interpreter_native_test_variadic(uint64_t count, ...)
{
    va_list args;
    va_start(args, count);
    long double result = 0;
    for (uint64_t i = 0; i < count; i += 1)
    {
        const uint64_t integer = va_arg(args, uint64_t);
        const double floating = va_arg(args, double);
        result += (i + 1) * (integer + floating);
    }
    const long double extended = va_arg(args, long double);
    const __int128 pair = va_arg(args, __int128);
    result += extended + (uint64_t)pair + (uint64_t)((unsigned __int128)pair >> 64);
    va_end(args);
    return result;
}

static __attribute__((noinline)) int32_t interpreter_native_test_signed(int8_t a, int16_t b)
{
    const int32_t result = a + b;
    return result;
}

static __attribute__((noinline)) uint64_t interpreter_native_test_many(uint64_t count, ...)
{
    va_list args;
    va_start(args, count);
    uint64_t result = 0;
    for (uint64_t i = 0; i < count; i += 1)
    {
        const uint64_t value = va_arg(args, uint64_t);
        result += value;
    }
    va_end(args);
    return result;
}

static __attribute__((noinline)) uint64_t interpreter_native_test_empty(void)
{
    return 0x123456789abcdef0ull;
}

static void interpreter_native_test_limits(InterpreterNativeTestTally* tally)
{
    uint16_t types[BUSTER_INTERPRETER_NATIVE_ARGUMENTS];
    InterpreterValue arguments[BUSTER_INTERPRETER_NATIVE_ARGUMENTS];
    const uint64_t count = BUSTER_INTERPRETER_NATIVE_ARGUMENTS - 1;
    for (uint32_t i = 0; i < BUSTER_INTERPRETER_NATIVE_ARGUMENTS; i += 1)
    {
        types[i] = IR_I64;
        arguments[i] = (InterpreterValue){
            .low = i == 0 ? count : i,
        };
    }
    InterpreterValue result = {
        0
    };
    bool ok = interpreter_native_test_call((void*)interpreter_native_test_many, 0, types, arguments, BUSTER_INTERPRETER_NATIVE_ARGUMENTS, 1, IR_I64, 0, &result);
    interpreter_native_test_expect(tally, ok && result.low == count * (count + 1) / 2, "maximum native argument count and overflow area");
    ok = interpreter_native_test_call((void*)interpreter_native_test_empty, 0, 0, 0, 0, 0, IR_I64, 0, &result);
    interpreter_native_test_expect(tally, ok && result.low == 0x123456789abcdef0ull && result.high == 0, "zero arguments with null input columns");
}

static void interpreter_native_test_registers(InterpreterNativeTestTally* tally)
{
    uint16_t types[10];
    InterpreterValue arguments[10];
    InterpreterValue result = {
        0
    };
    for (uint32_t i = 0; i < 10; i += 1)
    {
        types[i] = IR_I64;
        arguments[i] = (InterpreterValue){
            .low = i + 1,
        };
    }
    bool ok = interpreter_native_test_call((void*)interpreter_native_test_integers, 0, types, arguments, 9, 9, IR_I64, 0, &result);
    const uint64_t expected_integer = interpreter_native_test_integers(1, 2, 3, 4, 5, 6, 7, 8, 9);
    interpreter_native_test_expect(tally, ok && result.low == expected_integer && result.high == 0, "integer registers and overflow slots");
    for (uint32_t i = 0; i < 10; i += 1)
    {
        const double value = (double)i + 0.25;
        types[i] = IR_F64;
        arguments[i] = interpreter_native_test_value(&value, sizeof(value));
    }
    ok = interpreter_native_test_call((void*)interpreter_native_test_vectors, 0, types, arguments, 10, 10, IR_F64, 0, &result);
    const double expected_vector = interpreter_native_test_vectors(0.25, 1.25, 2.25, 3.25, 4.25, 5.25, 6.25, 7.25, 8.25, 9.25);
    const InterpreterValue vector_bits = interpreter_native_test_value(&expected_vector, sizeof(expected_vector));
    interpreter_native_test_expect(tally, ok && result.low == vector_bits.low && result.high == 0, "xmm registers and overflow slots");
    const float floats[2] = {
        1.25f,
        -2.5f,
    };
    for (uint32_t i = 0; i < 2; i += 1)
    {
        types[i] = IR_F32;
        arguments[i] = interpreter_native_test_value(floats + i, sizeof(float));
    }
    ok = interpreter_native_test_call((void*)interpreter_native_test_float, 0, types, arguments, 2, 2, IR_F32, 0, &result);
    const float expected_float = interpreter_native_test_float(floats[0], floats[1]);
    const InterpreterValue float_bits = interpreter_native_test_value(&expected_float, sizeof(expected_float));
    interpreter_native_test_expect(tally, ok && result.low == float_bits.low && result.high == 0, "float arguments and result");
}

static void interpreter_native_test_wide(InterpreterNativeTestTally* tally)
{
    const __int128 pair = ((__int128)0x123456789abc << 64) | 0xfedcba987654321ull;
    const uint16_t types[7] = {
        IR_I64,
        IR_I64,
        IR_I64,
        IR_I64,
        IR_I64,
        IR_I128,
        IR_I64,
    };
    const InterpreterValue arguments[7] = {
        { .low = 1 },
        { .low = 2 },
        { .low = 3 },
        { .low = 4 },
        { .low = 5 },
        {
            .low = (uint64_t)pair,
            .high = (uint64_t)((unsigned __int128)pair >> 64),
        },
        { .low = 6 },
    };
    InterpreterValue result = {
        0
    };
    bool ok = interpreter_native_test_call((void*)interpreter_native_test_pair, 0, types, arguments, 7, 7, IR_I128, 0, &result);
    const __int128 expected = interpreter_native_test_pair(1, 2, 3, 4, 5, pair, 6);
    interpreter_native_test_expect(tally, ok && result.low == (uint64_t)expected && result.high == (uint64_t)((unsigned __int128)expected >> 64), "whole i128 stack fallback preserves last gp register");
    const uint16_t pair_types[2] = {
        IR_I128,
        IR_I128,
    };
    const InterpreterValue pair_arguments[2] = {
        {
            .low = 0x0123456789abcdefull,
            .high = 0x123456789abcdef0ull,
        },
        {
            .low = 0xfedcba9876543210ull,
            .high = 0xfedcba9876543210ull,
        },
    };
    ok = interpreter_native_test_call((void*)interpreter_native_test_pair_registers, 0, pair_types, pair_arguments, 2, 2, IR_I128, 0, &result);
    interpreter_native_test_expect(tally, ok && result.low == UINT64_MAX && result.high == (pair_arguments[0].high ^ pair_arguments[1].high), "i128 argument and return register pairs");
    const uint16_t extended_types[3] = {
        IR_I64,
        IR_F80,
        IR_F64,
    };
    const long double extended = 0x1.123456789abcdefp+4L;
    const double floating = 0.5;
    const InterpreterValue extended_arguments[3] = {
        { .low = 17 },
        interpreter_native_test_value(&extended, 10),
        interpreter_native_test_value(&floating, sizeof(floating)),
    };
    ok = interpreter_native_test_call((void*)interpreter_native_test_long_double, 0, extended_types, extended_arguments, 3, 3, IR_F80, 0, &result);
    const long double extended_expected = interpreter_native_test_long_double(17, extended, floating);
    const InterpreterValue expected_bits = interpreter_native_test_value(&extended_expected, 10);
    interpreter_native_test_expect(tally, ok && result.low == expected_bits.low && result.high == expected_bits.high, "long double stack argument and x87 return");
}

static void interpreter_native_test_varargs(InterpreterNativeTestTally* tally)
{
    uint16_t types[23];
    InterpreterValue arguments[23];
    types[0] = IR_I64;
    arguments[0] = (InterpreterValue){
        .low = 10,
    };
    long double expected = 0;
    for (uint32_t i = 0; i < 10; i += 1)
    {
        const double value = (double)i + 0.5;
        types[1 + 2 * i] = IR_I64;
        types[2 + 2 * i] = IR_F64;
        arguments[1 + 2 * i] = (InterpreterValue){
            .low = i + 3,
        };
        arguments[2 + 2 * i] = interpreter_native_test_value(&value, sizeof(value));
        expected += (i + 1) * (i + 3 + value);
    }
    const long double extended = 0x1.123456789abcdefp+2L;
    types[21] = IR_F80;
    arguments[21] = interpreter_native_test_value(&extended, 10);
    types[22] = IR_I128;
    arguments[22] = (InterpreterValue){
        .low = 19,
        .high = 23,
    };
    expected += extended + 19 + 23;
    InterpreterValue result = {
        0
    };
    const bool ok = interpreter_native_test_call((void*)interpreter_native_test_variadic, 0, types, arguments, 23, 1, IR_F80, 0, &result);
    const InterpreterValue expected_bits = interpreter_native_test_value(&expected, 10);
    interpreter_native_test_expect(tally, ok && result.low == expected_bits.low && result.high == expected_bits.high, "mixed variadic gp/xmm/overflow va_list");
    char output[128];
    const char* format = "%s:%d:%.2f:%lld:%.2Lf";
    const char* word = "native";
    const double floating = 1.25;
    const long double long_floating = 2.5L;
    const uint16_t print_types[8] = {
        IR_PTR,
        IR_I64,
        IR_PTR,
        IR_PTR,
        IR_I32,
        IR_F64,
        IR_I64,
        IR_F80,
    };
    const InterpreterValue print_arguments[8] = {
        { .low = (uint64_t)(uintptr_t)output },
        { .low = sizeof(output) },
        { .low = (uint64_t)(uintptr_t)format },
        { .low = (uint64_t)(uintptr_t)word },
        { .low = 42 },
        interpreter_native_test_value(&floating, sizeof(floating)),
        { .low = 1234567890123ull },
        interpreter_native_test_value(&long_floating, 10),
    };
    const bool printed = interpreter_native_test_call((void*)snprintf, 0, print_types, print_arguments, 8, 3, IR_I32, 0, &result);
    const char* expected_output = "native:42:1.25:1234567890123:2.50";
    interpreter_native_test_expect(tally, printed && result.low == strlen(expected_output) && strcmp(output, expected_output) == 0, "host libc snprintf mixed variadic arguments");
    const uint16_t printf_types[2] = {
        IR_PTR,
        IR_PTR,
    };
    const InterpreterValue printf_arguments[2] = {
        { .low = (uint64_t)(uintptr_t)"%s" },
        { .low = (uint64_t)(uintptr_t)"" },
    };
    const bool printf_ok = interpreter_native_test_call((void*)printf, 0, printf_types, printf_arguments, 2, 1, IR_I32, 0, &result);
    interpreter_native_test_expect(tally, printf_ok && result.low == 0, "host libc printf");
}

static void interpreter_native_test_allocations(InterpreterNativeTestTally* tally)
{
    InterpreterMemory memories[4];
    InterpreterRuntime runtime = {
        .memories = memories,
        .memory_capacity = 4,
        .check_memory = true,
        .check_undefined = true,
    };
    const uint16_t allocate_types[1] = {
        IR_I64,
    };
    const InterpreterValue allocate_arguments[1] = {
        { .low = 32 },
    };
    InterpreterValue allocation = {
        0
    };
    bool ok = interpreter_native_test_call((void*)malloc, BUSTER_INTERPRETER_NATIVE_ALLOCATE, allocate_types, allocate_arguments, 1, 1, IR_PTR, &runtime, &allocation);
    interpreter_native_test_expect(tally, ok && allocation.low != 0 && runtime.memory_count == 1 && runtime.memories[0].size == 32, "malloc registers its allocation");
    interpreter_native_test_expect(tally, ok && allocation.low != 0 && interpreter_memory_access(&runtime, allocation.low, 1, false) == INTERPRETER_UNDEFINED, "fresh malloc bytes are undefined");
    if (ok && allocation.low != 0)
    {
        uint8_t source[32];
        for (uint32_t i = 0; i < sizeof(source); i += 1)
        {
            source[i] = (uint8_t)(i * 7 + 3);
        }
        ok = interpreter_memory_add(&runtime, source, sizeof(source), 0, false, 0);
        const uint16_t copy_types[3] = {
            IR_PTR,
            IR_PTR,
            IR_I64,
        };
        const InterpreterValue copy_arguments[3] = {
            allocation,
            { .low = (uint64_t)(uintptr_t)source },
            { .low = sizeof(source) },
        };
        InterpreterValue result = {
            0
        };
        ok = ok && interpreter_native_test_call((void*)memcpy, BUSTER_INTERPRETER_NATIVE_COPY, copy_types, copy_arguments, 3, 3, IR_PTR, &runtime, &result);
        interpreter_native_test_expect(tally, ok && result.low == allocation.low && memcmp((void*)(uintptr_t)allocation.low, source, sizeof(source)) == 0, "host memcpy and registered memory");
        InterpreterValue invalid_copy[3];
        memcpy(invalid_copy, copy_arguments, sizeof(invalid_copy));
        invalid_copy[2].low += 1;
        const bool invalid = interpreter_native_test_call((void*)memcpy, BUSTER_INTERPRETER_NATIVE_COPY, copy_types, invalid_copy, 3, 3, IR_PTR, &runtime, &result);
        interpreter_native_test_expect(tally, !invalid, "native memcpy bounds violation rejected");
        const uint16_t reallocate_types[2] = {
            IR_PTR,
            IR_I64,
        };
        const InterpreterValue reallocate_arguments[2] = {
            allocation,
            { .low = 64 },
        };
        ok = interpreter_native_test_call((void*)realloc, BUSTER_INTERPRETER_NATIVE_REALLOCATE, reallocate_types, reallocate_arguments, 2, 2, IR_PTR, &runtime, &result);
        interpreter_native_test_expect(tally, ok && result.low != 0 && runtime.memory_count == 2 && memcmp((void*)(uintptr_t)result.low, source, sizeof(source)) == 0, "realloc replaces its registration and preserves bytes");
        if (ok && result.low != 0)
        {
            allocation = result;
            interpreter_native_test_expect(tally, interpreter_memory_access(&runtime, allocation.low, 32, false) == INTERPRETER_OK && interpreter_memory_access(&runtime, allocation.low + 32, 1, false) == INTERPRETER_UNDEFINED, "realloc preserves defined prefix and undefined new tail");
        }
        const uint16_t free_types[1] = {
            IR_PTR,
        };
        ok = interpreter_native_test_call((void*)free, BUSTER_INTERPRETER_NATIVE_FREE, free_types, &allocation, 1, 1, IR_VOID, &runtime, &result);
        interpreter_native_test_expect(tally, ok && runtime.memory_count == 1 && interpreter_memory_access(&runtime, allocation.low, 1, false) == INTERPRETER_MEMORY, "free removes its registration");
        interpreter_memory_remove(&runtime, source);
    }
    const uint16_t calloc_types[2] = {
        IR_I64,
        IR_I64,
    };
    const InterpreterValue calloc_arguments[2] = {
        { .low = 7 },
        { .low = 3 },
    };
    ok = interpreter_native_test_call((void*)calloc, BUSTER_INTERPRETER_NATIVE_CALLOC, calloc_types, calloc_arguments, 2, 2, IR_PTR, &runtime, &allocation);
    bool zero = ok && allocation.low != 0;
    if (zero)
    {
        const uint8_t* bytes = (const uint8_t*)(uintptr_t)allocation.low;
        for (uint32_t i = 0; i < 21; i += 1)
        {
            zero = zero && bytes[i] == 0;
        }
    }
    interpreter_native_test_expect(tally, zero && runtime.memory_count == 1 && runtime.memories[0].size == 21 && interpreter_memory_access(&runtime, allocation.low, 21, false) == INTERPRETER_OK, "calloc product and defined zeroed bytes");
    if (allocation.low != 0)
    {
        interpreter_native_release(&runtime);
        interpreter_native_release(&runtime);
        interpreter_native_test_expect(tally, runtime.memories[0].defined == 0 && *(uint8_t*)(uintptr_t)allocation.low == 0, "teardown releases heap metadata and preserves program allocation");
        const uint16_t free_types[1] = {
            IR_PTR,
        };
        InterpreterValue result = {
            0
        };
        ok = interpreter_native_test_call((void*)free, BUSTER_INTERPRETER_NATIVE_FREE, free_types, &allocation, 1, 1, IR_VOID, &runtime, &result);
        interpreter_native_test_expect(tally, ok && runtime.memory_count == 0, "calloc free releases its registration and byte map");
    }
    uint8_t global[4] = {
        0
    };
    uint8_t global_defined[4] = {
        0
    };
    ok = interpreter_memory_add(&runtime, global, sizeof(global), global_defined, true, 0);
    const uint16_t free_types[1] = {
        IR_PTR,
    };
    const InterpreterValue free_arguments[1] = {
        { .low = (uint64_t)(uintptr_t)global },
    };
    InterpreterValue global_result = {
        0
    };
    const bool freed_global = interpreter_native_test_call((void*)free, BUSTER_INTERPRETER_NATIVE_FREE, free_types, free_arguments, 1, 1, IR_VOID, &runtime, &global_result);
    interpreter_native_test_expect(tally, ok && !freed_global && runtime.memory_count == 1, "native free rejects registered nonheap objects");
    const uint16_t set_types[3] = {
        IR_PTR,
        IR_I32,
        IR_I64,
    };
    const InterpreterValue set_arguments[3] = {
        { .low = (uint64_t)(uintptr_t)global },
        { .low = 0xab },
        { .low = 3 },
    };
    ok = interpreter_native_test_call((void*)memset, BUSTER_INTERPRETER_NATIVE_SET, set_types, set_arguments, 3, 3, IR_PTR, &runtime, &global_result);
    interpreter_native_test_expect(tally, ok && global[0] == 0xab && global[2] == 0xab && global[3] == 0 && global_defined[0] == 1 && global_defined[2] == 1 && global_defined[3] == 0, "native memset marks precisely its written bytes defined");
    interpreter_memory_remove(&runtime, global);
    InterpreterRuntime full = {
        .check_memory = true,
    };
    InterpreterValue untouched = {
        .low = 123,
        .high = 456,
    };
    ok = interpreter_native_test_call((void*)malloc, BUSTER_INTERPRETER_NATIVE_ALLOCATE, allocate_types, allocate_arguments, 1, 1, IR_PTR, &full, &untouched);
    interpreter_native_test_expect(tally, !ok && untouched.low == 123 && untouched.high == 456, "full registry rejects allocation before invoking host");
}

static void interpreter_native_test_copy_definedness(InterpreterNativeTestTally* tally)
{
    uint8_t source[8] = {
        11,
        22,
        33,
        44,
        55,
        66,
        77,
        88,
    };
    uint8_t source_defined[8] = {
        1,
        0,
        1,
        1,
        0,
        1,
        0,
        1,
    };
    uint8_t destination[8] = {
        0
    };
    uint8_t destination_defined[8];
    memset(destination_defined, 1, sizeof(destination_defined));
    InterpreterMemory memories[2];
    InterpreterRuntime runtime = {
        .memories = memories,
        .memory_capacity = 2,
        .check_memory = true,
        .check_undefined = true,
    };
    bool ok = interpreter_memory_add(&runtime, source, sizeof(source), source_defined, true, 0);
    ok = ok && interpreter_memory_add(&runtime, destination, sizeof(destination), destination_defined, true, 0);
    const uint16_t types[3] = {
        IR_PTR,
        IR_PTR,
        IR_I64,
    };
    InterpreterValue arguments[3] = {
        { .low = (uint64_t)(uintptr_t)destination },
        { .low = (uint64_t)(uintptr_t)source },
        { .low = sizeof(source) },
    };
    InterpreterValue result = {
        0
    };
    ok = ok && interpreter_native_test_call((void*)memcpy, BUSTER_INTERPRETER_NATIVE_COPY, types, arguments, 3, 3, IR_PTR, &runtime, &result);
    interpreter_native_test_expect(tally, ok && memcmp(destination, source, sizeof(source)) == 0 && memcmp(destination_defined, source_defined, sizeof(source_defined)) == 0, "memcpy transports mixed byte definedness without consuming values");
    interpreter_native_test_expect(tally, interpreter_memory_access(&runtime, (uint64_t)(uintptr_t)destination, 1, false) == INTERPRETER_OK && interpreter_memory_access(&runtime, (uint64_t)(uintptr_t)destination, 8, false) == INTERPRETER_UNDEFINED, "later value reads diagnose copied undefined bytes");
    uint8_t expected[8];
    uint8_t expected_defined[8];
    memcpy(expected, source, sizeof(source));
    memcpy(expected_defined, source_defined, sizeof(source_defined));
    memmove(expected + 2, expected, 6);
    memmove(expected_defined + 2, expected_defined, 6);
    arguments[0].low = (uint64_t)(uintptr_t)(source + 2);
    arguments[1].low = (uint64_t)(uintptr_t)source;
    arguments[2].low = 6;
    ok = interpreter_native_test_call((void*)memmove, BUSTER_INTERPRETER_NATIVE_COPY, types, arguments, 3, 3, IR_PTR, &runtime, &result);
    interpreter_native_test_expect(tally, ok && memcmp(source, expected, sizeof(source)) == 0 && memcmp(source_defined, expected_defined, sizeof(source_defined)) == 0, "forward overlapping memmove preserves original source definedness");
    memmove(expected, expected + 1, 7);
    memmove(expected_defined, expected_defined + 1, 7);
    arguments[0].low = (uint64_t)(uintptr_t)source;
    arguments[1].low = (uint64_t)(uintptr_t)(source + 1);
    arguments[2].low = 7;
    ok = interpreter_native_test_call((void*)memmove, BUSTER_INTERPRETER_NATIVE_COPY, types, arguments, 3, 3, IR_PTR, &runtime, &result);
    interpreter_native_test_expect(tally, ok && memcmp(source, expected, sizeof(source)) == 0 && memcmp(source_defined, expected_defined, sizeof(source_defined)) == 0 && interpreter_memory_access(&runtime, (uint64_t)(uintptr_t)source, 1, false) == INTERPRETER_UNDEFINED, "backward overlapping memmove retains undefined value diagnostics");
    uint8_t before_destination[8];
    uint8_t before_defined[8];
    memcpy(before_destination, destination, sizeof(destination));
    memcpy(before_defined, destination_defined, sizeof(destination_defined));
    runtime.check_memory = false;
    runtime.memories[1].writable = false;
    arguments[0].low = (uint64_t)(uintptr_t)destination;
    arguments[1].low = (uint64_t)(uintptr_t)source;
    arguments[2].low = sizeof(source);
    ok = interpreter_native_test_call((void*)memcpy, BUSTER_INTERPRETER_NATIVE_COPY, types, arguments, 3, 3, IR_PTR, &runtime, &result);
    interpreter_native_test_expect(tally, !ok && memcmp(destination, before_destination, sizeof(destination)) == 0 && memcmp(destination_defined, before_defined, sizeof(destination_defined)) == 0 && memcmp(source_defined, expected_defined, sizeof(source_defined)) == 0, "unchecked native copies still reject known readonly destinations without map mutation");
    runtime.memories[1].writable = true;
    arguments[1].low = (uint64_t)(uintptr_t)(source + 7);
    arguments[2].low = 2;
    ok = interpreter_native_test_call((void*)memcpy, BUSTER_INTERPRETER_NATIVE_COPY, types, arguments, 3, 3, IR_PTR, &runtime, &result);
    interpreter_native_test_expect(tally, !ok && memcmp(destination_defined, before_defined, sizeof(destination_defined)) == 0 && memcmp(source_defined, expected_defined, sizeof(source_defined)) == 0, "unchecked native copies still reject known source bounds violations");
    arguments[0].low = (uint64_t)(uintptr_t)(destination + 7);
    arguments[1].low = (uint64_t)(uintptr_t)source;
    ok = interpreter_native_test_call((void*)memcpy, BUSTER_INTERPRETER_NATIVE_COPY, types, arguments, 3, 3, IR_PTR, &runtime, &result);
    interpreter_native_test_expect(tally, !ok && memcmp(destination_defined, before_defined, sizeof(destination_defined)) == 0 && memcmp(source_defined, expected_defined, sizeof(source_defined)) == 0, "unchecked native copies still reject known destination bounds violations");
    runtime.check_memory = true;
    arguments[0].low = 0;
    arguments[1].low = 0;
    arguments[2].low = 0;
    ok = interpreter_native_test_call((void*)memmove, BUSTER_INTERPRETER_NATIVE_COPY, types, arguments, 3, 3, IR_PTR, &runtime, &result);
    interpreter_native_test_expect(tally, ok && result.low == 0 && memcmp(destination_defined, before_defined, sizeof(destination_defined)) == 0, "zero byte native copy accepts null pointers and leaves metadata unchanged");
    runtime.memories[0].defined = 0;
    arguments[0].low = (uint64_t)(uintptr_t)destination;
    arguments[1].low = (uint64_t)(uintptr_t)source;
    arguments[2].low = sizeof(source);
    ok = interpreter_native_test_call((void*)memcpy, BUSTER_INTERPRETER_NATIVE_COPY, types, arguments, 3, 3, IR_PTR, &runtime, &result);
    bool all_defined = true;
    for (uint32_t i = 0; i < sizeof(destination_defined); i += 1)
    {
        all_defined = all_defined && destination_defined[i] == 1;
    }
    interpreter_native_test_expect(tally, ok && all_defined, "copy from memory without a byte map marks destination bytes defined");
    runtime.memories[0].defined = source_defined;
    runtime.memories[1].defined = 0;
    memcpy(before_defined, destination_defined, sizeof(destination_defined));
    ok = interpreter_native_test_call((void*)memcpy, BUSTER_INTERPRETER_NATIVE_COPY, types, arguments, 3, 3, IR_PTR, &runtime, &result);
    interpreter_native_test_expect(tally, ok && memcmp(destination_defined, before_defined, sizeof(destination_defined)) == 0, "copy into memory without a byte map preserves unrelated metadata");
}

// The host functions that the interpreter's programs bind (test_libm, #652) keep the process's own state: setenv
// through its binding changes the environment the process's getenv reads, and the binding of __errno_location is the
// process's errno. A static executable's lookup takes them from its table, rather than from the second C library its
// fallback loads, whose environment and errno are its own.
static void interpreter_native_test_host_state(InterpreterNativeTestTally* tally)
{
    int (*const bound_setenv)(const char*, const char*, int) = (int (*)(const char*, const char*, int))test_libm("setenv");
    char* (*const bound_getenv)(const char*) = (char* (*)(const char*))test_libm("getenv");
    int* (*const bound_errno)(void) = (int* (*)(void))test_libm("__errno_location");
    const bool found = bound_setenv != NULL && bound_getenv != NULL && bound_errno != NULL;
    interpreter_native_test_expect(tally, found, "find setenv, getenv and __errno_location for the interpreter's natives");
    const bool set = found && bound_setenv("BUSTER_TEST_HOST_STATE", "PRESENT", 1) == 0;
    const char* const own = getenv("BUSTER_TEST_HOST_STATE");
    const char* const bound = found ? bound_getenv("BUSTER_TEST_HOST_STATE") : NULL;
    interpreter_native_test_expect(tally, set && own != NULL && strcmp(own, "PRESENT") == 0 && bound != NULL && strcmp(bound, "PRESENT") == 0,
                                   "a bound setenv changes the environment the process's own getenv reads");
    unsetenv("BUSTER_TEST_HOST_STATE");
    interpreter_native_test_expect(tally, found && bound_errno() == &errno, "a bound __errno_location is the process's errno");
}

// A file stdio makes, through the interpreter's calls of the bound tmpfile, fwrite, ftell and fclose (#652): the FILE the
// bound tmpfile returns belongs to the C library whose bound fwrite and fclose take it. A static executable's lookup
// once took tmpfile from the second C library a dlopen'd libm brings, whose FILE this one's fclose freed into the wrong
// heap and aborted. There, a name its table doesn't give, such as gethostname, binds to nothing rather than to that
// second C library's.
static void interpreter_native_test_host_files(InterpreterNativeTestTally* tally)
{
    void* const bound_tmpfile = test_libm("tmpfile");
    void* const bound_fwrite = test_libm("fwrite");
    void* const bound_ftell = test_libm("ftell");
    void* const bound_fclose = test_libm("fclose");
    const bool found = bound_tmpfile != NULL && bound_fwrite != NULL && bound_ftell != NULL && bound_fclose != NULL;
    interpreter_native_test_expect(tally, found, "find tmpfile, fwrite, ftell and fclose for the interpreter's natives");
    static const char bytes[] = "bytes";
    InterpreterValue file = { 0 };
    bool ok = found && interpreter_native_test_call(bound_tmpfile, 0, 0, 0, 0, 0, IR_PTR, 0, &file) && file.low != 0;
    const uint16_t write_types[4] = {
        IR_PTR,
        IR_I64,
        IR_I64,
        IR_PTR,
    };
    const InterpreterValue write_arguments[4] = {
        { .low = (uintptr_t)bytes },
        { .low = 1 },
        { .low = sizeof(bytes) - 1 },
        file,
    };
    InterpreterValue written = { 0 };
    ok = ok && interpreter_native_test_call(bound_fwrite, 0, write_types, write_arguments, 4, 4, IR_I64, 0, &written) && written.low == sizeof(bytes) - 1;
    const uint16_t file_type = IR_PTR;
    InterpreterValue position = { 0 };
    ok = ok && interpreter_native_test_call(bound_ftell, 0, &file_type, &file, 1, 1, IR_I64, 0, &position) && position.low == sizeof(bytes) - 1;
    InterpreterValue closed = { .low = UINT64_MAX };
    const bool called = file.low != 0 && interpreter_native_test_call(bound_fclose, 0, &file_type, &file, 1, 1, IR_I32, 0, &closed);
    interpreter_native_test_expect(tally, ok && called && (uint32_t)closed.low == 0, "the bound tmpfile's FILE is written, told and closed by the bound fwrite, ftell and fclose");
    interpreter_native_test_expect(tally, !BUSTER_HOST_STATIC_EXECUTABLE || test_libm("gethostname") == NULL,
                                   "a static executable binds no C library name its table doesn't give");
}

static __attribute__((naked, noinline)) void interpreter_native_test_swift_contexts(void)
{
    __asm__("movq %r13, %rax; leaq (%rax,%r14,2), %rax; addq %rdi, %rax; retq");
}

static __attribute__((naked, noinline)) void interpreter_native_test_swift_async(void)
{
    __asm__("movq 8(%rsp), %rax; addq 16(%rsp), %rax; addq %r14, %rax; movq $11, %r13; movq $12, %r14; retq $24");
}

static __attribute__((naked, noinline)) void interpreter_native_test_swift_minimal(void)
{
    __asm__("movq $11, %r13; movq $12, %r14; movq $37, %rax; retq $8");
}

static void interpreter_native_test_swift(InterpreterNativeTestTally* tally)
{
    const uint16_t types[] = { IR_I64, IR_I64, IR_I64, IR_I64, IR_I64, IR_I64, IR_I64, IR_I64, IR_I64 };
    const InterpreterValue arguments[] = { { .low = 11 }, { .low = 42 }, { .low = 5 }, { 0 }, { 0 }, { 0 }, { 0 }, { .low = 19 }, { .low = 28 } };
    AbiLocation locations[BUSTER_ARRAY_LENGTH(types)] = {
        { .kind = BUSTER_ABI_LOCATION_REGISTERS, .registers = { BUSTER_ABI_R13, BUSTER_ABI_REGISTER_NONE } },
        { .kind = BUSTER_ABI_LOCATION_REGISTERS, .registers = { BUSTER_ABI_R14, BUSTER_ABI_REGISTER_NONE } },
        { .kind = BUSTER_ABI_LOCATION_REGISTERS, .registers = { BUSTER_ABI_RDI, BUSTER_ABI_REGISTER_NONE } },
    };
    IrPassed passed[BUSTER_ARRAY_LENGTH(types)] = { { .location = locations[0] }, { .location = locations[1] }, { .location = locations[2] } };
    AbiCall abi = {
        .result = { .kind = BUSTER_ABI_RESULT_REGISTERS, .registers = { BUSTER_ABI_RAX, BUSTER_ABI_REGISTER_NONE }, .part_bytes = 8 },
        .stack_alignment_log2 = BUSTER_ABI_STACK_ALIGNMENT_LOG2,
    };
    InterpreterNativeBinding binding = { .address = (void*)interpreter_native_test_swift_contexts };
    InterpreterNativeRequest request = {
        .binding = &binding, .types = types, .arguments = arguments, .argument_count = 3,
        .named_count = 3, .result_type = IR_I64, .abi = &abi, .passed = passed,
    };
    InterpreterValue result = { 0 };
    const Tier0Function typed = {
        .calls = &abi, .argument_locations = locations, .context_call_registers = (1u << BUSTER_ABI_R13) | (1u << BUSTER_ABI_R14),
    };
    InterpreterNativeRequest typed_request = request;
    typed_request.abi = NULL;
    typed_request.passed = NULL;
    bool ok = interpreter_native_invoke(&request, &result);
    interpreter_native_test_expect(tally, ok && result.low == 100, "native Swift ABI records pass r13 and r14 independently of rdi");
    ok = interpreter_typed_native(&typed_request, &typed, 0, 0, 0, 0, &result);
    interpreter_native_test_expect(tally, ok && result.low == 100, "typed calls retain scalar fixed-register ABI records");

    passed[0].location.registers[0] = BUSTER_ABI_R14;
    ok = interpreter_native_invoke(&request, &result);
    interpreter_native_test_expect(tally, !ok, "a native call cannot write the same context register twice");
    locations[0].registers[0] = BUSTER_ABI_R14;
    for (uint32_t a = 0; a < BUSTER_ABI_INTEGER_ARGUMENTS; a += 1)
    {
        locations[a + 1] = (AbiLocation){ .kind = BUSTER_ABI_LOCATION_REGISTERS, .registers = { abi_integer_arguments[a], BUSTER_ABI_REGISTER_NONE } };
    }
    locations[7] = (AbiLocation){ .kind = BUSTER_ABI_LOCATION_STACK, .stack_offset = 0 };
    locations[8] = (AbiLocation){ .kind = BUSTER_ABI_LOCATION_STACK, .stack_offset = 8 };
    for (uint32_t a = 0; a < BUSTER_ARRAY_LENGTH(passed); a += 1)
    {
        passed[a].location = locations[a];
    }
    abi.integer_registers = BUSTER_ABI_INTEGER_ARGUMENTS;
    request.argument_count = BUSTER_ARRAY_LENGTH(types);
    request.named_count = request.argument_count;
    typed_request.argument_count = request.argument_count;
    typed_request.named_count = request.named_count;
    binding.address = (void*)interpreter_native_test_swift_async;
    abi.stack_bytes = 16;
    abi.result.callee_pop_slots = 3;
    ok = interpreter_native_invoke(&request, &result);
    interpreter_native_test_expect(tally, ok && result.low == 58, "native Swift async calls transport a context and two callee-popped stack slots");
    ok = interpreter_typed_native(&typed_request, &typed, 0, 0, 0, 0, &result);
    interpreter_native_test_expect(tally, ok && result.low == 58, "typed Swift async calls retain the native callee-pop ABI records");
    abi.result.callee_pop_slots = 2;
    ok = interpreter_native_invoke(&request, &result);
    interpreter_native_test_expect(tally, !ok, "malformed Swift async stack padding is rejected before the native invocation");

    binding.address = (void*)interpreter_native_test_swift_minimal;
    abi.stack_bytes = 0;
    abi.integer_registers = 0;
    abi.result.callee_pop_slots = 1;
    typed_request.argument_count = 0;
    typed_request.named_count = 0;
    ok = interpreter_typed_native(&typed_request, &typed, 0, 0, 0, 0, &result);
    interpreter_native_test_expect(tally, ok && result.low == 37, "a typed no-argument Swift async call still leaves space for the callee pop");
}

// A split float pair and a fully stacked pair. Return the sum of all four fields in
// xmm0 and a distinct integer sentinel in eax, and pop the three stack slots.
static __attribute__((naked, noinline)) void interpreter_native_test_swift_record_callee(void)
{
    __asm__("addss 8(%rsp), %xmm0; addss 16(%rsp), %xmm0; addss 24(%rsp), %xmm0; movl $179, %eax; retq $24");
}

static void interpreter_native_test_swift_records(InterpreterNativeTestTally* tally)
{
    const float fields[2][2] = { { 1.5f, 4.0f }, { 8.5f, 16.0f } };
    const uint16_t types[] = { IR_PTR, IR_PTR };
    const InterpreterValue arguments[] = { { .low = (uintptr_t)fields[0] }, { .low = (uintptr_t)fields[1] } };
    const IrPassed passed[] = {
        { .size = 8, .location = { .kind = BUSTER_ABI_LOCATION_SPLIT, .flags = BUSTER_ABI_FLAG_SWIFT_PAIR, .registers = { BUSTER_ABI_REGISTER_VECTOR, BUSTER_ABI_REGISTER_NONE } } },
        { .size = 8, .location = { .kind = BUSTER_ABI_LOCATION_STACK_PARTS, .flags = BUSTER_ABI_FLAG_SWIFT_PAIR, .stack_offset = 8, .registers = { 8, BUSTER_ABI_REGISTER_NONE } } },
    };
    const AbiCall abi = {
        .result = { .kind = BUSTER_ABI_RESULT_REGISTERS, .flags = BUSTER_ABI_FLAG_SWIFT_PAIR, .part_bytes = 4,
                    .registers = { BUSTER_ABI_REGISTER_VECTOR, BUSTER_ABI_RAX, BUSTER_ABI_REGISTER_NONE, BUSTER_ABI_REGISTER_NONE }, .callee_pop_slots = 3 },
        .stack_alignment_log2 = BUSTER_ABI_STACK_ALIGNMENT_LOG2, .stack_bytes = 24, .vector_registers = 1,
    };
    struct { float sum; int sentinel; } object = { 0 };
    const InterpreterNativeBinding binding = { .address = (void*)interpreter_native_test_swift_record_callee };
    const InterpreterNativeRequest request = {
        .binding = &binding, .types = types, .arguments = arguments, .argument_count = 2, .named_count = 2,
        .abi = &abi, .passed = passed, .result_type = IR_VOID, .result_size = sizeof(object), .destination = (uintptr_t)&object,
    };
    InterpreterValue returned = { 0 };
    const bool ok = interpreter_native_invoke(&request, &returned);
    interpreter_native_test_expect(tally, ok && object.sum == 30.0f && object.sentinel == 179, "Swift record components reach their native slots and return registers");
}

// Two incoming words are still in argument registers, two have spilled. Write all
// four to the Swift result registers, in a different order from their arrivals.
static __attribute__((naked, noinline)) void interpreter_native_test_swift_component_callee(void)
{
    __asm__("movq %r8, %rax; movq %r9, %rdx; movq 8(%rsp), %rcx; movq 16(%rsp), %r8; retq");
}

static void interpreter_native_test_swift_components(InterpreterNativeTestTally* tally)
{
    const uint16_t type = IR_PTR;
    const InterpreterNativeBinding binding = { .address = (void*)interpreter_native_test_swift_component_callee };
    const uint8_t shifts[] = { 0, 5 };
    for (uint32_t t = 0; t < BUSTER_ARRAY_LENGTH(shifts); t += 1)
    {
        const uint32_t shift = shifts[t];
        const uint32_t upper = 2u << shift;
        uint64_t fields[66] = { 11, 23 };
        fields[upper] = 37;
        fields[upper + 1] = UINT64_C(0x1234567800000000);
        const uint32_t size = (upper + 2) * sizeof(fields[0]);
        const InterpreterValue argument = { .low = (uintptr_t)fields };
        const IrPassed passed = { .size = size, .location = { .kind = (uint8_t)(BUSTER_ABI_LOCATION_SWIFT_MIXED + shift), .flags = 0x55, .registers = { 4, 0xf0 } } };
        const AbiCall abi = {
            .result = { .kind = BUSTER_ABI_RESULT_REGISTERS, .flags = (uint8_t)((BUSTER_ABI_RESULT_SWIFT_MIXED + (shift << 4)) | 15u), .part_bytes = 0x55,
                        .registers = { BUSTER_ABI_RAX, BUSTER_ABI_RDX, BUSTER_ABI_RCX, BUSTER_ABI_R8 } },
            .stack_alignment_log2 = BUSTER_ABI_STACK_ALIGNMENT_LOG2, .stack_bytes = 16,
        };
        uint64_t object[66] = { 0 };
        const InterpreterNativeRequest request = {
            .binding = &binding, .types = &type, .arguments = &argument, .argument_count = 1, .named_count = 1,
            .abi = &abi, .passed = &passed, .result_type = IR_VOID, .result_size = size, .destination = (uintptr_t)object,
        };
        InterpreterValue returned = { 0 };
        const bool ok = interpreter_native_invoke(&request, &returned);
        interpreter_native_test_expect(tally, ok && memcmp(object, fields, size) == 0,
            shift == 0 ? "four native Swift result words survive the register/stack boundary" : "four sparse Swift result words retain their object offsets");
    }
}

// Six scalar parameters fill xmm0 through xmm5. Two wrappers take the last registers and a third spills.
static __attribute__((naked, noinline)) void interpreter_native_test_swift_vector_callee(void)
{
    __asm__("movdqu 8(%rsp), %xmm0; paddd %xmm6, %xmm0; paddd %xmm7, %xmm0; retq $24");
}

static __attribute__((naked, noinline)) void interpreter_native_test_swift_three_vectors(void)
{
    __asm__("movdqa %xmm7, %xmm0; movdqu 8(%rsp), %xmm1; movdqa %xmm6, %xmm2; retq $24");
}

static void interpreter_native_test_swift_vector(InterpreterNativeTestTally* tally)
{
    const uint32_t fields[3][4] = { { 1, 3, 5, 7 }, { 11, 13, 17, 19 }, { 23, 29, 31, 37 } };
    const uint32_t expected[] = { 35, 45, 53, 63 };
    const uint16_t types[] = { IR_F64, IR_F64, IR_F64, IR_F64, IR_F64, IR_F64, IR_PTR, IR_PTR, IR_PTR };
    const InterpreterValue arguments[] = { [6] = { .low = (uintptr_t)fields[0] }, [7] = { .low = (uintptr_t)fields[1] }, [8] = { .low = (uintptr_t)fields[2] } };
    IrPassed passed[BUSTER_ARRAY_LENGTH(types)] = { 0 };
    for (uint32_t k = 0; k < BUSTER_ABI_VECTOR_ARGUMENTS; k += 1)
    {
        passed[k].size = k >= 6 ? 16 : 0;
        passed[k].location = (AbiLocation){ .kind = BUSTER_ABI_LOCATION_REGISTERS, .registers = { (uint8_t)(BUSTER_ABI_REGISTER_VECTOR + k), BUSTER_ABI_REGISTER_NONE } };
    }
    passed[8] = (IrPassed){ .size = 16, .location = { .kind = BUSTER_ABI_LOCATION_STACK, .registers = { BUSTER_ABI_REGISTER_NONE, BUSTER_ABI_REGISTER_NONE } } };
    const AbiCall abi = {
        .result = { .kind = BUSTER_ABI_RESULT_REGISTERS, .part_bytes = 8, .callee_pop_slots = 3,
                    .registers = { BUSTER_ABI_REGISTER_VECTOR, BUSTER_ABI_REGISTER_NONE, BUSTER_ABI_REGISTER_NONE, BUSTER_ABI_REGISTER_NONE } },
        .stack_alignment_log2 = BUSTER_ABI_STACK_ALIGNMENT_LOG2, .stack_bytes = 16, .vector_registers = BUSTER_ABI_VECTOR_ARGUMENTS,
    };
    uint32_t object[4] = { 0 };
    const InterpreterNativeBinding binding = { .address = (void*)interpreter_native_test_swift_vector_callee };
    const InterpreterNativeRequest request = { .binding = &binding, .types = types, .arguments = arguments, .argument_count = BUSTER_ARRAY_LENGTH(types), .named_count = BUSTER_ARRAY_LENGTH(types),
        .abi = &abi, .passed = passed, .result_type = IR_VOID, .result_size = sizeof(object), .destination = (uintptr_t)object };
    InterpreterValue returned = { 0 };
    const bool ok = interpreter_native_invoke(&request, &returned);
    interpreter_native_test_expect(tally, ok && memcmp(object, expected, sizeof(object)) == 0, "native Swift vector wrappers preserve all 128 bits in registers and on the stack");

    // The same locations carry the three fields of one Swift record. Rotate them on return.
    passed[6] = (IrPassed){ .size = sizeof(fields), .location = { .kind = BUSTER_ABI_LOCATION_SWIFT_VECTOR, .flags = 0x15, .registers = { 0x60, 0x77 } } };
    AbiCall combined = abi;
    combined.result = (AbiReturn){ .kind = BUSTER_ABI_RESULT_REGISTERS, .flags = BUSTER_ABI_RESULT_SWIFT_VECTOR | 7, .part_bytes = 0x15, .callee_pop_slots = 3,
        .registers = { BUSTER_ABI_REGISTER_VECTOR, BUSTER_ABI_REGISTER_VECTOR + 1, BUSTER_ABI_REGISTER_VECTOR + 2, BUSTER_ABI_REGISTER_NONE } };
    const InterpreterNativeBinding rotate = { .address = (void*)interpreter_native_test_swift_three_vectors };
    uint32_t rotated[3][4] = { 0 };
    InterpreterNativeRequest record = request;
    record.argument_count = 7;
    record.named_count = 7;
    record.binding = &rotate;
    record.abi = &combined;
    record.result_size = sizeof(rotated);
    record.destination = (uintptr_t)rotated;
    const bool success = interpreter_native_invoke(&record, &returned);
    interpreter_native_test_expect(tally, success && memcmp(rotated[0], fields[1], 16) == 0 && memcmp(rotated[1], fields[2], 16) == 0 && memcmp(rotated[2], fields[0], 16) == 0,
        "an asynchronous Swift record crosses the stack boundary and returns every vector lane in xmm0 through xmm2");
}

// A native Swift callee sees the ordinary argument in rdi and the separate result pointer in rax.
// Rotate the last available SSE argument and two halfwords in separate stack slots.
static __attribute__((naked, noinline)) void interpreter_native_test_half_callee(void)
{
    __asm__("movd 16(%rsp), %xmm0; movaps %xmm7, %xmm1; movd 8(%rsp), %xmm2; retq");
}

static void interpreter_native_test_swift_halves(InterpreterNativeTestTally* tally)
{
    const uint16_t fields[] = { 0x3c00, 0x4000, 0x4200 };
    uint16_t object[] = { 0, 0, 0, 0xbeef };
    const uint16_t type = IR_PTR;
    const InterpreterValue argument = { .low = (uintptr_t)fields };
    const IrPassed passed = { .size = sizeof(fields), .location = { .kind = BUSTER_ABI_LOCATION_SWIFT_HALF, .flags = 7, .registers = { 0x70, 7 } } };
    const AbiCall abi = {
        .result = { .kind = BUSTER_ABI_RESULT_REGISTERS, .flags = BUSTER_ABI_RESULT_SWIFT_HALF, .part_bytes = 7,
                    .registers = { BUSTER_ABI_REGISTER_VECTOR, BUSTER_ABI_REGISTER_VECTOR + 1, BUSTER_ABI_REGISTER_VECTOR + 2, BUSTER_ABI_REGISTER_NONE } },
        .stack_alignment_log2 = BUSTER_ABI_STACK_ALIGNMENT_LOG2, .stack_bytes = 16,
    };
    const InterpreterNativeBinding binding = { .address = (void*)interpreter_native_test_half_callee };
    const InterpreterNativeRequest request = {
        .binding = &binding, .types = &type, .arguments = &argument, .argument_count = 1, .named_count = 1,
        .abi = &abi, .passed = &passed, .result_type = IR_VOID, .result_size = sizeof(fields), .destination = (uintptr_t)object,
    };
    InterpreterValue returned = { 0 };
    const bool ok = interpreter_native_invoke(&request, &returned);
    interpreter_native_test_expect(tally, ok && object[0] == fields[2] && object[1] == fields[0] && object[2] == fields[1] && object[3] == 0xbeef,
                                   "native Swift half components preserve adjacent fields and the result boundary");
}

// A pair requiring two GPRs spills together, leaving r9 available for the next field.
static __attribute__((naked, noinline)) void interpreter_native_test_integer_pair_callee(void)
{
    __asm__("movq 16(%rsp), %rax; movq %r9, %rdx; movq 8(%rsp), %rcx; retq");
}

static void interpreter_native_test_swift_integer_pair(InterpreterNativeTestTally* tally)
{
    const uint64_t fields[] = { UINT64_C(0x1234567887654321), UINT64_C(0xfedcba989abcdef0), 37, 0 };
    uint64_t object[] = { 0, 0, 0, 53 };
    const uint16_t type = IR_PTR;
    const InterpreterValue argument = { .low = (uintptr_t)fields };
    const IrPassed passed = { .size = sizeof(fields), .location = { .kind = BUSTER_ABI_LOCATION_SWIFT_SCALAR_PAIRS, .flags = 0x15, .registers = { 5, 0x70 } } };
    const AbiCall abi = {
        .result = { .kind = BUSTER_ABI_RESULT_REGISTERS, .flags = BUSTER_ABI_RESULT_SWIFT_MIXED | 7, .part_bytes = 0x15,
                    .registers = { BUSTER_ABI_RAX, BUSTER_ABI_RDX, BUSTER_ABI_RCX, BUSTER_ABI_REGISTER_NONE } },
        .stack_alignment_log2 = BUSTER_ABI_STACK_ALIGNMENT_LOG2, .stack_bytes = 16,
    };
    const InterpreterNativeBinding binding = { .address = (void*)interpreter_native_test_integer_pair_callee };
    const InterpreterNativeRequest request = {
        .binding = &binding, .types = &type, .arguments = &argument, .argument_count = 1, .named_count = 1,
        .abi = &abi, .passed = &passed, .result_type = IR_VOID, .result_size = sizeof(object), .destination = (uintptr_t)object,
    };
    InterpreterValue returned = { 0 };
    const bool ok = interpreter_native_invoke(&request, &returned);
    interpreter_native_test_expect(tally, ok && object[0] == fields[1] && object[1] == fields[2] && object[2] == fields[0] && object[3] == 53,
                                   "native Swift integer pairs spill together and leave a register for the following scalar");
    AbiLocation separated = passed.location;
    separated.flags = 0x51;
    interpreter_native_test_expect(tally, !abi_swift_components_valid(separated, sizeof(fields)), "paired integer halves must occupy adjacent eightbytes");
}

// The second stack argument becomes st0, the first becomes st1, and the intervening
// double returns in xmm0. Repeated calls exercise both x87 pops in the bridge.
static __attribute__((naked, noinline)) void interpreter_native_test_extended_callee(void)
{
    __asm__("fldt 8(%rsp); fldt 24(%rsp); movaps %xmm7, %xmm0; retq");
}

static void interpreter_native_test_swift_extended(InterpreterNativeTestTally* tally)
{
    struct Values { long double first; double middle; long double last; };
    const struct Values fields = { 0x1.0000000000000002p0L, 7.25, 0x1.0000000000000002p3L };
    struct Values object = { 0 };
    const uint16_t type = IR_PTR;
    const InterpreterValue argument = { .low = (uintptr_t)&fields };
    IrPassed passed = { .size = sizeof(fields), .location = { .kind = BUSTER_ABI_LOCATION_SWIFT_X87_VECTOR + 5, .flags = 0x15, .registers = { 0x70, 2 } } };
    AbiCall abi = {
        .result = { .kind = BUSTER_ABI_RESULT_REGISTERS, .flags = BUSTER_ABI_RESULT_SWIFT_VECTOR, .part_bytes = 0x15,
                    .registers = { BUSTER_ABI_REGISTER_X87, BUSTER_ABI_REGISTER_VECTOR, BUSTER_ABI_REGISTER_X87 | 1, BUSTER_ABI_REGISTER_NONE } },
        .stack_alignment_log2 = BUSTER_ABI_STACK_ALIGNMENT_LOG2, .stack_bytes = 32,
    };
    const InterpreterNativeBinding binding = { .address = (void*)interpreter_native_test_extended_callee };
    const InterpreterNativeRequest request = {
        .binding = &binding, .types = &type, .arguments = &argument, .argument_count = 1, .named_count = 1,
        .abi = &abi, .passed = &passed, .result_type = IR_VOID, .result_size = sizeof(object), .destination = (uintptr_t)&object,
    };
    InterpreterValue returned = { 0 };
    bool ok = true;
    for (uint32_t k = 0; ok && k < 12; k += 1)
    {
        ok = interpreter_native_invoke(&request, &returned) && object.first == fields.last && object.middle == fields.middle && object.last == fields.first;
    }
    interpreter_native_test_expect(tally, ok, "native Swift results return st0, xmm0 and st1 with full precision and a balanced x87 stack");
    passed.location.kind = BUSTER_ABI_LOCATION_SWIFT_NATURAL + 2;
    passed.location.flags = 0x3b; // widths 16, 8, 16
    abi.result.flags = BUSTER_ABI_RESULT_SWIFT_NATURAL;
    abi.result.part_bytes = passed.location.flags;
    object = (struct Values){ 0 };
    interpreter_native_test_expect(tally, interpreter_native_invoke(&request, &returned) && object.first == fields.last && object.middle == fields.middle && object.last == fields.first,
                                   "natural Swift component offsets preserve both extended values and the intervening SSE result");
    passed.location.registers[1] |= 0x20;
    interpreter_native_test_expect(tally, !abi_swift_components_valid(passed.location, sizeof(fields)), "a floating component cannot start an integer pair");
    abi.result.flags |= 1;
    interpreter_native_test_expect(tally, abi_swift_result_components(abi.result) == 0, "an x87 result cannot start an integer pair");
}

static __attribute__((naked, noinline)) void interpreter_native_test_swift_indirect_callee(void)
{
    __asm__("movq %rdi, (%rax); movq %rdi, 32(%rax); retq");
}

static void interpreter_native_test_swift_indirect(InterpreterNativeTestTally* tally)
{
    const uint16_t type = IR_I64;
    const InterpreterValue argument = { .low = 73 };
    const IrPassed passed = { .location = { .kind = BUSTER_ABI_LOCATION_REGISTERS, .registers = { BUSTER_ABI_RDI, BUSTER_ABI_REGISTER_NONE } } };
    const AbiCall abi = {
        .result = { .kind = BUSTER_ABI_RESULT_MEMORY, .flags = BUSTER_ABI_RESULT_SWIFT_INDIRECT },
        .stack_alignment_log2 = BUSTER_ABI_STACK_ALIGNMENT_LOG2,
    };
    uint64_t object[5] = { 0 };
    const InterpreterNativeBinding binding = { .address = (void*)interpreter_native_test_swift_indirect_callee };
    const InterpreterNativeRequest request = {
        .binding = &binding, .types = &type, .arguments = &argument, .argument_count = 1, .named_count = 1,
        .abi = &abi, .passed = &passed, .result_type = IR_VOID, .result_size = sizeof(object), .destination = (uintptr_t)object,
    };
    InterpreterValue returned = { 0 };
    const bool ok = interpreter_native_invoke(&request, &returned);
    interpreter_native_test_expect(tally, ok && object[0] == 73 && object[4] == 73, "Swift indirect result uses rax independently of ordinary arguments");
}

static void interpreter_native_test_rejections(InterpreterNativeTestTally* tally)
{
    const InterpreterNativeBinding binding = {
        .address = (void*)interpreter_native_test_signed,
    };
    uint16_t types[2] = {
        IR_I8,
        IR_I16,
    };
    const uint8_t extensions[2] = {
        1,
        1,
    };
    const InterpreterValue arguments[2] = {
        { .low = (uint8_t)-3 },
        { .low = (uint16_t)-700 },
    };
    InterpreterNativeRequest request = {
        .binding = &binding,
        .types = types,
        .extensions = extensions,
        .arguments = arguments,
        .argument_count = 2,
        .named_count = 2,
        .result_type = IR_I32,
    };
    InterpreterValue result = {
        0
    };
    bool ok = interpreter_native_invoke(&request, &result);
    interpreter_native_test_expect(tally, ok && result.low == (uint32_t)-703, "signed small native argument extensions");
    request.variadic = true;
    request.named_count = 1;
    ok = interpreter_native_invoke(&request, &result);
    interpreter_native_test_expect(tally, !ok, "unpromoted variadic integer rejected");
    types[1] = IR_F32;
    ok = interpreter_native_invoke(&request, &result);
    interpreter_native_test_expect(tally, !ok, "unpromoted variadic float rejected");
    request.argument_count = BUSTER_INTERPRETER_NATIVE_ARGUMENTS + 1;
    ok = interpreter_native_invoke(&request, &result);
    interpreter_native_test_expect(tally, !ok, "oversized argument column rejected before reading");
    request.argument_count = 2;
    request.named_count = 3;
    ok = interpreter_native_invoke(&request, &result);
    interpreter_native_test_expect(tally, !ok, "named count past argument count rejected");
    request.named_count = 2;
    types[0] = IR_VOID;
    ok = interpreter_native_invoke(&request, &result);
    interpreter_native_test_expect(tally, !ok, "void argument rejected");
    types[0] = IR_I8;
    types[1] = IR_I16;
    request.variadic = false;
    request.extensions = 0;
    ok = interpreter_native_invoke(&request, &result);
    interpreter_native_test_expect(tally, !ok, "narrow native arguments require explicit extension metadata");
    ok = interpreter_native_invoke(0, &result);
    interpreter_native_test_expect(tally, !ok, "null native request rejected");
}

static __attribute__((unused)) int run_interpreter_native_tests(int argc, char** argv)
{
    (void)argc;
    (void)argv;
    InterpreterNativeTestTally tally = {
        0
    };
    interpreter_native_test_registers(&tally);
    interpreter_native_test_limits(&tally);
    interpreter_native_test_wide(&tally);
    interpreter_native_test_typed_x87(&tally);
    interpreter_native_test_varargs(&tally);
    interpreter_native_test_allocations(&tally);
    interpreter_native_test_copy_definedness(&tally);
    interpreter_native_test_rejections(&tally);
    interpreter_native_test_swift(&tally);
    interpreter_native_test_swift_records(&tally);
    interpreter_native_test_swift_indirect(&tally);
    interpreter_native_test_swift_components(&tally);
    interpreter_native_test_swift_vector(&tally);
    interpreter_native_test_swift_halves(&tally);
    interpreter_native_test_swift_integer_pair(&tally);
    interpreter_native_test_swift_extended(&tally);
    interpreter_native_test_host_state(&tally);
    interpreter_native_test_host_files(&tally);
    printf("interpreter-native: %" PRIu64 " checks, %" PRIu64 " failures\n", tally.checks, tally.failures);
    return tally.failures != 0;
}
