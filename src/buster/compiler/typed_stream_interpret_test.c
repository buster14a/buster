// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The generated programs' test harness (#5003): a tally of checks, the globals' layout and first values, an interpreter
// of a program's typed streams (tier0_test_interpret), whose result and globals' bytes the native runs must give, and
// the runs' inputs. Tier 0's tests (tier0_test.c) and the IR lowering's, the interpreters', SSA's and Tier 1's share it;
// it was tier0_test.c's, and stays where Tier 0 goes (#3817). BACKEND owns it. Include after typed_stream_generate.c;
// every function in it is static.

#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <stdio.h>
#include <stdarg.h>
#include <inttypes.h>

// ---------------------------------------------------------------------------------------------------------------------
// The tally

typedef struct Tier0TestTally Tier0TestTally;
struct Tier0TestTally
{
    uint64_t checks;
    uint64_t failures;
};

static bool tier0_test_expect(Tier0TestTally* tally, bool condition, const char* check, const char* format, ...) __attribute__((format(printf, 4, 5)));
static bool tier0_test_expect(Tier0TestTally* tally, bool condition, const char* check, const char* format, ...)
{
    tally->checks += 1;
    if (!condition)
    {
        if (tally->failures < 20)
        {
            va_list arguments;
            va_start(arguments, format);
            fprintf(stderr, "test-tier0: %s: ", check);
            vfprintf(stderr, format, arguments);
            fprintf(stderr, "\n");
            va_end(arguments);
        }
        tally->failures += 1;
    }
    return condition;
}

static void tier0_test_report(const char* check, Tier0TestTally tally)
{
    printf("%-34s %10" PRIu64 " checks, %" PRIu64 " failed\n", check, tally.checks, tally.failures);
}

// ---------------------------------------------------------------------------------------------------------------------
// The interpreter

// The globals' memory: each global at an offset (8-aligned), as the loader lays them out, so that the interpreter and
// the native run hash the same bytes. The thread-locals (the `access` option's) have a place in the TLS block too, where
// the native run reaches them: each at tls_offsets[g] (8-aligned) in a block of tls_size bytes, a multiple of 64, which
// the thread pointer ends.
typedef struct Tier0TestData Tier0TestData;
struct Tier0TestData
{
    uint32_t offsets[BUSTER_TIER0_GENERATE_MAX_GLOBALS];
    uint32_t size;
    uint32_t tls_offsets[BUSTER_TIER0_GENERATE_MAX_GLOBALS];
    uint32_t tls_size;
};

// Whether global g is a thread-local: reached by one of the TLS accesses.
static bool tier0_test_thread_local(const Tier0Program* program, uint32_t g)
{
    return program->global_access[g] == BUSTER_TIER0_ACCESS_LOCAL_EXEC || program->global_access[g] == BUSTER_TIER0_ACCESS_INITIAL_EXEC;
}

static Tier0TestData tier0_test_layout(const Tier0Program* program)
{
    Tier0TestData data;
    memset(&data, 0, sizeof(data));
    uint32_t offset = 0;
    uint32_t tls_offset = 0;
    for (uint32_t g = 0; g < program->global_count; g += 1)
    {
        const uint32_t bytes = (tier0_class_bytes(program->global_classes[g]) * program->global_elements[g] + 7) & ~7u;
        data.offsets[g] = offset;
        offset += bytes;
        data.tls_offsets[g] = tls_offset;
        tls_offset += tier0_test_thread_local(program, g) ? bytes : 0;
    }
    data.size = offset;
    data.tls_size = (tls_offset + 63) & ~63u;
    return data;
}

// The globals' first values into `memory`.
static void tier0_test_initial(const Tier0Program* program, const Tier0TestData* data, uint8_t* memory)
{
    memset(memory, 0, data->size);
    for (uint32_t g = 0; g < program->global_count; g += 1)
    {
        const uint32_t bytes = tier0_class_bytes(program->global_classes[g]);
        for (uint32_t e = 0; e < program->global_elements[g]; e += 1)
        {
            const uint64_t value = program->global_values[program->global_first_value[g] + e];
            memcpy(memory + data->offsets[g] + e * bytes, &value, bytes);
        }
    }
}

// A value of a class from its bits: an integer sign- or zero-extended from its width, a float's bits zero-extended.
static uint64_t tier0_test_normalize(uint32_t class, uint64_t value)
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

static uint64_t tier0_test_load(uint32_t class, uint64_t address)
{
    uint64_t value = 0;
    memcpy(&value, (const void*)(uintptr_t)address, tier0_class_bytes(class));
    return tier0_test_normalize(class, value);
}

static void tier0_test_store(uint32_t class, uint64_t address, uint64_t value)
{
    memcpy((void*)(uintptr_t)address, &value, tier0_class_bytes(class));
}

static double tier0_test_double(uint32_t class, uint64_t bits)
{
    double d = 0.0;
    if (class == BUSTER_TYPED_CLASS_F32)
    {
        float f = 0.0f;
        const uint32_t low = (uint32_t)bits;
        memcpy(&f, &low, sizeof(f));
        d = (double)f;
    }
    else
    {
        memcpy(&d, &bits, sizeof(d));
    }
    return d;
}

static uint64_t tier0_test_bits(uint32_t class, double d)
{
    uint64_t bits = 0;
    if (class == BUSTER_TYPED_CLASS_F32)
    {
        const float f = (float)d;
        uint32_t low = 0;
        memcpy(&low, &f, sizeof(low));
        bits = low;
    }
    else
    {
        memcpy(&bits, &d, sizeof(bits));
    }
    return bits;
}

// A conversion as Tier 0 makes it (and C, but for floating values out of an integer's range, which cvttsd2si makes the
// integer indefinite).
static uint64_t tier0_test_convert(uint32_t to, uint32_t from, uint64_t value)
{
    uint64_t result = 0;
    const bool to_floating = tier0_class_floating(to);
    const bool from_floating = tier0_class_floating(from);
    if (!to_floating && !from_floating)
    {
        result = tier0_test_normalize(to, value);
    }
    else if (to_floating && !from_floating)
    {
        const double d = tier0_class_signed(from) ? (double)(int64_t)value : (double)value;
        // A float from an integer rounds once, from the integer: as cvtsi2ss does.
        if (to == BUSTER_TYPED_CLASS_F32)
        {
            const float f = tier0_class_signed(from) ? (float)(int64_t)value : (float)value;
            uint32_t bits = 0;
            memcpy(&bits, &f, sizeof(bits));
            result = bits;
        }
        else
        {
            result = tier0_test_bits(to, d);
        }
    }
    else if (to == BUSTER_TYPED_CLASS_U64 && from_floating)
    {
        // Tier 0's unsigned truncation (tier0_emit_u64_convert): the signed one below 2^63 (or unordered), and from 2^63
        // the signed one of the value less 2^63, its top bit flipped.
        if (from == BUSTER_TYPED_CLASS_F32)
        {
            float f = 0.0f;
            const uint32_t low = (uint32_t)value;
            memcpy(&f, &low, sizeof(f));
            const bool high = f >= 0x1p63f;
            result = (uint64_t)_mm_cvttss_si64(_mm_set_ss(high ? f - 0x1p63f : f)) ^ (high ? 1ull << 63 : 0);
        }
        else
        {
            const double d = tier0_test_double(from, value);
            const bool high = d >= 0x1p63;
            result = (uint64_t)_mm_cvttsd_si64(_mm_set_sd(high ? d - 0x1p63 : d)) ^ (high ? 1ull << 63 : 0);
        }
    }
    else if (!to_floating && from_floating)
    {
        const bool wide = tier0_class_bytes(to) == 8 || to == BUSTER_TYPED_CLASS_U32;
        if (from == BUSTER_TYPED_CLASS_F32)
        {
            const __m128 v = _mm_castsi128_ps(_mm_cvtsi32_si128((int32_t)(uint32_t)value));
            result = wide ? (uint64_t)_mm_cvttss_si64(v) : (uint64_t)(int64_t)_mm_cvttss_si32(v);
        }
        else
        {
            const __m128d v = _mm_castsi128_pd(_mm_cvtsi64_si128((int64_t)value));
            result = wide ? (uint64_t)_mm_cvttsd_si64(v) : (uint64_t)(int64_t)_mm_cvttsd_si32(v);
        }
        result = tier0_test_normalize(to, result);
    }
    else
    {
        result = tier0_test_bits(to, tier0_test_double(from, value));
    }
    return result;
}

static uint64_t tier0_test_binary(uint32_t kind, uint32_t class, uint64_t a, uint64_t b, bool* fault)
{
    uint64_t result = 0;
    if (tier0_class_floating(class))
    {
        double x = tier0_test_double(class, a);
        double y = tier0_test_double(class, b);
        if (class == BUSTER_TYPED_CLASS_F32)
        {
            const float fx = (float)x;
            const float fy = (float)y;
            const float r = kind == BUSTER_TYPED_ADD ? fx + fy : kind == BUSTER_TYPED_SUB ? fx - fy : kind == BUSTER_TYPED_MUL ? fx * fy : fx / fy;
            result = tier0_test_bits(class, (double)r);
        }
        else
        {
            const double r = kind == BUSTER_TYPED_ADD ? x + y : kind == BUSTER_TYPED_SUB ? x - y : kind == BUSTER_TYPED_MUL ? x * y : x / y;
            result = tier0_test_bits(class, r);
        }
    }
    else
    {
        const bool wide = tier0_class_bytes(class) == 8;
        const bool is_signed = tier0_class_signed(class);
        const uint32_t mask = wide ? 63 : 31;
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
            result = a << (b & mask);
            break;
        case BUSTER_TYPED_SHR:
            result = is_signed ? (uint64_t)((int64_t)a >> (b & mask)) : (wide ? a : (uint32_t)a) >> (b & mask);
            break;
        default:
        {
            // DIV and MOD of normalized operands: as the class's width says.
            const int64_t sa = wide ? (int64_t)a : (int64_t)(int32_t)a;
            const int64_t sb = wide ? (int64_t)b : (int64_t)(int32_t)b;
            const uint64_t ua = wide ? a : (uint32_t)a;
            const uint64_t ub = wide ? b : (uint32_t)b;
            *fault = ub == 0 || (is_signed && sb == -1);
            if (!*fault)
            {
                result = kind == BUSTER_TYPED_DIV ? (is_signed ? (uint64_t)(sa / sb) : ua / ub) : (is_signed ? (uint64_t)(sa % sb) : ua % ub);
            }
            break;
        }
        }
        result = tier0_test_normalize(class, result);
    }
    return result;
}

static uint64_t tier0_test_compare(uint32_t kind, uint32_t class, uint64_t a, uint64_t b)
{
    bool holds = false;
    if (tier0_class_floating(class))
    {
        const double x = tier0_test_double(class, a);
        const double y = tier0_test_double(class, b);
        holds = kind == BUSTER_TYPED_EQ ? x == y : kind == BUSTER_TYPED_NE ? x != y : kind == BUSTER_TYPED_LT ? x < y : kind == BUSTER_TYPED_LE ? x <= y : kind == BUSTER_TYPED_GT ? x > y : x >= y;
    }
    else if (tier0_class_signed(class))
    {
        const int64_t x = (int64_t)a;
        const int64_t y = (int64_t)b;
        holds = kind == BUSTER_TYPED_EQ ? x == y : kind == BUSTER_TYPED_NE ? x != y : kind == BUSTER_TYPED_LT ? x < y : kind == BUSTER_TYPED_LE ? x <= y : kind == BUSTER_TYPED_GT ? x > y : x >= y;
    }
    else
    {
        holds = kind == BUSTER_TYPED_EQ ? a == b : kind == BUSTER_TYPED_NE ? a != b : kind == BUSTER_TYPED_LT ? a < b : kind == BUSTER_TYPED_LE ? a <= b : kind == BUSTER_TYPED_GT ? a > b : a >= b;
    }
    return holds ? 1 : 0;
}

// A frame of the interpreter: the function, where it is, its locals' slots, its objects' memory, its stack's base, and
// how much of the allocations' area was taken when it began, which its return gives back; and for its return, whether
// its caller's call pushes a value, and where a record it returns in registers goes (its caller's result object,
// `result_size` bytes).
typedef struct Tier0TestFrame Tier0TestFrame;
struct Tier0TestFrame
{
    uint32_t function;
    uint32_t entry;
    uint64_t* locals;
    uint8_t* objects;
    uint32_t stack_base;
    uint32_t allocated;
    bool push;
    uint8_t* result_object;
    uint32_t result_size;
};

#define BUSTER_TIER0_TEST_FRAMES 256
#define BUSTER_TIER0_TEST_STACK 4096
#define BUSTER_TIER0_TEST_SLOTS (BUSTER_TIER0_TEST_FRAMES * BUSTER_TIER0_GENERATE_MAX_LOCALS)
// A frame's objects' bytes, each object at a multiple of its alignment and of 16, the frame's at a multiple of 4096, the
// most the generator aligns one to (its objects take a few hundred bytes at most but those aligned to 4096, a few
// thousand, and its records' objects up to 136 each).
#define BUSTER_TIER0_TEST_OBJECT_BYTES 65536
#define BUSTER_TIER0_TEST_OBJECT_ALIGNMENT 4096
// A function's address in the interpreter: its index under this tag.
#define BUSTER_TIER0_TEST_FUNCTION_TAG 0xf0f0000000000000ull
#define BUSTER_TIER0_TEST_STEPS 200000000ull
// The area ALLOCA takes from, every allocation a multiple of 16 at a multiple of 16, as the native stack has them.
#define BUSTER_TIER0_TEST_ALLOCATION_BYTES (1u << 20)

// Runs the program's entry (its last function) on three arguments over the globals at `globals` (the data layout's),
// and returns its result; `fault` is set on a division the generator should have made safe, past the step budget, on
// an indirect call that reaches a function of another type, on allocations past their area, or on a restore to a
// position the frame's allocations never had.
static uint64_t tier0_test_interpret(const Tier0Program* program, const Tier0Functions* functions, const Tier0TestData* data, uint8_t* globals,
                                     const uint64_t* inputs, bool* fault)
{
    static Tier0TestFrame frames[BUSTER_TIER0_TEST_FRAMES];
    static uint64_t stack[BUSTER_TIER0_TEST_STACK];
    static uint64_t slots[BUSTER_TIER0_TEST_SLOTS];
    static uint8_t objects[BUSTER_TIER0_TEST_FRAMES * BUSTER_TIER0_TEST_OBJECT_BYTES] __attribute__((aligned(BUSTER_TIER0_TEST_OBJECT_ALIGNMENT)));
    static uint8_t allocations[BUSTER_TIER0_TEST_ALLOCATION_BYTES] __attribute__((aligned(64)));
    uint32_t allocated = 0;
    // Each object's offset in its frame's memory, by the program's local index.
    static uint32_t object_offsets[BUSTER_TIER0_GENERATE_MAX_FUNCTIONS * BUSTER_TIER0_GENERATE_MAX_LOCALS];
    uint32_t depth = 1;
    uint32_t top = 0;
    uint64_t result = 0;
    uint64_t steps = 0;
    const uint32_t entry = program->function_count - 1;
    *fault = false;
    // The most bytes a frame's objects take, which a call clears.
    uint32_t extent = 0;
    for (uint32_t f = 0; f < program->function_count; f += 1)
    {
        const Tier0GeneratedFunction* function = &program->functions[f];
        uint32_t offset = 0;
        for (uint32_t l = 0; l < function->local_count; l += 1)
        {
            const uint32_t size = program->local_sizes != 0 ? program->local_sizes[function->first_local + l] : 0;
            const uint32_t alignment = size != 0 ? 1u << program->local_alignments[function->first_local + l] : 16;
            offset = (offset + (alignment > 16 ? alignment : 16) - 1) & ~((alignment > 16 ? alignment : 16) - 1);
            object_offsets[function->first_local + l] = offset;
            offset += (size + 15) & ~15u;
        }
        *fault |= offset > BUSTER_TIER0_TEST_OBJECT_BYTES;
        extent = offset > extent ? offset : extent;
    }
    extent = extent < BUSTER_TIER0_TEST_OBJECT_BYTES ? extent : BUSTER_TIER0_TEST_OBJECT_BYTES;
    frames[0] = (Tier0TestFrame){ entry, 0, slots, objects, 0, 0, false, 0, 0 };
    memset(slots, 0, sizeof(uint64_t) * BUSTER_TIER0_GENERATE_MAX_LOCALS);
    memset(objects, 0, extent);
    for (uint32_t p = 0; p < 3 && p < functions->functions[entry].parameter_count; p += 1)
    {
        slots[p] = inputs[p];
    }
    while (depth != 0 && !*fault)
    {
        Tier0TestFrame* frame = &frames[depth - 1];
        const Tier0Function* f = &functions->functions[frame->function];
        steps += 1;
        if (frame->entry >= f->count)
        {
            // Off the end of a void function.
            depth -= 1;
            top = frame->stack_base;
            allocated = frame->allocated;
            continue;
        }
        const uint32_t i = frame->entry;
        frame->entry += 1;
        const uint32_t kind = f->kinds[i];
        const uint32_t class = f->classes[i];
        const uint32_t operand = i > 0 ? f->classes[i - 1] : 0;
        const uint64_t value = f->values[i];
        switch (kind)
        {
        case BUSTER_TYPED_CONST:
            stack[top++] = value;
            break;
        case BUSTER_TYPED_LOCAL:
            stack[top++] = tier0_test_load(class, (uint64_t)(uintptr_t)&frame->locals[value]);
            break;
        case BUSTER_TYPED_LOCAL_ADDRESS:
            stack[top++] = tier0_is_object(f, value) ? (uint64_t)(uintptr_t)(frame->objects + object_offsets[program->functions[frame->function].first_local + value])
                                                     : (uint64_t)(uintptr_t)&frame->locals[value];
            break;
        case BUSTER_TYPED_GLOBAL:
            stack[top++] = tier0_test_load(class, (uint64_t)(uintptr_t)(globals + data->offsets[value - 1]));
            break;
        case BUSTER_TYPED_GLOBAL_ADDRESS:
            // A function's address is its index under a tag, which only an indirect call reads.
            stack[top++] = value <= program->global_count ? (uint64_t)(uintptr_t)(globals + data->offsets[value - 1])
                                                          : BUSTER_TIER0_TEST_FUNCTION_TAG | (value - 1 - program->global_count);
            break;
        case BUSTER_TYPED_DUP:
            stack[top] = stack[top - 1];
            top += 1;
            break;
        case BUSTER_TYPED_NEG:
            stack[top - 1] = tier0_class_floating(class) ? stack[top - 1] ^ (class == BUSTER_TYPED_CLASS_F32 ? 0x80000000ull : 0x8000000000000000ull)
                                                         : tier0_test_normalize(class, 0 - stack[top - 1]);
            break;
        case BUSTER_TYPED_NOT:
            stack[top - 1] = tier0_test_normalize(class, ~stack[top - 1]);
            break;
        case BUSTER_TYPED_CONVERT:
            stack[top - 1] = tier0_test_convert(class, operand, stack[top - 1]);
            break;
        case BUSTER_TYPED_LOAD:
            stack[top - 1] = tier0_test_load(class, stack[top - 1]);
            break;
        case BUSTER_TYPED_PTR_ADD:
            top -= 1;
            stack[top - 1] += stack[top] * value;
            break;
        case BUSTER_TYPED_EQ:
        case BUSTER_TYPED_NE:
        case BUSTER_TYPED_LT:
        case BUSTER_TYPED_LE:
        case BUSTER_TYPED_GT:
        case BUSTER_TYPED_GE:
            top -= 1;
            stack[top - 1] = tier0_test_compare(kind, operand, stack[top - 1], stack[top]);
            break;
        case BUSTER_TYPED_STORE:
        case BUSTER_TYPED_SET:
            top -= 2;
            tier0_test_store(class, stack[top], stack[top + 1]);
            if (kind == BUSTER_TYPED_STORE)
            {
                stack[top] = stack[top + 1];
                top += 1;
            }
            break;
        case BUSTER_TYPED_STORE_LOCAL:
        case BUSTER_TYPED_SET_LOCAL:
            tier0_test_store(class, (uint64_t)(uintptr_t)&frame->locals[value], stack[top - 1]);
            top -= kind == BUSTER_TYPED_SET_LOCAL ? 1 : 0;
            break;
        case BUSTER_TYPED_STORE_GLOBAL:
        case BUSTER_TYPED_SET_GLOBAL:
            tier0_test_store(class, (uint64_t)(uintptr_t)(globals + data->offsets[value - 1]), stack[top - 1]);
            top -= kind == BUSTER_TYPED_SET_GLOBAL ? 1 : 0;
            break;
        case BUSTER_TYPED_CALL:
        {
            uint32_t callee = program->call_callees[program->functions[frame->function].first_call + value];
            const uint32_t arguments = f->call_argument_counts[value];
            if (depth >= BUSTER_TIER0_TEST_FRAMES)
            {
                *fault = true;
                break;
            }
            uint64_t* locals = frame->locals + BUSTER_TIER0_GENERATE_MAX_LOCALS;
            uint8_t* callee_objects = frame->objects + BUSTER_TIER0_TEST_OBJECT_BYTES;
            memset(locals, 0, sizeof(uint64_t) * BUSTER_TIER0_GENERATE_MAX_LOCALS);
            memset(callee_objects, 0, extent);
            top -= arguments;
            const uint32_t base = top;
            if (f->call_targets[value] == 0)
            {
                // An indirect call's callee, under its arguments: a function's tagged index, the one the pointer holds
                // when the call runs. Its type must be the call's, checked here apart from the generator's choice of
                // candidates: its result's class and record the call's callee's, and each parameter's class and record
                // its argument's (a record's argument is its address, U64).
                top -= 1;
                const uint64_t address = stack[top];
                const uint32_t held = (uint32_t)(address & 0xffff);
                const bool function_held = (address & ~0xffffull) == BUSTER_TIER0_TEST_FUNCTION_TAG && held < program->function_count;
                const Tier0GeneratedFunction* target = &program->functions[function_held ? held : callee];
                const uint32_t spelled = target->hidden ? 1 : 0;
                bool typed = function_held && target->parameter_count == arguments + spelled && target->result_class == class &&
                             target->result_record == program->functions[callee].result_record;
                for (uint32_t a = 0; a < arguments && typed; a += 1)
                {
                    const uint32_t at = target->first_local + spelled + a;
                    const uint32_t record = program->local_records != 0 ? program->local_records[at] : BUSTER_TIER0_GENERATE_NO_RECORD;
                    const uint32_t argument = f->call_first[value] + a;
                    typed = record != BUSTER_TIER0_GENERATE_NO_RECORD ? program->argument_records[argument] == record
                                                                      : program->local_classes[at] == f->argument_classes[argument];
                }
                *fault |= !typed;
                callee = function_held ? held : callee;
            }
            // The arguments into the callee's parameters: a value into its local, a record's bytes from its address
            // into the parameter's object; a hidden pointer, parameter 0, is the call's result object's address.
            const Tier0GeneratedFunction* target = &program->functions[callee];
            const uint32_t spelled = target->hidden ? 1 : 0;
            const uint32_t object = f->call_result_objects != 0 ? f->call_result_objects[value] : 0;
            uint8_t* result_object = object != 0 ? frame->objects + object_offsets[program->functions[frame->function].first_local + object - 1] : 0;
            for (uint32_t a = 0; a < arguments; a += 1)
            {
                const uint32_t size = f->argument_sizes != 0 ? f->argument_sizes[f->call_first[value] + a] : 0;
                const uint32_t at = target->first_local + spelled + a;
                if (size != 0)
                {
                    memcpy(callee_objects + object_offsets[at], (const void*)(uintptr_t)stack[base + a], size);
                }
                else
                {
                    locals[spelled + a] = stack[base + a];
                }
            }
            if (target->hidden)
            {
                locals[0] = (uint64_t)(uintptr_t)result_object;
            }
            const Tier0Function* callee_function = &functions->functions[callee];
            frames[depth] = (Tier0TestFrame){ callee, 0, locals, callee_objects, top, allocated, class != BUSTER_TYPED_CLASS_VOID, result_object,
                                              callee_function->result_size };
            depth += 1;
            break;
        }
        case BUSTER_TYPED_DISCARD:
            top -= 1;
            break;
        case BUSTER_TYPED_COPY:
            top -= 2;
            memmove((void*)(uintptr_t)stack[top], (const void*)(uintptr_t)stack[top + 1], tier0_copy_bytes(value & ~BUSTER_TYPED_ACCESS_VOLATILE));
            break;
        case BUSTER_TYPED_BRANCH_FALSE:
        case BUSTER_TYPED_BRANCH_TRUE:
            top -= 1;
            if ((stack[top] != 0) == (kind == BUSTER_TYPED_BRANCH_TRUE))
            {
                frame->entry = (uint32_t)value;
            }
            break;
        case BUSTER_TYPED_JUMP:
        case BUSTER_TYPED_JUMP_VALUE:
            frame->entry = (uint32_t)value;
            break;
        case BUSTER_TYPED_ALLOCA:
        {
            // The bytes rounded up to 16, past what is taken; a count past the area is a fault.
            const uint64_t bytes = stack[top - 1] <= BUSTER_TIER0_TEST_ALLOCATION_BYTES ? (stack[top - 1] + 15) & ~15ull : UINT64_MAX;
            *fault |= bytes > BUSTER_TIER0_TEST_ALLOCATION_BYTES - allocated;
            stack[top - 1] = (uint64_t)(uintptr_t)(allocations + (*fault ? 0 : allocated));
            allocated += *fault ? 0 : (uint32_t)bytes;
            break;
        }
        case BUSTER_TYPED_STACK_SAVE:
            stack[top++] = allocated;
            break;
        case BUSTER_TYPED_STACK_RESTORE:
            // A position this frame's allocations passed, and no further than they are.
            top -= 1;
            *fault |= stack[top] < frame->allocated || stack[top] > allocated;
            allocated = *fault ? allocated : (uint32_t)stack[top];
            break;
        case BUSTER_TYPED_RETURN:
        {
            // A record returned in registers is its bytes' address (result_size), copied into the caller's object.
            const uint64_t returned = class != BUSTER_TYPED_CLASS_VOID ? stack[top - 1] : 0;
            if (frame->result_size != 0 && frame->result_object != 0)
            {
                memcpy(frame->result_object, (const void*)(uintptr_t)returned, frame->result_size);
            }
            depth -= 1;
            top = frame->stack_base;
            allocated = frame->allocated;
            if (depth != 0 && frame->push && class != BUSTER_TYPED_CLASS_VOID)
            {
                stack[top++] = returned;
            }
            result = returned;
            break;
        }
        default:
            top -= 1;
            stack[top - 1] = tier0_test_binary(kind, class, stack[top - 1], stack[top], fault);
            break;
        }
        *fault |= steps > BUSTER_TIER0_TEST_STEPS || top + 64 > BUSTER_TIER0_TEST_STACK;
    }
    return result;
}

static uint64_t tier0_test_hash(const uint8_t* bytes, uint64_t length)
{
    uint64_t hash = 0xcbf29ce484222325ull;
    for (uint64_t b = 0; b < length; b += 1)
    {
        hash = (hash ^ bytes[b]) * 0x100000001b3ull;
    }
    return hash;
}

// ---------------------------------------------------------------------------------------------------------------------
// The runs' inputs

#define BUSTER_TIER0_TEST_INPUTS 8
#define BUSTER_TIER0_TEST_PAGE 4096u
#define BUSTER_TIER0_TEST_RUN_SECONDS 10

// The inputs of a program's runs: random values, some small.
static void tier0_test_inputs(uint64_t seed, uint64_t inputs[BUSTER_TIER0_TEST_INPUTS][3])
{
    uint64_t state = seed ^ 0x5eedull;
    for (uint32_t r = 0; r < BUSTER_TIER0_TEST_INPUTS; r += 1)
    {
        for (uint32_t a = 0; a < 3; a += 1)
        {
            const uint64_t value = tier0_generate_random(&state);
            inputs[r][a] = r < 4 ? value % 7 : value;
        }
    }
}
