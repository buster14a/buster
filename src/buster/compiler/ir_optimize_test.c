// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Original fixtures for #139. The arithmetic oracle uses wide signed C arithmetic, separately from the optimizer's
// bit-pattern arithmetic. Guarded columns end at inaccessible pages and include empty and every partial batch.
// main.c includes this file after ir_optimize.c; run_ir_optimize_tests is the command entry point.

#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <unistd.h>

// Keep the production if-converter's first include at its original position in every main unit.
#if BUSTER_IN_UNIT(BUSTER_UNIT_BACKEND)

typedef struct IrOptimizeTest IrOptimizeTest;
struct IrOptimizeTest
{
    uint64_t checks;
    uint64_t failures;
    uint64_t random;
    // FNV-1a digests of every if-converted, threaded and sunk fixture's result, in order (#2924): frozen where each pass's
    // vector path and its scalar twin agreed. The fixtures don't depend on the seed, which picks execution inputs alone.
    uint64_t if_convert_digest;
    uint64_t thread_digest;
    uint64_t sink_digest;
    // test-ir-unroll's: every fixture's unrolled function and counts, with the default seed and shapes.
    uint64_t unroll_digest;
    // Value numbering with memory's generated programs' and overflow fixture's results (ir_optimize_memory_test.c), in
    // order, frozen where the pass's vector path and its scalar twin agreed: with the default seed, which generates them.
    uint64_t memory_digest;
    // test-ir-licm's: every fixture's moved function and counts by LICM's per-loop walk (ir_licm_test_fold), in order,
    // frozen where the walk and its whole-function oracle agreed (#2979): with the default seed, which generates the chains.
    // Refrozen for #3479's merge of equal values moved to one preheader (ir_licm_merge): without it the result is the
    // earlier digest's, and only the generated loops of repeated values merge any (eight results), each verifying whole.
    uint64_t licm_digest;
    // The verified optimizer's results by ir_optimize_test_compare, in order, by its scalar passes, the ones #2924 kept:
    // frozen while the vector passes were still beside them, with the default seed.
    uint64_t optimize_digest;
    uint64_t gvn_digest;
};

#define BUSTER_IR_OPTIMIZE_TEST_DIGEST_BASIS UINT64_C(0xcbf29ce484222325)
#define BUSTER_IR_OPTIMIZE_TEST_IF_CONVERT_DIGEST UINT64_C(0x75253a506ea076dd)
#define BUSTER_IR_OPTIMIZE_TEST_THREAD_DIGEST UINT64_C(0x3eb6c488a41e3c42)
#define BUSTER_IR_OPTIMIZE_TEST_SINK_DIGEST UINT64_C(0x63f6c4e655e9e7c8)
#define BUSTER_IR_OPTIMIZE_TEST_UNROLL_DIGEST UINT64_C(0x2973ec359d5b4b06)
#define BUSTER_IR_OPTIMIZE_TEST_SEED UINT64_C(139)
#define BUSTER_IR_OPTIMIZE_TEST_MEMORY_DIGEST UINT64_C(0x74c13bdafd078a9f)
#define BUSTER_IR_OPTIMIZE_TEST_LICM_DIGEST UINT64_C(0x1634a695908084f9)
#define BUSTER_IR_OPTIMIZE_TEST_GVN_DIGEST UINT64_C(0x1a6c715c7d33b026)
#define BUSTER_IR_OPTIMIZE_TEST_OPTIMIZE_DIGEST UINT64_C(0x292b130a5600b0e5)

static void ir_optimize_test_expect(IrOptimizeTest* test, bool condition, const char* description)
{
    test->checks += 1;
    if (!condition)
    {
        if (test->failures < 8)
        {
            fprintf(stderr, "ir-optimize: %s\n", description);
        }
        test->failures += 1;
    }
}

static uint64_t ir_optimize_test_random(IrOptimizeTest* test)
{
    uint64_t state = test->random;
    state ^= state << 13;
    state ^= state >> 7;
    state ^= state << 17;
    test->random = state;
    return state;
}

static bool ir_optimize_test_fold_oracle(uint32_t operation, uint32_t width, uint64_t left, uint64_t right, uint64_t* output)
{
    bool folded = width >= 1 && width <= 64;
    unsigned __int128 value = 0;
    if (folded)
    {
        const unsigned __int128 modulus = (unsigned __int128)1 << width;
        const unsigned __int128 a = left % modulus;
        const unsigned __int128 b = operation >= IROPT_FOLD_SHL && operation <= IROPT_FOLD_ASHR ? right : right % modulus;
        const __int128 sa = a >= modulus / 2 ? (__int128)a - (__int128)modulus : (__int128)a;
        const __int128 sb = b >= modulus / 2 ? (__int128)b - (__int128)modulus : (__int128)b;
        switch (operation)
        {
            case IROPT_FOLD_ADD: value = a + b; break;
            case IROPT_FOLD_SUB: value = a + modulus - b; break;
            case IROPT_FOLD_MUL: value = a * b; break;
            case IROPT_FOLD_AND: value = a & b; break;
            case IROPT_FOLD_OR: value = a | b; break;
            case IROPT_FOLD_XOR: value = a ^ b; break;
            case IROPT_FOLD_EQ: value = a == b; break;
            case IROPT_FOLD_NE: value = a != b; break;
            case IROPT_FOLD_ULT: value = a < b; break;
            case IROPT_FOLD_ULE: value = a <= b; break;
            case IROPT_FOLD_SLT: value = sa < sb; break;
            case IROPT_FOLD_SLE: value = sa <= sb; break;
            case IROPT_FOLD_SHL:
            case IROPT_FOLD_LSHR:
            case IROPT_FOLD_ASHR:
            {
                folded = b < width;
                if (folded)
                {
                    const unsigned __int128 factor = (unsigned __int128)1 << b;
                    if (operation == IROPT_FOLD_SHL)
                    {
                        value = a * factor;
                    }
                    else if (operation == IROPT_FOLD_LSHR)
                    {
                        value = a / factor;
                    }
                    else
                    {
                        // Arithmetic shift rounds a negative quotient down rather than C division's toward-zero.
                        const __int128 adjusted = sa < 0 ? sa - (__int128)factor + 1 : sa;
                        value = (unsigned __int128)(adjusted / (__int128)factor);
                    }
                }
            } break;
            case IROPT_FOLD_UDIV:
            case IROPT_FOLD_UREM:
            {
                folded = b != 0;
                if (folded)
                {
                    value = operation == IROPT_FOLD_UDIV ? a / b : a % b;
                }
            } break;
            case IROPT_FOLD_SDIV:
            case IROPT_FOLD_SREM:
            {
                folded = b != 0 && !(sa == -(__int128)(modulus / 2) && sb == -1);
                if (folded)
                {
                    value = operation == IROPT_FOLD_SDIV ? (unsigned __int128)(sa / sb) : (unsigned __int128)(sa % sb);
                }
            } break;
            default: folded = false; break;
        }
        if (folded)
        {
            *output = (uint64_t)(value % modulus);
        }
    }
    return folded;
}

static void ir_optimize_test_folds(IrOptimizeTest* test)
{
    static const uint32_t widths[] = { 0, 1, 8, 16, 32, 64, 65 };
    static const uint64_t extremes[] = { 0, 1, 7, 8, 15, 16, 31, 32, 63, 64, 127, 128, 255, 256, UINT64_C(0x80000000), UINT64_C(0x8000000000000000), UINT64_MAX };
    for (uint32_t w = 0; w < sizeof(widths) / sizeof(widths[0]); w += 1)
    {
        for (uint32_t operation = IROPT_FOLD_NONE; operation <= IROPT_FOLD_SLE; operation += 1)
        {
            for (uint32_t a = 0; a < sizeof(extremes) / sizeof(extremes[0]); a += 1)
            {
                for (uint32_t b = 0; b < sizeof(extremes) / sizeof(extremes[0]); b += 1)
                {
                    uint64_t expected = UINT64_C(0x1122334455667788);
                    uint64_t actual = expected;
                    const bool expected_fold = ir_optimize_test_fold_oracle(operation, widths[w], extremes[a], extremes[b], &expected);
                    const bool actual_fold = ir_optimize_fold_one(operation, widths[w], extremes[a], extremes[b], &actual);
                    ir_optimize_test_expect(test, expected_fold == actual_fold && actual == expected, "integer fold versus wide arithmetic");
                }
            }
        }
    }
}

static void ir_optimize_test_fold_guards(IrOptimizeTest* test)
{
    const long page_size = sysconf(_SC_PAGESIZE);
    void* mapping = page_size > 0 ? mmap(0, (uint64_t)page_size * 12, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0) : MAP_FAILED;
    bool ready = mapping != MAP_FAILED;
    for (uint32_t p = 1; ready && p < 12; p += 2)
    {
        ready = mprotect((char*)mapping + p * page_size, page_size, PROT_NONE) == 0;
    }
    ir_optimize_test_expect(test, ready, "guard page setup");
    for (uint32_t count = 0; ready && count <= BUSTER_IR_OPTIMIZE_BATCH; count += 1)
    {
        uint32_t* operation = (uint32_t*)((char*)mapping + page_size - count * sizeof(uint32_t));
        uint32_t* width = (uint32_t*)((char*)mapping + 3 * page_size - count * sizeof(uint32_t));
        uint64_t* left = (uint64_t*)((char*)mapping + 5 * page_size - count * sizeof(uint64_t));
        uint64_t* right = (uint64_t*)((char*)mapping + 7 * page_size - count * sizeof(uint64_t));
        uint64_t* scalar = (uint64_t*)((char*)mapping + 9 * page_size - count * sizeof(uint64_t));
        for (uint32_t iteration = 0; iteration < 512; iteration += 1)
        {
            for (uint32_t i = 0; i < count; i += 1)
            {
                operation[i] = ir_optimize_test_random(test) % (IROPT_FOLD_SLE + 2);
                width[i] = ir_optimize_test_random(test) % 66;
                left[i] = ir_optimize_test_random(test);
                right[i] = ir_optimize_test_random(test);
                scalar[i] = UINT64_C(0xfedcba9876543210);
            }
            IrOptimizeFoldBatch batch = {
                .count = count,
                .operation = operation,
                .width = width,
                .left = left,
                .right = right,
                .result = scalar,
            };
            const uint16_t active = iteration == 0 ? UINT16_MAX : ir_optimize_test_random(test);
            const uint16_t scalar_folded = ir_optimize_fold_batch(batch, active);
            for (uint32_t i = 0; i < count; i += 1)
            {
                uint64_t expected = UINT64_C(0xfedcba9876543210);
                bool expected_folded = false;
                if ((active & (UINT32_C(1) << i)) != 0)
                {
                    expected_folded = ir_optimize_test_fold_oracle(operation[i], width[i], left[i], right[i], &expected);
                }
                ir_optimize_test_expect(test, scalar[i] == expected && ((scalar_folded >> i) & 1) == expected_folded, "guarded folds and inactive stores");
            }
        }
    }
    if (mapping != MAP_FAILED)
    {
        munmap(mapping, (uint64_t)page_size * 12);
    }
    const IrOptimizeFoldBatch invalid = { .count = BUSTER_IR_OPTIMIZE_BATCH + 1 };
    ir_optimize_test_expect(test, ir_optimize_fold_batch(invalid, UINT16_MAX) == 0, "invalid count without column access");
}

static void ir_optimize_test_instruction(IrFunction* f, uint32_t i, uint8_t op, uint8_t type, uint32_t a, uint32_t b, uint32_t c)
{
    f->op[i] = op;
    f->type[i] = type;
    f->a[i] = a;
    f->b[i] = b;
    f->c[i] = c;
}

static bool ir_optimize_test_equal(const IrFunction* a, const IrFunction* b)
{
    bool equal = a->instruction_count == b->instruction_count && a->block_count == b->block_count && a->constant_count == b->constant_count && a->extra_count == b->extra_count && a->slot_count == b->slot_count && a->address_count == b->address_count && a->call_count == b->call_count && a->call_type_count == b->call_type_count && a->parameter_count == b->parameter_count && a->result_type == b->result_type && a->symbol_count == b->symbol_count;
    if (equal)
    {
        const uint64_t n = a->instruction_count;
        equal = (n == 0 || (memcmp(a->op, b->op, n) == 0 && memcmp(a->type, b->type, n) == 0 && memcmp(a->flags, b->flags, n) == 0 && memcmp(a->alignment_log2, b->alignment_log2, n) == 0 && memcmp(a->a, b->a, n * 4) == 0 && memcmp(a->b, b->b, n * 4) == 0 && memcmp(a->c, b->c, n * 4) == 0));
        equal = equal && memcmp(a->block_offsets, b->block_offsets, ((uint64_t)a->block_count + 1) * 4) == 0;
        equal = equal && (a->extra_count == 0 || memcmp(a->extra, b->extra, (uint64_t)a->extra_count * 4) == 0);
        equal = equal && (a->constant_count == 0 || memcmp(a->constants, b->constants, (uint64_t)a->constant_count * sizeof(IrConstant)) == 0);
        equal = equal && a->vector_constant_count == b->vector_constant_count &&
                (a->vector_constant_count == 0 || memcmp(a->vector_constants, b->vector_constants, (uint64_t)a->vector_constant_count * sizeof(IrSimdValue)) == 0);
        equal = equal && (a->call_count == 0 || memcmp(a->calls, b->calls, (uint64_t)a->call_count * sizeof(IrCall)) == 0);
        equal = equal && a->label_count == b->label_count && (a->label_count == 0 || memcmp(a->labels, b->labels, (uint64_t)a->label_count * 4) == 0);
        equal = equal && a->abi_call_count == b->abi_call_count && (a->abi_call_count == 0 || memcmp(a->abi_calls, b->abi_calls, (uint64_t)a->abi_call_count * sizeof(IrAbiCall)) == 0);
        equal = equal && a->passed_count == b->passed_count && (a->passed_count == 0 || memcmp(a->passed, b->passed, (uint64_t)a->passed_count * sizeof(IrPassed)) == 0);
        equal = equal && a->parameter_passed == b->parameter_passed && a->result_size == b->result_size && memcmp(&a->result_abi, &b->result_abi, sizeof(AbiReturn)) == 0 && a->variadic == b->variadic && memcmp(&a->incoming, &b->incoming, sizeof(AbiCall)) == 0;
    }
    return equal;
}

static void ir_optimize_test_fold(uint64_t* digest, uint64_t value)
{
    for (uint32_t k = 0; k < 8; k += 1)
    {
        *digest = (*digest ^ ((value >> (k * 8)) & 0xff)) * UINT64_C(0x100000001b3);
    }
}

static void ir_optimize_test_fold_bytes(uint64_t* digest, const void* bytes, uint64_t count)
{
    const uint8_t* source = bytes;
    for (uint64_t k = 0; k < count; k += 1)
    {
        *digest = (*digest ^ source[k]) * UINT64_C(0x100000001b3);
    }
}

static void ir_optimize_test_fold_return(uint64_t* digest, const AbiReturn* result)
{
    ir_optimize_test_fold(digest, result->kind);
    ir_optimize_test_fold(digest, result->flags);
    ir_optimize_test_fold(digest, result->part_bytes);
    ir_optimize_test_fold_bytes(digest, result->registers, sizeof(result->registers));
}

static void ir_optimize_test_fold_abi_call(uint64_t* digest, const AbiCall* call)
{
    ir_optimize_test_fold(digest, call->stack_bytes);
    ir_optimize_test_fold(digest, call->stack_alignment_log2);
    ir_optimize_test_fold(digest, call->integer_registers);
    ir_optimize_test_fold(digest, call->vector_registers);
    ir_optimize_test_fold_return(digest, &call->result);
}

// Every field ir_optimize_test_equal compares, in its order, a structure's fields one at a time (no padding bytes).
static void ir_optimize_test_fold_function(uint64_t* digest, const IrFunction* f)
{
    const uint64_t counts[] = {
        f->instruction_count,
        f->block_count,
        f->constant_count,
        f->extra_count,
        f->slot_count,
        f->address_count,
        f->call_count,
        f->call_type_count,
        f->parameter_count,
        f->result_type,
        f->symbol_count,
        f->vector_constant_count,
        f->label_count,
        f->abi_call_count,
        f->passed_count,
        f->parameter_passed,
        f->result_size,
        f->variadic,
    };
    for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(counts); i += 1)
    {
        ir_optimize_test_fold(digest, counts[i]);
    }
    const uint64_t n = f->instruction_count;
    ir_optimize_test_fold_bytes(digest, f->op, n);
    ir_optimize_test_fold_bytes(digest, f->type, n);
    ir_optimize_test_fold_bytes(digest, f->flags, n);
    ir_optimize_test_fold_bytes(digest, f->alignment_log2, n);
    ir_optimize_test_fold_bytes(digest, f->a, n * 4);
    ir_optimize_test_fold_bytes(digest, f->b, n * 4);
    ir_optimize_test_fold_bytes(digest, f->c, n * 4);
    ir_optimize_test_fold_bytes(digest, f->block_offsets, ((uint64_t)f->block_count + 1) * 4);
    ir_optimize_test_fold_bytes(digest, f->extra, (uint64_t)f->extra_count * 4);
    for (uint32_t k = 0; k < f->constant_count; k += 1)
    {
        ir_optimize_test_fold(digest, f->constants[k].low);
        ir_optimize_test_fold(digest, f->constants[k].high);
    }
    ir_optimize_test_fold_bytes(digest, f->vector_constants, (uint64_t)f->vector_constant_count * sizeof(IrSimdValue));
    for (uint32_t k = 0; k < f->call_count; k += 1)
    {
        const IrCall* call = &f->calls[k];
        const uint64_t fields[] = {
            call->argument_first,
            call->argument_count,
            call->type_first,
            call->parameter_count,
            call->result_type,
            call->variadic,
            call->abi,
            call->row,
            call->body,
        };
        for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(fields); i += 1)
        {
            ir_optimize_test_fold(digest, fields[i]);
        }
    }
    ir_optimize_test_fold_bytes(digest, f->labels, (uint64_t)f->label_count * 4);
    for (uint32_t k = 0; k < f->abi_call_count; k += 1)
    {
        ir_optimize_test_fold_abi_call(digest, &f->abi_calls[k].call);
        ir_optimize_test_fold(digest, f->abi_calls[k].passed);
        ir_optimize_test_fold(digest, f->abi_calls[k].result_size);
    }
    for (uint32_t k = 0; k < f->passed_count; k += 1)
    {
        const AbiLocation location = f->passed[k].location;
        ir_optimize_test_fold(digest, location.stack_offset);
        ir_optimize_test_fold_bytes(digest, location.registers, sizeof(location.registers));
        ir_optimize_test_fold(digest, location.kind);
        ir_optimize_test_fold(digest, location.flags);
        ir_optimize_test_fold(digest, f->passed[k].size);
    }
    ir_optimize_test_fold_return(digest, &f->result_abi);
    ir_optimize_test_fold_abi_call(digest, &f->incoming);
}

// Random columns for the scans' definition checks (#2924): ops weighted toward the scans' hits (conditional branches,
// loads, phis and stores), types and operands from small ranges so that keys and values repeat, and every flag bit.
#define BUSTER_IR_OPTIMIZE_TEST_SCAN_ROWS 200u

typedef struct IrOptimizeTestScan IrOptimizeTestScan;
struct IrOptimizeTestScan
{
    uint8_t op[BUSTER_IR_OPTIMIZE_TEST_SCAN_ROWS];
    uint8_t type[BUSTER_IR_OPTIMIZE_TEST_SCAN_ROWS];
    uint8_t flags[BUSTER_IR_OPTIMIZE_TEST_SCAN_ROWS];
    uint32_t a[BUSTER_IR_OPTIMIZE_TEST_SCAN_ROWS];
    uint32_t b[BUSTER_IR_OPTIMIZE_TEST_SCAN_ROWS];
    uint32_t c[BUSTER_IR_OPTIMIZE_TEST_SCAN_ROWS];
    IrFunction function;
};

static void ir_optimize_test_scan_fill(IrOptimizeTest* test, IrOptimizeTestScan* scan)
{
    static const uint8_t common[] = { IR_CBR, IR_LOAD, IR_PHI, IR_STORE, IR_ICMP, IR_TRUNC, IR_ADD, IR_CALL };
    for (uint32_t i = 0; i < BUSTER_IR_OPTIMIZE_TEST_SCAN_ROWS; i += 1)
    {
        const uint64_t r = ir_optimize_test_random(test);
        scan->op[i] = (r & 1) != 0 ? common[(r >> 1) % BUSTER_ARRAY_LENGTH(common)] : (uint8_t)((r >> 4) % IR_OP_COUNT);
        scan->type[i] = (r & 0x300) == 0 ? IR_I1 : (uint8_t)((r >> 10) % IR_TYPE_COUNT);
        scan->flags[i] = (uint8_t)(r >> 16);
        scan->a[i] = (r >> 24) % 5 == 4 ? BUSTER_IR_NONE : (uint32_t)((r >> 24) % 5);
        scan->b[i] = (r >> 32) % 5 == 4 ? BUSTER_IR_NONE : (uint32_t)((r >> 32) % 5);
        scan->c[i] = (r >> 40) % 5 == 4 ? BUSTER_IR_NONE : (uint32_t)((r >> 40) % 5);
    }
    scan->function = (IrFunction){
        .op = scan->op,
        .type = scan->type,
        .flags = scan->flags,
        .a = scan->a,
        .b = scan->b,
        .c = scan->c,
        .instruction_count = BUSTER_IR_OPTIMIZE_TEST_SCAN_ROWS,
    };
}

typedef struct IrOptimizeExecution IrOptimizeExecution;
struct IrOptimizeExecution
{
    uint64_t value;
    uint64_t effects;
    uint32_t status;
};

// The fixtures' producer defines label k's symbol as BUSTER_IR_OPTIMIZE_TEST_LABEL + k (#131's labels).
#define BUSTER_IR_OPTIMIZE_TEST_LABEL 64
#define BUSTER_IR_OPTIMIZE_TEST_SYMBOLS 16

// A read-only table a fixture's symbol names (#3298's switches of constants): a load whose address is the symbol's
// (IR_SYMBOL_ADDR's value, the symbol in the high 32 bits) plus an offset inside `size` reads `bytes`.
typedef struct IrOptimizeTestTable IrOptimizeTestTable;
struct IrOptimizeTestTable
{
    const uint8_t* bytes;
    uint64_t size;
    uint32_t symbol;
};

// Independent bounded interpreter used only by the original fixtures. It does not use optimizer opcode tables,
// use enumeration, lattice, CFG, or fold code. Integer arithmetic goes through the independent wide-C oracle. `table`,
// null for none, is a symbol's read-only bytes.
static IrOptimizeExecution ir_optimize_test_execute_table(const IrFunction* f, Arena* scratch, uint64_t parameter, uint64_t unspecified, const IrOptimizeTestTable* table)
{
    const uint64_t mark = scratch->length;
    uint64_t* values = arena_push_array(scratch, f->instruction_count, sizeof(uint64_t), _Alignof(uint64_t));
    uint64_t* phis = arena_push_array(scratch, f->instruction_count, sizeof(uint64_t), _Alignof(uint64_t));
    IrOptimizeExecution execution = { 0 };
    // Slot k's bytes are at k * 64 + 1 (IR_STACK_ADDR); SROA's roots fixture has 34 slots.
    uint8_t memory[4096] = { 0 };
    // A data symbol's bytes (#2826): symbol k below BUSTER_IR_OPTIMIZE_TEST_SYMBOLS has 32 of its own at its address,
    // k << 32 (a label's symbol, from BUSTER_IR_OPTIMIZE_TEST_LABEL, has none).
    uint8_t symbol_memory[BUSTER_IR_OPTIMIZE_TEST_SYMBOLS * 32] = { 0 };
    uint32_t block = 0;
    uint32_t predecessor = BUSTER_IR_NONE;
    bool active = f->block_count != 0 && values != 0 && phis != 0;
    if (!active)
    {
        execution.status = f->block_count == 0 ? 1 : 4;
    }
    if (active)
    {
        memset(values, 0, (uint64_t)f->instruction_count * sizeof(uint64_t));
    }
    for (uint32_t step = 0; active && step < 4096; step += 1)
    {
        const uint32_t first = f->block_offsets[block];
        const uint32_t end = f->block_offsets[(uint64_t)block + 1];
        uint32_t phi_end = first;
        while (phi_end < end && f->op[phi_end] == IR_PHI)
        {
            bool found = false;
            for (uint32_t incoming = 0; incoming < f->b[phi_end]; incoming += 1)
            {
                if (f->extra[f->a[phi_end] + incoming * 2] == predecessor)
                {
                    phis[phi_end] = values[f->extra[f->a[phi_end] + incoming * 2 + 1]];
                    found = true;
                }
            }
            if (!found)
            {
                execution.status = 4;
                active = false;
            }
            phi_end += 1;
        }
        for (uint32_t i = first; i < phi_end; i += 1)
        {
            values[i] = phis[i];
        }
        uint32_t target = BUSTER_IR_NONE;
        for (uint32_t i = phi_end; active && i < end; i += 1)
        {
            const uint32_t a = f->a[i];
            const uint32_t b = f->b[i];
            const uint32_t op = f->op[i];
            uint64_t value = 0;
            uint32_t operation = IROPT_FOLD_NONE;
            bool swap = false;
            bool folded = true;
            switch (op)
            {
                case IR_CONST: value = f->constants[a].low; break;
                case IR_PARAM: value = f->type[i] == IR_I1 ? parameter & 1 : parameter + a; break;
                case IR_UNDEF: value = unspecified; break;
                case IR_COPY: value = values[a]; break;
                case IR_SELECT: value = values[a] != 0 ? values[b] : values[f->c[i]]; break;
                case IR_ADD: operation = IROPT_FOLD_ADD; break;
                case IR_SUB: operation = IROPT_FOLD_SUB; break;
                case IR_MUL: operation = IROPT_FOLD_MUL; break;
                case IR_AND: operation = IROPT_FOLD_AND; break;
                case IR_OR: operation = IROPT_FOLD_OR; break;
                case IR_XOR: operation = IROPT_FOLD_XOR; break;
                case IR_SHL: operation = IROPT_FOLD_SHL; break;
                case IR_LSHR: operation = IROPT_FOLD_LSHR; break;
                case IR_ASHR: operation = IROPT_FOLD_ASHR; break;
                case IR_SDIV: operation = IROPT_FOLD_SDIV; break;
                case IR_UDIV: operation = IROPT_FOLD_UDIV; break;
                case IR_SREM: operation = IROPT_FOLD_SREM; break;
                case IR_UREM: operation = IROPT_FOLD_UREM; break;
                case IR_NEG: value = -values[a]; break;
                case IR_NOT: value = ~values[a]; break;
                // A floating negation's sign bit (#2842's if-conversion moves it): the IR's values are bits.
                case IR_FNEG: value = values[a] ^ (UINT64_C(1) << (ir_type_bits[f->type[i]] - 1)); break;
                case IR_TRUNC:
                case IR_ZEXT:
                case IR_BITCAST:
                case IR_INTTOPTR:
                case IR_PTRTOINT: value = values[a]; break;
                case IR_SEXT:
                {
                    const uint32_t width = ir_type_bits[f->type[a]];
                    const __int128 modulus = (__int128)1 << width;
                    const __int128 signed_value = values[a] >= modulus / 2 ? (__int128)values[a] - modulus : (__int128)values[a];
                    value = (uint64_t)signed_value;
                } break;
                case IR_SITOFP:
                case IR_UITOFP:
                {
                    const uint32_t width = ir_type_bits[f->type[a]];
                    if (width > 64 || (f->type[i] != IR_F32 && f->type[i] != IR_F64))
                    {
                        execution.status = 4;
                        folded = false;
                    }
                    else
                    {
                        const __int128 modulus = (__int128)1 << width;
                        const int64_t signed_value = (int64_t)(values[a] >= modulus / 2 ? (__int128)values[a] - modulus : (__int128)values[a]);
                        if (f->type[i] == IR_F32)
                        {
                            const float number = op == IR_SITOFP ? (float)signed_value : (float)values[a];
                            uint32_t bits = 0;
                            memcpy(&bits, &number, sizeof(bits));
                            value = bits;
                        }
                        else
                        {
                            const double number = op == IR_SITOFP ? (double)signed_value : (double)values[a];
                            memcpy(&value, &number, sizeof(value));
                        }
                    }
                } break;
                case IR_ICMP:
                {
                    switch (f->c[i])
                    {
                        case IR_EQ: operation = IROPT_FOLD_EQ; break;
                        case IR_NE: operation = IROPT_FOLD_NE; break;
                        case IR_LT: operation = IROPT_FOLD_SLT; break;
                        case IR_LE: operation = IROPT_FOLD_SLE; break;
                        case IR_GT: operation = IROPT_FOLD_SLT; swap = true; break;
                        case IR_GE: operation = IROPT_FOLD_SLE; swap = true; break;
                        case IR_ULT: operation = IROPT_FOLD_ULT; break;
                        case IR_ULE: operation = IROPT_FOLD_ULE; break;
                        case IR_UGT: operation = IROPT_FOLD_ULT; swap = true; break;
                        case IR_UGE: operation = IROPT_FOLD_ULE; swap = true; break;
                        default: folded = false; break;
                    }
                } break;
                case IR_STACK_ADDR: value = (uint64_t)a * 64 + 1; break;
                // A slot's lifetime marker reads and writes nothing (#177).
                case IR_LIFETIME: break;
                // A fence (#1059) is an effect in its place among the stores, volatile loads and calls, its order and
                // scope with it: a pass that drops one, moves one across them or changes its order changes the trace.
                case IR_FENCE: execution.effects = execution.effects * 65537 + 0xfe00 + a; break;
                // An atomic read/modify/write (#1059) is an effect of its own, its operation, operand and (a
                // compare-exchange's) desired value with it.
                case IR_ATOMIC_RMW: execution.effects = execution.effects * 65537 + 0xfd00 + values[a] * 23 + values[b] * 2 + (f->c[i] == BUSTER_IR_NONE ? 0 : values[f->c[i]] * 29) + (f->flags[i] & BUSTER_IR_RMW_OPERATION); break;
                case IR_SYMBOL_ADDR: value = (uint64_t)a << 32; break;
                case IR_ADDRESS: value = values[a] + (b == BUSTER_IR_NONE ? 0 : values[b] * f->addresses[f->c[i]].scale) + f->addresses[f->c[i]].offset; break;
                case IR_LOAD:
                case IR_STORE:
                {
                    const uint64_t address = values[a];
                    const uint32_t bytes = (ir_type_bits[op == IR_LOAD ? f->type[i] : f->type[b]] + 7) / 8;
                    const uint64_t offset = address - ((uint64_t)(table != NULL ? table->symbol : 0) << 32);
                    const bool tabled = op == IR_LOAD && table != NULL && offset < table->size && bytes <= table->size - offset;
                    for (uint32_t byte = 0; tabled && byte < bytes; byte += 1)
                    {
                        value |= (uint64_t)table->bytes[offset + byte] << (byte * 8);
                    }
                    const uint64_t symbol = address >> 32;
                    const uint64_t within = address & UINT32_MAX;
                    const bool symbolic = !tabled && symbol != 0 && symbol < BUSTER_IR_OPTIMIZE_TEST_SYMBOLS && within + bytes <= 32;
                    folded = tabled || symbolic || (address != 0 && address - 1 <= sizeof(memory) && bytes <= sizeof(memory) - (address - 1));
                    uint8_t* bank = !folded || tabled ? NULL : symbolic ? symbol_memory + symbol * 32 + within : memory + address - 1;
                    if (folded && !tabled)
                    {
                        if (op == IR_STORE)
                        {
                            for (uint32_t byte = 0; byte < bytes; byte += 1)
                            {
                                bank[byte] = values[b] >> (byte * 8);
                            }
                            execution.effects = execution.effects * 65537 + address * 17 + values[b];
                        }
                        else
                        {
                            for (uint32_t byte = 0; byte < bytes; byte += 1)
                            {
                                value |= (uint64_t)bank[byte] << (byte * 8);
                            }
                            if ((f->flags[i] & BUSTER_IR_VOLATILE) != 0)
                            {
                                execution.effects = execution.effects * 65537 + address * 19 + value;
                            }
                        }
                    }
                } break;
                case IR_CALL:
                case IR_CALL_INDIRECT:
                {
                    // A call with ABI records (#131): an aggregate argument is the address of the bytes the callee reads,
                    // and an aggregate result's bytes go where c points.
                    const IrCall call = f->calls[b];
                    const IrAbiCall* abi = call.abi != 0 ? &f->abi_calls[call.abi - 1] : 0;
                    value = op == IR_CALL ? a : values[a];
                    for (uint32_t argument = 0; folded && argument < call.argument_count; argument += 1)
                    {
                        const uint64_t argument_value = values[f->extra[call.argument_first + argument]];
                        const uint32_t size = abi != 0 ? f->passed[abi->passed + argument].size : 0;
                        folded = size == 0 || (argument_value != 0 && argument_value - 1 <= sizeof(memory) && size <= sizeof(memory) - (argument_value - 1));
                        value = value * 31 + (size == 0 ? argument_value : 0);
                        for (uint32_t byte = 0; folded && byte < size; byte += 1)
                        {
                            value = value * 31 + memory[argument_value - 1 + byte];
                        }
                    }
                    const uint32_t bytes = abi != 0 ? abi->result_size : 0;
                    const uint64_t into = bytes != 0 ? values[f->c[i]] : 0;
                    folded = folded && (bytes == 0 || (into != 0 && into - 1 <= sizeof(memory) && bytes <= sizeof(memory) - (into - 1)));
                    for (uint32_t byte = 0; folded && byte < bytes; byte += 1)
                    {
                        memory[into - 1 + byte] = (uint8_t)(value >> (byte % 8 * 8));
                    }
                    execution.effects = execution.effects * 65537 + value;
                } break;
                case IR_BR: target = a; break;
                case IR_CBR: target = values[a] != 0 ? b : f->c[i]; break;
                case IR_SWITCH:
                {
                    target = f->extra[b];
                    for (uint32_t entry = 0; entry < f->c[i]; entry += 1)
                    {
                        if (values[a] == f->constants[f->extra[b + 1 + entry * 2]].low)
                        {
                            target = f->extra[b + 2 + entry * 2];
                        }
                    }
                } break;
                case IR_BR_INDIRECT:
                {
                    // To the label whose symbol's address the operand holds, or nowhere (status 4).
                    const uint64_t label = (values[a] >> 32) - BUSTER_IR_OPTIMIZE_TEST_LABEL;
                    target = (values[a] & UINT32_MAX) == 0 && label < f->label_count ? f->labels[label] : BUSTER_IR_NONE;
                } break;
                case IR_RET:
                {
                    execution.value = a == BUSTER_IR_NONE ? 0 : values[a];
                    execution.status = 1;
                    active = false;
                } break;
                case IR_UNREACHABLE: folded = false; break;
                default: execution.status = 4; folded = false; break;
            }
            if (operation != IROPT_FOLD_NONE)
            {
                folded = ir_optimize_test_fold_oracle(operation, ir_type_bits[f->type[a]], values[swap ? b : a], values[swap ? a : b], &value);
            }
            if (!folded)
            {
                execution.status = execution.status == 4 ? 4 : 2;
                active = false;
            }
            if (f->type[i] != IR_VOID && ir_type_bits[f->type[i]] <= 64)
            {
                values[i] = value & (UINT64_MAX >> (64 - ir_type_bits[f->type[i]]));
            }
        }
        if (active)
        {
            if (target >= f->block_count)
            {
                execution.status = 4;
                active = false;
            }
            else
            {
                predecessor = block;
                block = target;
            }
        }
    }
    if (active)
    {
        execution.status = 3;
    }
    arena_pop_to(scratch, mark);
    return execution;
}

static IrOptimizeExecution ir_optimize_test_execute(const IrFunction* f, Arena* scratch, uint64_t parameter, uint64_t unspecified)
{
    return ir_optimize_test_execute_table(f, scratch, parameter, unspecified, NULL);
}

static void ir_optimize_test_compare(IrOptimizeTest* test, const IrFunction* f, Arena* output, Arena* scratch, uint32_t passes)
{
    const uint64_t om = output->length;
    const uint64_t tm = scratch->length;
    IrOptimizeOptions options = ir_optimize_options();
    options.passes = passes;
    IrOptimizeResult result = { 0 };
    const IrCheck check = ir_optimize(f, output, scratch, options, &result);
    if (check.error != IR_OK && test->failures < 8)
    {
        fprintf(stderr, "ir-optimize: error=%u at=%u detail=%u passes=%u\n", check.error, check.instruction, check.detail, passes);
    }
    ir_optimize_test_expect(test, check.error == IR_OK, "optimizers accept constructed SSA");
    ir_optimize_test_expect(test, scratch->length == tm, "optimization restores scratch");
    if (check.error == IR_OK)
    {
        for (uint32_t trial = 0; trial < 9; trial += 1)
        {
            const uint64_t parameter = trial == 8 ? UINT64_MAX : trial;
            const IrOptimizeExecution before = ir_optimize_test_execute(f, scratch, parameter, trial & 1);
            const IrOptimizeExecution after = ir_optimize_test_execute(&result.function, scratch, parameter, trial & 1);
            ir_optimize_test_expect(test, before.status != 4 && before.status == after.status && before.effects == after.effects && (before.status != 1 || before.value == after.value), "independent execution, effects and faults preserved");
        }
        ir_optimize_test_fold_function(&test->optimize_digest, &result.function);
        const uint64_t counts[] = { result.folded, result.removed_instructions, result.removed_blocks, result.merged_blocks, result.forwarded_loads };
        for (uint32_t k = 0; k < BUSTER_ARRAY_LENGTH(counts); k += 1)
        {
            ir_optimize_test_fold(&test->optimize_digest, counts[k]);
        }
    }
    arena_pop_to(output, om);
}

static bool ir_optimize_test_diamond(Arena* arena, IrFunction* f, uint32_t kind)
{
    const IrSizes sizes = {
        .instruction_count = 11,
        .block_count = 4,
        .constant_count = 3,
        .extra_count = 4,
        .parameter_count = 1,
    };
    const bool created = ir_create(arena, &sizes, f) == IR_OK;
    if (created)
    {
        f->parameter_types[0] = IR_I1;
        f->result_type = IR_I64;
        f->constants[0].low = 7;
        f->constants[1].low = 9;
        f->constants[2].low = kind & 1;
        f->block_offsets[1] = 4;
        f->block_offsets[2] = 6;
        f->block_offsets[3] = 8;
        f->block_offsets[4] = 11;
        ir_optimize_test_instruction(f, 0, kind < 2 ? IR_CONST : kind == 2 ? IR_PARAM : IR_UNDEF, IR_I1, kind < 2 ? 2 : kind == 2 ? 0 : BUSTER_IR_NONE, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_optimize_test_instruction(f, 1, IR_CONST, IR_I64, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_optimize_test_instruction(f, 2, IR_CONST, IR_I64, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_optimize_test_instruction(f, 3, IR_CBR, IR_VOID, 0, 1, 2);
        ir_optimize_test_instruction(f, 4, IR_ADD, IR_I64, 1, 1, BUSTER_IR_NONE);
        ir_optimize_test_instruction(f, 5, IR_BR, IR_VOID, 3, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_optimize_test_instruction(f, 6, IR_MUL, IR_I64, 2, 2, BUSTER_IR_NONE);
        ir_optimize_test_instruction(f, 7, IR_BR, IR_VOID, 3, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_optimize_test_instruction(f, 8, IR_PHI, IR_I64, 0, 2, BUSTER_IR_NONE);
        ir_optimize_test_instruction(f, 9, IR_ADD, IR_I64, 8, 1, BUSTER_IR_NONE);
        ir_optimize_test_instruction(f, 10, IR_RET, IR_VOID, 9, BUSTER_IR_NONE, BUSTER_IR_NONE);
        f->extra[0] = 1;
        f->extra[1] = 4;
        f->extra[2] = 2;
        f->extra[3] = 6;
    }
    return created;
}

static bool ir_optimize_test_loop(Arena* arena, IrFunction* f)
{
    const IrSizes sizes = {
        .instruction_count = 14,
        .block_count = 4,
        .constant_count = 3,
        .extra_count = 8,
    };
    const bool created = ir_create(arena, &sizes, f) == IR_OK;
    if (created)
    {
        f->result_type = IR_I64;
        f->constants[0].low = 0;
        f->constants[1].low = 1;
        f->constants[2].low = 5;
        f->block_offsets[1] = 4;
        f->block_offsets[2] = 8;
        f->block_offsets[3] = 13;
        f->block_offsets[4] = 14;
        ir_optimize_test_instruction(f, 0, IR_CONST, IR_I64, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_optimize_test_instruction(f, 1, IR_CONST, IR_I64, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_optimize_test_instruction(f, 2, IR_CONST, IR_I64, 2, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_optimize_test_instruction(f, 3, IR_BR, IR_VOID, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_optimize_test_instruction(f, 4, IR_PHI, IR_I64, 0, 2, BUSTER_IR_NONE);
        ir_optimize_test_instruction(f, 5, IR_PHI, IR_I64, 4, 2, BUSTER_IR_NONE);
        ir_optimize_test_instruction(f, 6, IR_ICMP, IR_I1, 4, 2, IR_ULT);
        ir_optimize_test_instruction(f, 7, IR_CBR, IR_VOID, 6, 2, 3);
        ir_optimize_test_instruction(f, 8, IR_ADD, IR_I64, 4, 1, BUSTER_IR_NONE);
        ir_optimize_test_instruction(f, 9, IR_MUL, IR_I64, 5, 1, BUSTER_IR_NONE);
        ir_optimize_test_instruction(f, 10, IR_ADD, IR_I64, 5, 5, BUSTER_IR_NONE);
        ir_optimize_test_instruction(f, 11, IR_XOR, IR_I64, 10, 10, BUSTER_IR_NONE);
        ir_optimize_test_instruction(f, 12, IR_BR, IR_VOID, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_optimize_test_instruction(f, 13, IR_RET, IR_VOID, 4, BUSTER_IR_NONE, BUSTER_IR_NONE);
        const uint32_t incoming[] = { 0, 0, 2, 8, 0, 2, 2, 9 };
        memcpy(f->extra, incoming, sizeof(incoming));
    }
    return created;
}

static bool ir_optimize_test_random_dag(Arena* arena, IrFunction* f, IrOptimizeTest* test, uint32_t length)
{
    const IrSizes sizes = {
        .instruction_count = length + 4,
        .block_count = 1,
        .constant_count = 2,
        .parameter_count = 1,
    };
    const bool created = ir_create(arena, &sizes, f) == IR_OK;
    if (created)
    {
        f->result_type = IR_I64;
        f->parameter_types[0] = IR_I64;
        f->constants[0].low = ir_optimize_test_random(test);
        f->constants[1].low = ir_optimize_test_random(test);
        f->block_offsets[1] = f->instruction_count;
        ir_optimize_test_instruction(f, 0, IR_PARAM, IR_I64, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_optimize_test_instruction(f, 1, IR_CONST, IR_I64, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_optimize_test_instruction(f, 2, IR_CONST, IR_I64, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
        static const uint8_t operations[] = { IR_ADD, IR_SUB, IR_MUL, IR_AND, IR_OR, IR_XOR };
        for (uint32_t i = 3; i + 1 < f->instruction_count; i += 1)
        {
            const uint8_t op = operations[ir_optimize_test_random(test) % 6];
            const uint32_t a = ir_optimize_test_random(test) % i;
            const uint32_t b = ir_optimize_test_random(test) % i;
            ir_optimize_test_instruction(f, i, op, IR_I64, a, b, BUSTER_IR_NONE);
        }
        ir_optimize_test_instruction(f, f->instruction_count - 1, IR_RET, IR_VOID, f->instruction_count - 2, BUSTER_IR_NONE, BUSTER_IR_NONE);
    }
    return created;
}

static bool ir_optimize_test_effects(Arena* arena, IrFunction* f, bool fault)
{
    const IrSizes sizes = {
        .instruction_count = 9,
        .block_count = 1,
        .constant_count = 2,
        .slot_count = 1,
        .call_count = 1,
        .call_type_count = 1,
        .extra_count = 1,
    };
    const bool created = ir_create(arena, &sizes, f) == IR_OK;
    if (created)
    {
        f->result_type = IR_I64;
        f->constants[0].low = fault ? 0 : 1;
        f->constants[1].low = 42;
        f->block_offsets[1] = 9;
        f->slots[0].size = 8;
        f->slots[0].alignment = 8;
        f->slots[0].type = IR_I64;
        f->calls[0].result_type = IR_I64;
        f->calls[0].argument_count = 1;
        f->calls[0].parameter_count = 1;
        f->call_types[0] = IR_I64;
        f->extra[0] = 1;
        ir_optimize_test_instruction(f, 0, IR_CONST, IR_I64, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_optimize_test_instruction(f, 1, IR_CONST, IR_I64, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_optimize_test_instruction(f, 2, IR_STACK_ADDR, IR_PTR, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_optimize_test_instruction(f, 3, IR_STORE, IR_VOID, 2, 1, BUSTER_IR_NONE);
        ir_optimize_test_instruction(f, 4, IR_LOAD, IR_I64, 2, BUSTER_IR_NONE, BUSTER_IR_NONE);
        f->flags[3] = BUSTER_IR_VOLATILE;
        f->flags[4] = BUSTER_IR_VOLATILE;
        ir_optimize_test_instruction(f, 5, IR_UDIV, IR_I64, 1, 0, BUSTER_IR_NONE);
        ir_optimize_test_instruction(f, 6, IR_CALL, IR_I64, 1, 0, BUSTER_IR_NONE);
        ir_optimize_test_instruction(f, 7, IR_ADD, IR_I64, 1, 1, BUSTER_IR_NONE);
        ir_optimize_test_instruction(f, 8, IR_RET, IR_VOID, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
    }
    return created;
}

static bool ir_optimize_test_switch(Arena* arena, IrFunction* f, bool constant)
{
    const IrSizes sizes = {
        .instruction_count = 8,
        .block_count = 4,
        .constant_count = 4,
        .extra_count = 9,
        .parameter_count = 1,
    };
    const bool created = ir_create(arena, &sizes, f) == IR_OK;
    if (created)
    {
        f->result_type = IR_I64;
        f->parameter_types[0] = IR_I64;
        f->constants[0].low = 0;
        f->constants[1].low = 1;
        f->constants[2].low = 13;
        f->constants[3].low = 15;
        for (uint32_t block = 0; block <= 4; block += 1)
        {
            f->block_offsets[block] = block * 2;
        }
        ir_optimize_test_instruction(f, 0, constant ? IR_CONST : IR_PARAM, IR_I64, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_optimize_test_instruction(f, 1, IR_SWITCH, IR_VOID, 0, 0, 2);
        ir_optimize_test_instruction(f, 2, IR_CONST, IR_I64, 2, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_optimize_test_instruction(f, 3, IR_BR, IR_VOID, 3, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_optimize_test_instruction(f, 4, IR_CONST, IR_I64, 3, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_optimize_test_instruction(f, 5, IR_BR, IR_VOID, 3, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_optimize_test_instruction(f, 6, IR_PHI, IR_I64, 5, 2, BUSTER_IR_NONE);
        ir_optimize_test_instruction(f, 7, IR_RET, IR_VOID, 6, BUSTER_IR_NONE, BUSTER_IR_NONE);
        const uint32_t extra[] = { 2, 0, 1, 1, 2, 1, 2, 2, 4 };
        memcpy(f->extra, extra, sizeof(extra));
    }
    return created;
}

static bool ir_optimize_test_jumps(Arena* arena, IrFunction* f, uint32_t blocks, bool cycle)
{
    const IrSizes sizes = {
        .instruction_count = (uint64_t)blocks + 1,
        .block_count = blocks,
        .constant_count = 1,
    };
    const bool created = ir_create(arena, &sizes, f) == IR_OK;
    if (created)
    {
        f->result_type = cycle ? IR_VOID : IR_I64;
        f->constants[0].low = 17;
        ir_optimize_test_instruction(f, 0, IR_CONST, IR_I64, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        for (uint32_t block = 0; block < blocks; block += 1)
        {
            f->block_offsets[(uint64_t)block + 1] = block + 2;
            const bool last = block + 1 == blocks;
            const uint32_t target = last ? blocks / 2 : block + 1;
            ir_optimize_test_instruction(f, block + 1, last && !cycle ? IR_RET : IR_BR, IR_VOID, last && !cycle ? 0 : target, BUSTER_IR_NONE, BUSTER_IR_NONE);
        }
    }
    return created;
}

// #1729's joins: a `?:` chain of `arms` tests of the parameter, each arm's value and the default's meeting at one
// join's phi, as long chains and nested ifs lower. Blocks 0 to arms - 1 test, arms to 2 * arms are the arms (the last
// the default) and 2 * arms + 1 is the join. Kind 0's arms are distinct constants (the phi goes overdefined at its
// second), kind 1's the parameter's sums (the nested ifs' `a += i`), kind 2's one constant (which the phi keeps).
static bool ir_optimize_test_chain(Arena* arena, IrFunction* f, uint32_t arms, uint32_t kind)
{
    const IrSizes sizes = {
        .instruction_count = 5 * (uint64_t)arms + 5,
        .block_count = 2 * (uint64_t)arms + 2,
        .constant_count = 2 * (uint64_t)arms + 1,
        .extra_count = 2 * ((uint64_t)arms + 1),
        .parameter_count = 1,
    };
    const bool created = arms != 0 && ir_create(arena, &sizes, f) == IR_OK;
    if (created)
    {
        f->result_type = IR_I64;
        f->parameter_types[0] = IR_I64;
        ir_optimize_test_instruction(f, 0, IR_PARAM, IR_I64, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        uint32_t at = 1;
        for (uint32_t test = 0; test < arms; test += 1)
        {
            f->block_offsets[test] = test == 0 ? 0 : at;
            f->constants[test].low = test;
            ir_optimize_test_instruction(f, at, IR_CONST, IR_I64, test, BUSTER_IR_NONE, BUSTER_IR_NONE);
            ir_optimize_test_instruction(f, at + 1, IR_ICMP, IR_I1, 0, at, IR_EQ);
            ir_optimize_test_instruction(f, at + 2, IR_CBR, IR_VOID, at + 1, arms + test, test + 1 == arms ? 2 * arms : test + 1);
            at += 3;
        }
        for (uint32_t arm = 0; arm <= arms; arm += 1)
        {
            f->block_offsets[arms + arm] = at;
            f->constants[arms + arm].low = kind == 2 ? 7 : 2 * (uint64_t)arm + 1;
            if (kind == 1)
            {
                ir_optimize_test_instruction(f, at, IR_ADD, IR_I64, 0, 0, BUSTER_IR_NONE);
            }
            else
            {
                ir_optimize_test_instruction(f, at, IR_CONST, IR_I64, arms + arm, BUSTER_IR_NONE, BUSTER_IR_NONE);
            }
            ir_optimize_test_instruction(f, at + 1, IR_BR, IR_VOID, 2 * arms + 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
            f->extra[arm * 2] = arms + arm;
            f->extra[arm * 2 + 1] = at;
            at += 2;
        }
        f->block_offsets[2 * arms + 1] = at;
        f->block_offsets[2 * arms + 2] = at + 2;
        ir_optimize_test_instruction(f, at, IR_PHI, IR_I64, 0, arms + 1, BUSTER_IR_NONE);
        ir_optimize_test_instruction(f, at + 1, IR_RET, IR_VOID, at, BUSTER_IR_NONE, BUSTER_IR_NONE);
    }
    return created;
}

// A phi's visits met every incoming value, each found by scanning its predecessor's successors, so a join of n arms
// cost n per visit and was visited about n times (#1729). Each kind's chains run through both twins against the
// independent executor; a long chain bounds the incoming values examined on both paths to a few per arm, and kind 2's
// phi must still fold to its constant.
static void ir_optimize_test_joins(IrOptimizeTest* test, Arena* input, Arena* vector, Arena* scalar, Arena* scratch)
{
    for (uint32_t kind = 0; kind < 3; kind += 1)
    {
        for (uint32_t arms = 1; arms <= 21; arms += 4)
        {
            IrFunction function = { 0 };
            const bool created = ir_optimize_test_chain(input, &function, arms, kind);
            ir_optimize_test_expect(test, created && ir_verify(&function, scratch, 0).error == IR_OK, "join chain fixture verifies");
            // The three passes' masks, each also with the merges (#139).
            for (uint32_t passes = 0; created && passes < 16; passes += 1)
            {
                ir_optimize_test_compare(test, &function, vector, scratch, (passes & 7) | ((passes & 8) != 0 ? BUSTER_IR_OPTIMIZE_MERGE : 0));
            }
            arena_pop_to(input, 0);
        }
        const uint32_t arms = 4096;
        IrFunction function = { 0 };
        const bool created = ir_optimize_test_chain(input, &function, arms, kind);
        ir_optimize_test_expect(test, created, "long join chain fixture allocation");
        if (created)
        {
            const uint64_t mark = vector->length;
            const IrOptimizeOptions options = ir_optimize_options();
            IrOptimizeResult result = { 0 };
            const IrCheck check = ir_optimize(&function, vector, scratch, options, &result);
            ir_optimize_test_expect(test, check.error == IR_OK, "long join chain optimizes");
            if (check.error == IR_OK)
            {
                ir_optimize_test_expect(test, result.sccp_phi_incoming <= 4 * ((uint64_t)arms + 1), "a join's phi examines its incoming values a bounded number of times");
            }
            if (check.error == IR_OK && kind == 2)
            {
                const IrFunction* g = &result.function;
                const uint32_t ret = g->instruction_count - 1;
                const bool folded = g->op[ret] == IR_RET && g->op[g->a[ret]] == IR_CONST && g->constants[g->a[g->a[ret]]].low == 7;
                ir_optimize_test_expect(test, folded, "a join of one constant still folds to it");
            }
            arena_pop_to(vector, mark);
        }
        arena_pop_to(input, 0);
    }
}

static void ir_optimize_test_threading(IrOptimizeTest* test, Arena* scratch)
{
    uint32_t direct[129];
    uint32_t targets[129];
    const uint64_t mark = scratch->length;
    for (uint32_t count = 0; count <= 129; count += 1)
    {
        for (uint32_t trial = 0; trial < 8; trial += 1)
        {
            for (uint32_t i = 0; i < count; i += 1)
            {
                direct[i] = trial == 0 ? (i + 1) % count : trial == 1 ? count - 1 : ir_optimize_test_random(test) % count;
            }
            const bool threaded = ir_optimize_thread_targets(scratch, direct, count, targets);
            ir_optimize_test_expect(test, threaded && scratch->length == mark, "functional CFG targets restore scratch");
            for (uint32_t i = 0; i < count; i += 1)
            {
                uint32_t node = i;
                for (uint32_t hop = 0; hop < count; hop += 1)
                {
                    node = direct[node];
                }
                uint32_t minimum = node;
                for (uint32_t hop = 0; hop < count; hop += 1)
                {
                    node = direct[node];
                    minimum = node < minimum ? node : minimum;
                }
                ir_optimize_test_expect(test, targets[i] == minimum, "jump threading versus independent orbit traversal");
            }
        }
    }
}

static void ir_optimize_test_limits(IrOptimizeTest* test, Arena* input, Arena* output, Arena* scratch)
{
    IrFunction f = { 0 };
    bool created = ir_optimize_test_diamond(input, &f, 2);
    ir_optimize_test_expect(test, created, "limit fixture allocation");
    if (created)
    {
        const uint64_t om = output->length;
        const uint64_t sm = scratch->length;
        IrOptimizeResult result = { .folded = 139 };
        const IrOptimizeResult saved = result;
        IrOptimizeOptions options = ir_optimize_options();
        f.a[4] = 6;
        const IrCheck bad_ssa = ir_optimize(&f, output, scratch, options, &result);
        ir_optimize_test_expect(test, bad_ssa.error == IR_ERROR_DOMINANCE && output->length == om && scratch->length == sm && memcmp(&result, &saved, sizeof(result)) == 0, "nondominating input rejected transactionally");
        f.a[4] = 1;
        Arena tiny = *output;
        tiny.capacity = tiny.length;
        const IrCheck no_memory = ir_optimize(&f, &tiny, scratch, options, &result);
        ir_optimize_test_expect(test, no_memory.error == IR_ERROR_MEMORY && tiny.length == om && scratch->length == sm && memcmp(&result, &saved, sizeof(result)) == 0, "allocation failure preserves output and result");
        options.passes = UINT32_MAX;
        const IrCheck invalid = ir_optimize(&f, output, scratch, options, &result);
        ir_optimize_test_expect(test, invalid.error == IR_ERROR_METADATA && output->length == om && scratch->length == sm && memcmp(&result, &saved, sizeof(result)) == 0, "invalid options rejected transactionally");
    }
    arena_pop_to(input, 0);
    const IrSizes sizes = {
        .instruction_count = 4,
        .block_count = 1,
        .constant_count = 2,
    };
    created = ir_create(input, &sizes, &f) == IR_OK;
    ir_optimize_test_expect(test, created, "wide constant fixture allocation");
    if (created)
    {
        f.result_type = IR_I128;
        f.block_offsets[1] = 4;
        f.constants[0].low = 1;
        f.constants[0].high = 1;
        f.constants[1] = f.constants[0];
        ir_optimize_test_instruction(&f, 0, IR_CONST, IR_I128, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_optimize_test_instruction(&f, 1, IR_CONST, IR_I128, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_optimize_test_instruction(&f, 2, IR_MUL, IR_I128, 0, 1, BUSTER_IR_NONE);
        ir_optimize_test_instruction(&f, 3, IR_RET, IR_VOID, 2, BUSTER_IR_NONE, BUSTER_IR_NONE);
        IrOptimizeResult result = { 0 };
        const IrCheck check = ir_optimize(&f, output, scratch, ir_optimize_options(), &result);
        const bool folded = check.error == IR_OK && result.function.instruction_count == 2 && result.function.op[0] == IR_CONST;
        ir_optimize_test_expect(test, folded && result.function.constants[result.function.a[0]].low == 1 && result.function.constants[result.function.a[0]].high == 2, "i128 multiplication has independently known cross-limb result");
        arena_pop_to(output, 0);
        f.result_type = IR_I8;
        f.type[0] = IR_I8;
        f.type[1] = IR_I64;
        f.type[2] = IR_I8;
        f.op[2] = IR_SHL;
        f.constants[0] = (IrConstant){ .low = 128 };
        f.constants[1] = (IrConstant){ .low = 256 };
        ir_optimize_test_compare(test, &f, output, scratch, 7);
    }
    arena_pop_to(input, 0);
}

static void ir_optimize_test_entry_phi(IrOptimizeTest* test, Arena* input, Arena* output, Arena* scratch)
{
    const IrSizes sizes = { .instruction_count = 4, .block_count = 2, .constant_count = 1, .extra_count = 2 };
    IrFunction f = { 0 };
    const bool created = ir_create(input, &sizes, &f) == IR_OK;
    ir_optimize_test_expect(test, created, "entry phi fixture allocation");
    if (created)
    {
        f.result_type = IR_I64;
        f.block_offsets[1] = 2;
        f.block_offsets[2] = 4;
        f.constants[0].low = 7;
        f.extra[0] = 1;
        f.extra[1] = 2;
        ir_optimize_test_instruction(&f, 0, IR_PHI, IR_I64, 0, 1, BUSTER_IR_NONE);
        ir_optimize_test_instruction(&f, 1, IR_RET, IR_VOID, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_optimize_test_instruction(&f, 2, IR_CONST, IR_I64, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_optimize_test_instruction(&f, 3, IR_BR, IR_VOID, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        const IrCheck verified = ir_verify(&f, scratch, 0);
        ir_optimize_test_expect(test, verified.error == IR_ERROR_PHI && verified.instruction == 0, "shared IR rejects phi with unreachable entry predecessor");
        for (uint32_t passes = 0; passes < 32; passes += 1)
        {
            const uint64_t om = output->length;
            const uint64_t sm = scratch->length;
            IrOptimizeOptions options = ir_optimize_options();
            options.passes = passes;
            IrOptimizeResult result = { .folded = 139 };
            const IrOptimizeResult saved = result;
            const IrCheck check = ir_optimize(&f, output, scratch, options, &result);
            ir_optimize_test_expect(test, check.error == IR_ERROR_PHI && check.instruction == 0 && output->length == om && scratch->length == sm && memcmp(&result, &saved, sizeof(result)) == 0, "entry phi explicitly refused without output mutation for every pass mask");
            ir_optimize_test_expect(test, f.op[0] == IR_PHI && f.b[0] == 1 && f.extra[0] == 1 && f.extra[1] == 2, "entry phi input remains intact");
        }
    }
    arena_pop_to(input, 0);
}

// #131's labels through the CFG cleanup (#783), each with a br_indirect that picks label 0 for an odd parameter: kind 0
// threads label 0's block, a jump alone, to its target (the label moves there), kind 1 removes a block that no label or
// edge reaches beside the live br_indirect (every label keeps its block), and kind 2 removes the function's only
// br_indirect, in a block a constant branch leaves dead, with its labels' blocks (the labels then have none).
static bool ir_optimize_test_labels(Arena* arena, IrFunction* f, uint32_t kind)
{
    const uint32_t blocks = kind == 2 ? 5 : 4;
    const IrSizes sizes = {
        .instruction_count = kind == 0 ? 10 : kind == 1 ? 11 : 13,
        .block_count = blocks,
        .constant_count = 4,
        .parameter_count = 1,
        .label_count = 2,
    };
    const bool created = ir_create(arena, &sizes, f) == IR_OK;
    if (created)
    {
        f->result_type = IR_I64;
        f->parameter_types[0] = IR_I1;
        f->symbol_count = 128;
        f->constants[0].low = 10;
        f->constants[1].low = 20;
        f->constants[2].low = 30;
        f->constants[3].low = 1;
        ir_optimize_test_instruction(f, 0, IR_PARAM, IR_I1, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        // The selecting block: b0, or for kind 2 b2, behind b0's constant branch to b1.
        uint32_t first = 1;
        if (kind == 2)
        {
            ir_optimize_test_instruction(f, 1, IR_CONST, IR_I1, 3, BUSTER_IR_NONE, BUSTER_IR_NONE);
            ir_optimize_test_instruction(f, 2, IR_CBR, IR_VOID, 1, 1, 2);
            ir_optimize_test_instruction(f, 3, IR_CONST, IR_I64, 2, BUSTER_IR_NONE, BUSTER_IR_NONE);
            ir_optimize_test_instruction(f, 4, IR_RET, IR_VOID, 3, BUSTER_IR_NONE, BUSTER_IR_NONE);
            f->block_offsets[1] = 3;
            f->block_offsets[2] = 5;
            first = 5;
        }
        ir_optimize_test_instruction(f, first, IR_SYMBOL_ADDR, IR_PTR, BUSTER_IR_OPTIMIZE_TEST_LABEL, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_optimize_test_instruction(f, first + 1, IR_SYMBOL_ADDR, IR_PTR, BUSTER_IR_OPTIMIZE_TEST_LABEL + 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_optimize_test_instruction(f, first + 2, IR_SELECT, IR_PTR, 0, first, first + 1);
        ir_optimize_test_instruction(f, first + 3, IR_BR_INDIRECT, IR_VOID, first + 2, BUSTER_IR_NONE, BUSTER_IR_NONE);
        uint32_t next = first + 4;
        uint32_t block = kind == 2 ? 3 : 2;
        if (kind != 2)
        {
            // b1: label 0's jump alone, to b3 (kind 0), or a block with no label and no edge (kind 1).
            f->block_offsets[1] = next;
            if (kind == 0)
            {
                ir_optimize_test_instruction(f, next, IR_BR, IR_VOID, 3, BUSTER_IR_NONE, BUSTER_IR_NONE);
                next += 1;
            }
            else
            {
                ir_optimize_test_instruction(f, next, IR_CONST, IR_I64, 2, BUSTER_IR_NONE, BUSTER_IR_NONE);
                ir_optimize_test_instruction(f, next + 1, IR_RET, IR_VOID, next, BUSTER_IR_NONE, BUSTER_IR_NONE);
                next += 2;
            }
        }
        // Two returning blocks: 20 then 10 (kind 0: label 1's, then label 0's jump's target), or 10 then 20 (label 0's,
        // then label 1's).
        for (uint32_t r = 0; r < 2; r += 1)
        {
            f->block_offsets[block + r] = next;
            ir_optimize_test_instruction(f, next, IR_CONST, IR_I64, kind == 0 ? 1 - r : r, BUSTER_IR_NONE, BUSTER_IR_NONE);
            ir_optimize_test_instruction(f, next + 1, IR_RET, IR_VOID, next, BUSTER_IR_NONE, BUSTER_IR_NONE);
            next += 2;
        }
        f->block_offsets[blocks] = next;
        f->labels[0] = kind == 0 ? 1 : block;
        f->labels[1] = kind == 0 ? 2 : block + 1;
    }
    return created;
}

// An aggregate call (#131's ABI records) whose result's destination follows a dead instruction (#783): DCE renumbers the
// destination, which the call's c must follow, and its old number becomes the argument's slot. It passes 16 bytes on
// the stack and the parameter, and returns 16 bytes in registers.
static bool ir_optimize_test_aggregate_call(Arena* arena, IrFunction* f)
{
    const IrSizes sizes = {
        .instruction_count = 8,
        .block_count = 1,
        .extra_count = 2,
        .slot_count = 2,
        .call_count = 1,
        .call_type_count = 2,
        .parameter_count = 1,
        .abi_call_count = 1,
        .passed_count = 2,
    };
    const bool created = ir_create(arena, &sizes, f) == IR_OK;
    if (created)
    {
        f->result_type = IR_I64;
        f->parameter_types[0] = IR_I64;
        f->symbol_count = 128;
        f->block_offsets[1] = 8;
        for (uint32_t slot = 0; slot < 2; slot += 1)
        {
            f->slots[slot] = (IrSlot){
                .size = 16,
                .alignment = 8,
                .type = IR_VOID,
                .flags = BUSTER_IR_SLOT_ADDRESS_TAKEN,
            };
        }
        f->extra[0] = 3;
        f->extra[1] = 0;
        f->call_types[0] = IR_PTR;
        f->call_types[1] = IR_I64;
        f->calls[0] = (IrCall){
            .argument_count = 2,
            .parameter_count = 2,
            .result_type = IR_VOID,
            .abi = 1,
        };
        f->abi_calls[0] = (IrAbiCall){
            .call = {
                .stack_bytes = 16,
                .stack_alignment_log2 = 4,
                .integer_registers = 1,
                .result = {
                    .kind = BUSTER_ABI_RESULT_REGISTERS,
                    .part_bytes = 8,
                    .registers = {
                        BUSTER_ABI_RAX,
                        BUSTER_ABI_RDX,
                        BUSTER_ABI_REGISTER_NONE,
                        BUSTER_ABI_REGISTER_NONE,
                    },
                },
            },
            .result_size = 16,
        };
        f->passed[0] = (IrPassed){
            .location = {
                .registers = {
                    BUSTER_ABI_REGISTER_NONE,
                    BUSTER_ABI_REGISTER_NONE,
                },
                .kind = BUSTER_ABI_LOCATION_STACK,
            },
            .size = 16,
        };
        f->passed[1] = (IrPassed){
            .location = {
                .registers = {
                    BUSTER_ABI_RDI,
                    BUSTER_ABI_REGISTER_NONE,
                },
                .kind = BUSTER_ABI_LOCATION_REGISTERS,
            },
        };
        ir_optimize_test_instruction(f, 0, IR_PARAM, IR_I64, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_optimize_test_instruction(f, 1, IR_NEG, IR_I64, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_optimize_test_instruction(f, 2, IR_STACK_ADDR, IR_PTR, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_optimize_test_instruction(f, 3, IR_STACK_ADDR, IR_PTR, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_optimize_test_instruction(f, 4, IR_STORE, IR_VOID, 3, 0, BUSTER_IR_NONE);
        ir_optimize_test_instruction(f, 5, IR_CALL, IR_VOID, 50, 0, 2);
        ir_optimize_test_instruction(f, 6, IR_LOAD, IR_I64, 2, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_optimize_test_instruction(f, 7, IR_RET, IR_VOID, 6, BUSTER_IR_NONE, BUSTER_IR_NONE);
    }
    return created;
}

// #783: the labels' and the aggregate call's fixtures through every pass mask, then optimized by every pass on both
// paths, with each label's block and the call's destination as the test works them out.
static void ir_optimize_test_records(IrOptimizeTest* test, Arena* input, Arena* vector, Arena* scalar, Arena* scratch)
{
    for (uint32_t kind = 0; kind < 4; kind += 1)
    {
        IrFunction f = { 0 };
        const bool created = kind < 3 ? ir_optimize_test_labels(input, &f, kind) : ir_optimize_test_aggregate_call(input, &f);
        ir_optimize_test_expect(test, created && ir_verify(&f, scratch, 0).error == IR_OK, "labels and ABI records fixtures verify");
        for (uint32_t passes = 0; created && passes < 64; passes += 1)
        {
            ir_optimize_test_compare(test, &f, vector, scratch, passes);
        }
        if (created)
        {
            const uint64_t mark = vector->length;
            IrOptimizeOptions options = ir_optimize_options();
            IrOptimizeResult result = { 0 };
            const IrCheck check = ir_optimize(&f, vector, scratch, options, &result);
            const IrFunction* out = &result.function;
            bool expected = check.error == IR_OK;
            if (expected && kind == 0)
            {
                // b1 is threaded to b3: b0, b2 and b3 are blocks 0 to 2, and label 0 is b3's.
                expected = out->block_count == 3 && out->label_count == 2 && out->labels[0] == 2 && out->labels[1] == 1;
            }
            else if (expected && kind == 1)
            {
                expected = out->block_count == 3 && out->label_count == 2 && out->labels[0] == 1 && out->labels[1] == 2;
            }
            else if (expected && kind == 2)
            {
                bool indirect = false;
                for (uint32_t i = 0; i < out->instruction_count; i += 1)
                {
                    indirect |= out->op[i] == IR_BR_INDIRECT;
                }
                expected = !indirect && out->block_count == 2 && out->label_count == 2 && out->labels[0] == BUSTER_IR_NONE && out->labels[1] == BUSTER_IR_NONE;
            }
            else if (expected)
            {
                // The neg is gone: the call writes where the first stack_addr's new value points, with the input's
                // records.
                const uint32_t call = 4;
                expected = out->instruction_count == 7 && out->op[call] == IR_CALL && out->c[call] == 1 && out->op[1] == IR_STACK_ADDR && out->a[1] == 0 && out->calls[out->b[call]].abi == 1 && out->abi_call_count == 1 &&
                           memcmp(out->abi_calls, f.abi_calls, sizeof(IrAbiCall)) == 0 && out->passed_count == 2 && memcmp(out->passed, f.passed, 2 * sizeof(IrPassed)) == 0;
            }
            ir_optimize_test_expect(test, expected, kind == 0 ? "a threaded block's label moves to its target" : kind == 1 ? "labels keep their blocks beside a removed unreachable block" : kind == 2 ? "a dead br_indirect's labels have no block" : "an aggregate call's destination follows DCE's renumbering");
            arena_pop_to(vector, mark);
        }
        arena_pop_to(input, 0);
    }
}

// Identities (#2554): every kind that forwards an operand (x op 0 and 0 op x, x * 1 and 1 * x, a division by one and
// x & -1 at 32 and 64 bits), a chain of them (a shift of a shift), a subtraction from zero, a shift by three and an and
// with one that don't, and the forwarded values read by a call's argument, an extension, an addition and a phi's input.
static bool ir_optimize_test_identity(Arena* arena, IrFunction* f)
{
    const IrSizes sizes = {
        .instruction_count = 35,
        .block_count = 3,
        .constant_count = 7,
        .extra_count = 5,
        .parameter_count = 2,
        .call_count = 1,
        .call_type_count = 1,
    };
    const bool created = ir_create(arena, &sizes, f) == IR_OK;
    if (created)
    {
        f->result_type = IR_I64;
        f->parameter_types[0] = IR_I64;
        f->parameter_types[1] = IR_I32;
        f->constants[0].low = 0;
        f->constants[1].low = 0;
        f->constants[2].low = 3;
        f->constants[3].low = 1;
        f->constants[4].low = 1;
        f->constants[5].low = UINT32_MAX;
        f->constants[6].low = UINT64_MAX;
        f->calls[0].result_type = IR_I64;
        f->calls[0].argument_count = 1;
        f->calls[0].parameter_count = 1;
        f->call_types[0] = IR_I64;
        f->extra[0] = 23;
        f->extra[1] = 0;
        f->extra[2] = 23;
        f->extra[3] = 1;
        f->extra[4] = 31;
        f->block_offsets[1] = 31;
        f->block_offsets[2] = 33;
        f->block_offsets[3] = 35;
        ir_optimize_test_instruction(f, 0, IR_PARAM, IR_I64, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_optimize_test_instruction(f, 1, IR_PARAM, IR_I32, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_optimize_test_instruction(f, 2, IR_CONST, IR_I64, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_optimize_test_instruction(f, 3, IR_CONST, IR_I32, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_optimize_test_instruction(f, 4, IR_SHL, IR_I64, 0, 2, BUSTER_IR_NONE);
        ir_optimize_test_instruction(f, 5, IR_LSHR, IR_I64, 4, 2, BUSTER_IR_NONE);
        ir_optimize_test_instruction(f, 6, IR_ASHR, IR_I32, 1, 3, BUSTER_IR_NONE);
        ir_optimize_test_instruction(f, 7, IR_ADD, IR_I64, 2, 5, BUSTER_IR_NONE);
        ir_optimize_test_instruction(f, 8, IR_SUB, IR_I64, 7, 2, BUSTER_IR_NONE);
        ir_optimize_test_instruction(f, 9, IR_OR, IR_I32, 6, 3, BUSTER_IR_NONE);
        ir_optimize_test_instruction(f, 10, IR_XOR, IR_I32, 3, 9, BUSTER_IR_NONE);
        ir_optimize_test_instruction(f, 11, IR_SUB, IR_I64, 2, 0, BUSTER_IR_NONE);
        ir_optimize_test_instruction(f, 12, IR_CONST, IR_I64, 2, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_optimize_test_instruction(f, 13, IR_SHL, IR_I64, 8, 12, BUSTER_IR_NONE);
        ir_optimize_test_instruction(f, 14, IR_CONST, IR_I64, 3, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_optimize_test_instruction(f, 15, IR_CONST, IR_I32, 4, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_optimize_test_instruction(f, 16, IR_CONST, IR_I32, 5, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_optimize_test_instruction(f, 17, IR_CONST, IR_I64, 6, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_optimize_test_instruction(f, 18, IR_MUL, IR_I64, 8, 14, BUSTER_IR_NONE);
        ir_optimize_test_instruction(f, 19, IR_MUL, IR_I64, 14, 18, BUSTER_IR_NONE);
        ir_optimize_test_instruction(f, 20, IR_UDIV, IR_I64, 19, 14, BUSTER_IR_NONE);
        ir_optimize_test_instruction(f, 21, IR_SDIV, IR_I32, 10, 15, BUSTER_IR_NONE);
        ir_optimize_test_instruction(f, 22, IR_AND, IR_I32, 16, 21, BUSTER_IR_NONE);
        ir_optimize_test_instruction(f, 23, IR_AND, IR_I64, 20, 17, BUSTER_IR_NONE);
        ir_optimize_test_instruction(f, 24, IR_ZEXT, IR_I64, 22, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_optimize_test_instruction(f, 25, IR_ADD, IR_I64, 13, 24, BUSTER_IR_NONE);
        ir_optimize_test_instruction(f, 26, IR_ADD, IR_I64, 25, 11, BUSTER_IR_NONE);
        ir_optimize_test_instruction(f, 27, IR_AND, IR_I64, 0, 14, BUSTER_IR_NONE);
        ir_optimize_test_instruction(f, 28, IR_ICMP, IR_I1, 27, 2, IR_NE);
        ir_optimize_test_instruction(f, 29, IR_CALL, IR_I64, 7, 0, BUSTER_IR_NONE);
        ir_optimize_test_instruction(f, 30, IR_CBR, IR_VOID, 28, 1, 2);
        ir_optimize_test_instruction(f, 31, IR_ADD, IR_I64, 26, 29, BUSTER_IR_NONE);
        ir_optimize_test_instruction(f, 32, IR_BR, IR_VOID, 2, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_optimize_test_instruction(f, 33, IR_PHI, IR_I64, 1, 2, BUSTER_IR_NONE);
        ir_optimize_test_instruction(f, 34, IR_RET, IR_VOID, 33, BUSTER_IR_NONE, BUSTER_IR_NONE);
    }
    return created;
}

// Whether `operand` of `f` is a constant whose bits at `type`'s width are `expected`.
static bool ir_optimize_test_constant_is(const IrFunction* f, uint32_t operand, uint32_t type, uint64_t expected)
{
    const uint32_t bits = ir_type_bits[type];
    const uint64_t mask = bits >= 64 ? UINT64_MAX : (UINT64_C(1) << bits) - 1;
    return f->op[operand] == IR_CONST && (f->constants[f->a[operand]].low & mask) == (expected & mask);
}

// How many of `f`'s operations are identities by their constant operands (the test's own reading of #2554's kinds).
static uint32_t ir_optimize_test_identities_left(const IrFunction* f)
{
    uint32_t count = 0;
    for (uint32_t i = 0; i < f->instruction_count; i += 1)
    {
        const uint32_t op = f->op[i];
        const uint32_t type = f->type[i];
        const uint32_t a = f->a[i];
        const uint32_t b = f->b[i];
        bool identity = false;
        if (op == IR_ADD || op == IR_OR || op == IR_XOR)
        {
            identity = ir_optimize_test_constant_is(f, a, type, 0) || ir_optimize_test_constant_is(f, b, type, 0);
        }
        else if (op == IR_SUB || op == IR_SHL || op == IR_LSHR || op == IR_ASHR)
        {
            identity = ir_optimize_test_constant_is(f, b, type, 0);
        }
        else if (op == IR_MUL)
        {
            identity = ir_optimize_test_constant_is(f, a, type, 1) || ir_optimize_test_constant_is(f, b, type, 1);
        }
        else if (op == IR_UDIV || op == IR_SDIV)
        {
            identity = ir_optimize_test_constant_is(f, b, type, 1);
        }
        else if (op == IR_AND)
        {
            identity = ir_optimize_test_constant_is(f, a, type, UINT64_MAX) || ir_optimize_test_constant_is(f, b, type, UINT64_MAX);
        }
        count += identity;
    }
    return count;
}

static void ir_optimize_test_identity_masks(IrOptimizeTest* test)
{
    const long page = sysconf(_SC_PAGESIZE);
    uint8_t* storage = page > 0 ? mmap(NULL, (uint64_t)page * 2, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0) : MAP_FAILED;
    const bool guarded = storage != MAP_FAILED && mprotect(storage + page, (uint64_t)page, PROT_NONE) == 0;
    ir_optimize_test_expect(test, guarded, "identity candidate mask guard page setup");
    if (guarded)
    {
        ir_optimize_test_expect(test, ir_optimize_identity_candidates(storage + page, 0) == 0, "an empty identity packet reads no bytes");
        for (uint32_t width = 1; width <= 64; width += 1)
        {
            uint8_t* operations = storage + page - width;
            const uint64_t active = UINT64_MAX >> (64 - width);
            for (uint32_t op = 0; op < BUSTER_IR_OP_TABLE; op += 1)
            {
                memset(operations, (int)op, width);
                const uint64_t expected = ir_optimize_identity_kinds[op] != 0 ? active : 0;
                ir_optimize_test_expect(test, ir_optimize_identity_candidates(operations, width) == expected,
                                        "identity lookup matches every opcode's descriptor at a guarded packet end");
            }
        }
    }
    if (storage != MAP_FAILED)
    {
        munmap(storage, (uint64_t)page * 2);
    }
}

// An identity at each place of a 64-instruction batch of candidates: a chain of additions of a parameter whose link
// `at` adds a zero instead, which the identities forward and dead-code removal then drops with the zero.
static void ir_optimize_test_identity_places(IrOptimizeTest* test, Arena* input, Arena* output, Arena* scratch)
{
    for (uint32_t at = 2; at < 66; at += 1)
    {
        static char text[8192];
        int length = snprintf(text, sizeof(text), "function (i64) -> i64 {\nb0:\n  %%0 = param.i64 0\n  %%1 = const.i64 0x00000000000000000000000000000000\n");
        for (uint32_t k = 2; k < 67 && length > 0 && (size_t)length < sizeof(text); k += 1)
        {
            length += snprintf(text + length, sizeof(text) - (size_t)length, "  %%%u = add.i64 %%%u, %%%u\n", k, k - 1 == 1 ? 0 : k - 1, k == at ? 1 : 0);
        }
        length += snprintf(text + length, sizeof(text) - (size_t)length, "  %%67 = ret.void %%66\n}\n");
        const uint64_t input_mark = input->length;
        const uint64_t output_mark = output->length;
        IrFunction f = { 0 };
        const IrParseResult parsed = ir_parse((String8){ .pointer = text, .length = (uint64_t)length }, input, scratch, &f);
        bool ok = parsed.error == IR_PARSE_OK && parsed.check.error == IR_OK;
        if (ok)
        {
            IrOptimizeOptions options = ir_optimize_options();
            options.passes |= BUSTER_IR_OPTIMIZE_IDENTITY;
            IrOptimizeResult result = { 0 };
            ok = ir_optimize(&f, output, scratch, options, &result).error == IR_OK && result.function.instruction_count == f.instruction_count - 2;
        }
        ir_optimize_test_expect(test, ok, "an identity at every place of a candidates' batch is forwarded");
        arena_pop_to(output, output_mark);
        arena_pop_to(input, input_mark);
    }
}

// Execute #2554's fixtures with and without BUSTER_IR_OPTIMIZE_IDENTITY. With it, thirteen identities forward their
// operands to the call, phi and extension. The subtraction from zero, shift by three and and with one stay.
static void ir_optimize_test_identities(IrOptimizeTest* test, Arena* input, Arena* vector, Arena* scalar, Arena* scratch)
{
    IrFunction f = { 0 };
    const bool created = ir_optimize_test_identity(input, &f);
    ir_optimize_test_expect(test, created && ir_verify(&f, scratch, 0).error == IR_OK, "identities fixture verifies");
    ir_optimize_test_expect(test, created && ir_optimize_test_identities_left(&f) == 13, "identities fixture has its thirteen identities");
    for (uint32_t passes = 0; created && passes < 64; passes += 1)
    {
        ir_optimize_test_compare(test, &f, vector, scratch, passes);
    }
    for (uint32_t identity = 0; created && identity < 2; identity += 1)
    {
        const uint64_t mark = vector->length;
        IrOptimizeOptions options = ir_optimize_options();
        options.passes |= identity != 0 ? BUSTER_IR_OPTIMIZE_IDENTITY : 0;
        IrOptimizeResult result = { 0 };
        const IrCheck check = ir_optimize(&f, vector, scratch, options, &result);
        const IrFunction* out = &result.function;
        bool expected = check.error == IR_OK;
        if (expected && identity != 0)
        {
            uint32_t parameters[2] = { BUSTER_IR_NONE, BUSTER_IR_NONE };
            uint32_t call = BUSTER_IR_NONE;
            uint32_t phi = BUSTER_IR_NONE;
            uint32_t extension = BUSTER_IR_NONE;
            uint32_t counts[IR_OP_COUNT] = { 0 };
            for (uint32_t i = 0; i < out->instruction_count; i += 1)
            {
                if (out->op[i] == IR_PARAM && out->a[i] < 2)
                {
                    parameters[out->a[i]] = i;
                }
                call = out->op[i] == IR_CALL ? i : call;
                phi = out->op[i] == IR_PHI ? i : phi;
                extension = out->op[i] == IR_ZEXT ? i : extension;
                counts[out->op[i]] += 1;
            }
            expected = ir_optimize_test_identities_left(out) == 0 && counts[IR_SHL] == 1 && counts[IR_LSHR] == 0 && counts[IR_ASHR] == 0 && counts[IR_SUB] == 1 && counts[IR_MUL] == 0 &&
                       counts[IR_UDIV] == 0 && counts[IR_SDIV] == 0 && counts[IR_AND] == 1 && counts[IR_OR] == 0 && counts[IR_XOR] == 0 && parameters[0] != BUSTER_IR_NONE &&
                       parameters[1] != BUSTER_IR_NONE && call != BUSTER_IR_NONE && phi != BUSTER_IR_NONE && extension != BUSTER_IR_NONE &&
                       out->extra[out->calls[out->b[call]].argument_first] == parameters[0] && out->a[extension] == parameters[1] && out->b[phi] == 2 &&
                       (out->extra[out->a[phi] + 1] == parameters[0] || out->extra[out->a[phi] + 3] == parameters[0]);
        }
        else if (expected)
        {
            expected = ir_optimize_test_identities_left(out) == 13;
        }
        ir_optimize_test_expect(test, expected, identity != 0 ? "identities forward their operands to calls, extensions, additions and phis" : "identities stay without the option");
        arena_pop_to(vector, mark);
    }
    arena_pop_to(input, 0);
}

// An unused vector comparison (#141's element types, #1413's review): of floating lanes it stays, a floating-environment
// effect (a NaN operand raises invalid) as fcmp's is, and of integer lanes it goes, by both paths, a batch of each
// beside the function's other instructions so that the vector path's roots read both kinds in one batch.
static void ir_optimize_test_vector_compares(IrOptimizeTest* test, Arena* input, Arena* output, Arena* scratch)
{
    IrFunction f = { 0 };
    const IrSizes sizes = { .instruction_count = 9, .block_count = 1, .parameter_count = 2 };
    const bool created = ir_create(input, &sizes, &f) == IR_OK;
    ir_optimize_test_expect(test, created, "vector comparisons fixture allocation");
    if (created)
    {
        f.parameter_types[0] = IR_V4I32;
        f.parameter_types[1] = IR_V4I32;
        f.result_type = IR_VOID;
        f.block_offsets[1] = 9;
        ir_optimize_test_instruction(&f, 0, IR_PARAM, IR_V4I32, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_optimize_test_instruction(&f, 1, IR_PARAM, IR_V4I32, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
        // Floats', doubles', 32-bit and 8-bit integers' comparisons, then a floating addition, all unused.
        ir_optimize_test_instruction(&f, 2, IR_VCMP, IR_M8, 0, 1, IR_LT);
        f.flags[2] = IR_SIMD_LANE_F32;
        ir_optimize_test_instruction(&f, 3, IR_VCMP, IR_M8, 0, 1, IR_EQ);
        f.flags[3] = IR_SIMD_LANE_F64;
        ir_optimize_test_instruction(&f, 4, IR_VCMP, IR_M8, 0, 1, IR_ULT);
        ir_optimize_test_instruction(&f, 5, IR_VCMP, IR_M16, 0, 1, IR_GT);
        f.flags[5] = IR_SIMD_LANE_I8;
        ir_optimize_test_instruction(&f, 6, IR_FADD, IR_V4I32, 0, 1, BUSTER_IR_NONE);
        f.flags[6] = IR_SIMD_LANE_F32;
        ir_optimize_test_instruction(&f, 7, IR_ADD, IR_V4I32, 0, 1, BUSTER_IR_NONE);
        f.flags[7] = IR_SIMD_LANE_I16;
        ir_optimize_test_instruction(&f, 8, IR_RET, IR_VOID, BUSTER_IR_NONE, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_optimize_test_expect(test, ir_verify(&f, scratch, 0).error == IR_OK, "vector comparisons fixture verifies");
        {
            const uint64_t mark = output->length;
            IrOptimizeOptions options = ir_optimize_options();
            IrOptimizeResult result = { 0 };
            const IrCheck check = ir_optimize(&f, output, scratch, options, &result);
            const IrFunction* out = &result.function;
            uint32_t floating = 0;
            uint32_t integer = 0;
            uint32_t additions = 0;
            for (uint32_t i = 0; check.error == IR_OK && i < out->instruction_count; i += 1)
            {
                floating += out->op[i] == IR_VCMP && out->flags[i] >= IR_SIMD_LANE_F32;
                integer += out->op[i] == IR_VCMP && out->flags[i] < IR_SIMD_LANE_F32;
                additions += out->op[i] == IR_FADD ? 1 : out->op[i] == IR_ADD ? 16 : 0;
            }
            ir_optimize_test_expect(test, check.error == IR_OK && floating == 2 && integer == 0 && additions == 1,
                                    "the optimizer keeps an unused floating comparison and drops an integer one");
            arena_pop_to(output, mark);
        }
    }
    arena_pop_to(input, 0);
}

static void ir_optimize_test_debug_bindings(IrOptimizeTest* test, Arena* input, Arena* vector, Arena* scalar, Arena* scratch)
{
    const uint64_t im = input->length;
    const uint64_t vm = vector->length;
    const uint64_t sm = scalar->length;
    const IrSizes sizes =
    {
        .instruction_count = 6,
        .block_count = 1,
        .constant_count = 2,
        .parameter_count = 1,
    };
    IrFunction function = { 0 };
    bool ready = ir_create(input, &sizes, &function) == IR_OK;
    if (ready)
    {
        function.result_type = IR_I64;
        function.parameter_types[0] = IR_I64;
        function.block_offsets[1] = 6;
        function.constants[0].low = 7;
        function.constants[1].low = 9;
        ir_optimize_test_instruction(&function, 0, IR_PARAM, IR_I64, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_optimize_test_instruction(&function, 1, IR_CONST, IR_I64, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_optimize_test_instruction(&function, 2, IR_CONST, IR_I64, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_optimize_test_instruction(&function, 3, IR_ADD, IR_I64, 1, 2, BUSTER_IR_NONE);
        ir_optimize_test_instruction(&function, 4, IR_ADD, IR_I64, 0, 1, BUSTER_IR_NONE);
        ir_optimize_test_instruction(&function, 5, IR_RET, IR_VOID, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        IrDebugBinding bindings[] =
        {
            { .local = 0, .entry = BUSTER_IR_NONE, .value = 0, .anchor = 0, .kind = IR_DEBUG_BIND_VALUE, .bytes = 8, .type = IR_I64 },
            { .local = 1, .entry = 2, .value = 3, .anchor = 3, .kind = IR_DEBUG_BIND_VALUE, .bytes = 8, .type = IR_I64 },
            { .local = 1, .entry = 4, .value = 4, .anchor = 4, .kind = IR_DEBUG_BIND_VALUE, .bytes = 8, .type = IR_I64 },
        };
        uint8_t flags[] = { BUSTER_IR_DEBUG_BIND_ENTRY, BUSTER_IR_DEBUG_BIND_REGIONS };
        IrDebugRegion regions[] =
        {
            { .local = 1, .block = 0, .begin = 3, .end = 4, .block_end = 6, .value = 3, .next = 2, .kind = IR_DEBUG_BIND_VALUE, .bytes = 8, .type = IR_I64 },
            { .local = 1, .block = 0, .begin = 5, .end = 6, .block_end = 6, .value = 4, .next = BUSTER_IR_NONE, .kind = IR_DEBUG_BIND_VALUE, .bytes = 8, .type = IR_I64 },
        };
        const IrDebugInfo seed =
        {
            .entry_count = 6,
            .local_count = 2,
            .bindings = bindings,
            .binding_count = BUSTER_ARRAY_LENGTH(bindings),
            .regions = regions,
            .region_count = BUSTER_ARRAY_LENGTH(regions),
            .binding_flags = flags,
            .first_block_end = 6,
        };
        ready = ir_debug_create(input, &function, &seed);
    }
    ir_optimize_test_expect(test, ready, "source assignment optimizer fixture allocated");
    if (ready)
    {
        IrOptimizeOptions options = ir_optimize_options();
        IrOptimizeResult described = { 0 };
        IrOptimizeResult plain = { 0 };
        IrFunction plain_input = function;
        plain_input.debug = NULL;
        const IrCheck a = ir_optimize(&function, vector, scratch, options, &described);
        const IrCheck b = ir_optimize(&plain_input, scalar, scratch, options, &plain);
        bool exact = a.error == IR_OK && b.error == IR_OK && ir_optimize_test_equal(&described.function, &plain.function) && described.function.instruction_count == 2;
        if (exact)
        {
            const IrDebugInfo* debug = described.function.debug;
            exact = debug != NULL && debug->binding_count == 3 && debug->bindings[0].kind == IR_DEBUG_BIND_VALUE && debug->bindings[0].value == 0 &&
                    debug->bindings[1].kind == IR_DEBUG_BIND_CONSTANT && debug->bindings[1].literal == 16 && debug->bindings[1].entry == 2 &&
                    debug->bindings[1].value == BUSTER_IR_NONE && debug->bindings[1].anchor == BUSTER_IR_NONE &&
                    debug->bindings[2].kind == IR_DEBUG_BIND_UNAVAILABLE && debug->bindings[2].entry == 4 &&
                    debug->bindings[2].value == BUSTER_IR_NONE && debug->bindings[2].anchor == BUSTER_IR_NONE &&
                    debug->region_count == 2 && debug->regions[0].kind == IR_DEBUG_BIND_CONSTANT && debug->regions[0].literal == 16 &&
                    debug->regions[0].value == BUSTER_IR_NONE && debug->regions[0].block == 0 && debug->regions[0].next == 2 &&
                    debug->regions[1].kind == IR_DEBUG_BIND_UNAVAILABLE && debug->regions[1].value == BUSTER_IR_NONE && debug->regions[1].block == 0 &&
                    function.debug->bindings[1].kind == IR_DEBUG_BIND_VALUE && function.debug->bindings[2].value == 4;
        }
        ir_optimize_test_expect(test, exact, "DCE preserved a dead definition for debug, lost a folded constant, or erased its later unknown assignment kill");
        arena_pop_to(vector, vm);
        arena_pop_to(scalar, sm);
    }
    arena_pop_to(input, im);
}

// #139's merges (BUSTER_IR_OPTIMIZE_MERGE, ir_optimize_merges), by both paths, which ir_optimize_test_compare also runs on
// every fixture's masks with the bit. The diamond's constant conditions (kinds 0 and 1) leave b0's branch one way under
// SCCP: the arm and the join join b0, and the join's phi is the arm's value, so one block and no phi remain. Its parameter's
// and undef's conditions, and every kind without SCCP, keep their four blocks and the phi. The jump chain of four blocks
// becomes one block with the merges alone (each block's only predecessor jumps to it) and with CFG cleanup's threading
// too. A merged block's source regions are dropped and its head's kept (c_check_tier1_debug_regions.c's rule): the chain's
// regions are b1's and b3's, of one local, and b0's of another.
static void ir_optimize_test_merges(IrOptimizeTest* test, Arena* input, Arena* vector, Arena* scalar, Arena* scratch)
{
    const uint64_t im = input->length;
    for (uint32_t kind = 0; kind < 4; kind += 1)
    {
        IrFunction f = { 0 };
        const bool created = ir_optimize_test_diamond(input, &f, kind);
        ir_optimize_test_expect(test, created, "merge diamond fixture allocation");
        for (uint32_t run = 0; created && run < 2; run += 1)
        {
            const bool sccp = (run & 1) != 0;
            IrOptimizeOptions options = ir_optimize_options();
            options.passes = (sccp ? BUSTER_IR_OPTIMIZE_SCCP : 0) | BUSTER_IR_OPTIMIZE_DCE | BUSTER_IR_OPTIMIZE_CFG | BUSTER_IR_OPTIMIZE_MERGE;
            const uint64_t mark = vector->length;
            IrOptimizeResult result = { 0 };
            const IrCheck check = ir_optimize(&f, vector, scratch, options, &result);
            bool phi = false;
            for (uint32_t i = 0; check.error == IR_OK && i < result.function.instruction_count; i += 1)
            {
                phi |= result.function.op[i] == IR_PHI;
            }
            const bool folded = sccp && kind < 2;
            ir_optimize_test_expect(test,
                                    check.error == IR_OK && result.merged_blocks == (folded ? 2u : 0u) && result.function.block_count == (folded ? 1u : 4u) && phi == !folded,
                                    "a branch SCCP leaves one way merges its arm and join, the join's phi its arm's value; no other block merges");
            arena_pop_to(vector, mark);
        }
        arena_pop_to(input, im);
    }
    // A join's phi that the merges forward, read through an identity (`p + 0`, #2554), which ir_optimize_identities
    // sent to the phi before the merges ran: the identity's users must read the phi's arm value. b0 branches on a
    // constant to b1's sum of the parameter or b2's product; b3's phi meets them and returns its sum with zero.
    {
        IrFunction join = { 0 };
        const IrSizes sizes = {
            .instruction_count = 12,
            .block_count = 4,
            .constant_count = 2,
            .extra_count = 4,
            .parameter_count = 1,
        };
        const bool built = ir_create(input, &sizes, &join) == IR_OK;
        if (built)
        {
            join.parameter_types[0] = IR_I64;
            join.result_type = IR_I64;
            join.constants[0].low = 1;
            join.constants[1].low = 0;
            join.block_offsets[1] = 4;
            join.block_offsets[2] = 6;
            join.block_offsets[3] = 8;
            join.block_offsets[4] = 12;
            ir_optimize_test_instruction(&join, 0, IR_PARAM, IR_I64, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
            ir_optimize_test_instruction(&join, 1, IR_CONST, IR_I1, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
            ir_optimize_test_instruction(&join, 2, IR_CONST, IR_I64, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
            ir_optimize_test_instruction(&join, 3, IR_CBR, IR_VOID, 1, 1, 2);
            ir_optimize_test_instruction(&join, 4, IR_ADD, IR_I64, 0, 0, BUSTER_IR_NONE);
            ir_optimize_test_instruction(&join, 5, IR_BR, IR_VOID, 3, BUSTER_IR_NONE, BUSTER_IR_NONE);
            ir_optimize_test_instruction(&join, 6, IR_MUL, IR_I64, 0, 0, BUSTER_IR_NONE);
            ir_optimize_test_instruction(&join, 7, IR_BR, IR_VOID, 3, BUSTER_IR_NONE, BUSTER_IR_NONE);
            ir_optimize_test_instruction(&join, 8, IR_PHI, IR_I64, 0, 2, BUSTER_IR_NONE);
            ir_optimize_test_instruction(&join, 9, IR_ADD, IR_I64, 8, 2, BUSTER_IR_NONE);
            ir_optimize_test_instruction(&join, 10, IR_ADD, IR_I64, 9, 0, BUSTER_IR_NONE);
            ir_optimize_test_instruction(&join, 11, IR_RET, IR_VOID, 10, BUSTER_IR_NONE, BUSTER_IR_NONE);
            join.extra[0] = 1;
            join.extra[1] = 4;
            join.extra[2] = 2;
            join.extra[3] = 6;
        }
        ir_optimize_test_expect(test, built && ir_verify(&join, scratch, 0).error == IR_OK, "merged identity join fixture verifies");
        for (uint32_t passes = 0; built && passes < 64; passes += 1)
        {
            ir_optimize_test_compare(test, &join, vector, scratch, passes);
        }
        if (built)
        {
            IrOptimizeOptions options = ir_optimize_options();
            options.passes = BUSTER_IR_OPTIMIZE_PASSES;
            const uint64_t mark = vector->length;
            IrOptimizeResult result = { 0 };
            const IrCheck check = ir_optimize(&join, vector, scratch, options, &result);
            ir_optimize_test_expect(test, check.error == IR_OK && result.function.block_count == 1 && result.merged_blocks == 2,
                                    "an identity of a merged join's phi reads the phi's arm value");
            arena_pop_to(vector, mark);
        }
        arena_pop_to(input, im);
    }
    IrFunction chain = { 0 };
    bool ready = ir_optimize_test_jumps(input, &chain, 4, false);
    if (ready)
    {
        uint8_t flags[] = { BUSTER_IR_DEBUG_BIND_REGIONS, BUSTER_IR_DEBUG_BIND_REGIONS };
        IrDebugRegion regions[] =
        {
            { .literal = 17, .local = 0, .block = 1, .begin = 2, .end = 3, .block_end = 3, .value = BUSTER_IR_NONE,
              .next = BUSTER_IR_NONE, .kind = IR_DEBUG_BIND_CONSTANT, .bytes = 8, .type = IR_I64 },
            { .literal = 17, .local = 0, .block = 3, .begin = 4, .end = 5, .block_end = 5, .value = BUSTER_IR_NONE,
              .next = BUSTER_IR_NONE, .kind = IR_DEBUG_BIND_CONSTANT, .bytes = 8, .type = IR_I64 },
            { .literal = 5, .local = 1, .block = 0, .begin = 0, .end = 1, .block_end = 1, .value = BUSTER_IR_NONE,
              .next = BUSTER_IR_NONE, .kind = IR_DEBUG_BIND_CONSTANT, .bytes = 8, .type = IR_I64 },
        };
        const IrDebugInfo seed = { .entry_count = 5, .local_count = 2, .regions = regions, .region_count = BUSTER_ARRAY_LENGTH(regions), .binding_flags = flags };
        ready = ir_debug_create(input, &chain, &seed);
    }
    ir_optimize_test_expect(test, ready, "merge chain fixture allocated");
    for (uint32_t run = 0; ready && run < 2; run += 1)
    {
        IrOptimizeOptions options = ir_optimize_options();
        options.passes = (run & 1) != 0 ? BUSTER_IR_OPTIMIZE_MERGE : BUSTER_IR_OPTIMIZE_CFG | BUSTER_IR_OPTIMIZE_MERGE;
        const uint64_t vm = vector->length;
        const uint64_t sm = scalar->length;
        IrOptimizeResult described = { 0 };
        IrOptimizeResult plain = { 0 };
        IrFunction control = chain;
        control.debug = NULL;
        const IrCheck a = ir_optimize(&chain, vector, scratch, options, &described);
        const IrCheck b = ir_optimize(&control, scalar, scratch, options, &plain);
        // With the threading, b1 and b2 are threaded away and b3 joins b0; with the merges alone each of the three joins.
        const uint32_t merged = (run & 1) != 0 ? 3 : 1;
        bool exact = a.error == IR_OK && b.error == IR_OK && ir_optimize_test_equal(&described.function, &plain.function) && described.function.block_count == 1 &&
                     described.merged_blocks == merged && described.function.instruction_count == 2;
        if (exact)
        {
            const IrDebugInfo* debug = described.function.debug;
            exact = debug != NULL && debug->region_count == 3 && debug->regions[0].block == BUSTER_IR_NONE && debug->regions[0].kind == IR_DEBUG_BIND_UNAVAILABLE &&
                    debug->regions[1].block == BUSTER_IR_NONE && debug->regions[1].kind == IR_DEBUG_BIND_UNAVAILABLE && debug->regions[2].block == 0 &&
                    debug->regions[2].kind == IR_DEBUG_BIND_CONSTANT && debug->regions[2].literal == 5;
        }
        ir_optimize_test_expect(test, exact, "a jump chain merges into one block, dropping the merged blocks' source regions and keeping its head's");
        arena_pop_to(vector, vm);
        arena_pop_to(scalar, sm);
    }
    arena_pop_to(input, im);
}

static void ir_optimize_test_debug_blocks(IrOptimizeTest* test, Arena* input, Arena* vector, Arena* scalar, Arena* scratch)
{
    const uint64_t im = input->length;
    const uint64_t vm = vector->length;
    const uint64_t sm = scalar->length;
    IrFunction function = { 0 };
    bool ready = ir_optimize_test_jumps(input, &function, 4, false);
    if (ready)
    {
        uint8_t flags[] = { BUSTER_IR_DEBUG_BIND_REGIONS };
        IrDebugRegion regions[] =
        {
            { .literal = 17, .local = 0, .block = 1, .begin = 2, .end = 3, .block_end = 3, .value = BUSTER_IR_NONE,
              .next = BUSTER_IR_NONE, .kind = IR_DEBUG_BIND_CONSTANT, .bytes = 8, .type = IR_I64 },
            { .literal = 17, .local = 0, .block = 3, .begin = 4, .end = 5, .block_end = 5, .value = BUSTER_IR_NONE,
              .next = BUSTER_IR_NONE, .kind = IR_DEBUG_BIND_CONSTANT, .bytes = 8, .type = IR_I64 },
        };
        const IrDebugInfo seed = { .entry_count = 5, .local_count = 1, .regions = regions, .region_count = BUSTER_ARRAY_LENGTH(regions), .binding_flags = flags };
        ready = ir_debug_create(input, &function, &seed);
    }
    ir_optimize_test_expect(test, ready, "source-region block threading fixture allocated");
    if (ready)
    {
        IrOptimizeOptions options = ir_optimize_options();
        IrOptimizeResult described = { 0 };
        IrOptimizeResult plain = { 0 };
        IrFunction control = function;
        control.debug = NULL;
        const IrCheck a = ir_optimize(&function, vector, scratch, options, &described);
        const IrCheck b = ir_optimize(&control, scalar, scratch, options, &plain);
        bool exact = a.error == IR_OK && b.error == IR_OK && ir_optimize_test_equal(&described.function, &plain.function) && described.function.block_count == 2;
        if (exact)
        {
            const IrDebugInfo* debug = described.function.debug;
            exact = debug != NULL && debug->region_count == 2 && debug->regions[0].block == BUSTER_IR_NONE &&
                    debug->regions[0].kind == IR_DEBUG_BIND_UNAVAILABLE && debug->regions[1].block == 1 &&
                    debug->regions[1].kind == IR_DEBUG_BIND_CONSTANT && debug->regions[1].literal == 17 && function.debug->regions[0].block == 1;
        }
        ir_optimize_test_expect(test, exact, "CFG threading drops removed source regions instead of redirecting them to a surviving successor");
        arena_pop_to(vector, vm);
        arena_pop_to(scalar, sm);
    }
    arena_pop_to(input, im);
}

static void ir_optimize_test_ir(IrOptimizeTest* test)
{
    Arena input = arena_reserve(16ull << 20);
    Arena vector = arena_reserve(16ull << 20);
    Arena scalar = arena_reserve(16ull << 20);
    Arena scratch = arena_reserve(32ull << 20);
    const bool ready = input.base != 0 && vector.base != 0 && scalar.base != 0 && scratch.base != 0;
    ir_optimize_test_expect(test, ready, "IR fixture arenas");
    if (ready)
    {
        for (uint32_t kind = 0; kind < 4; kind += 1)
        {
            IrFunction function = { 0 };
            const bool created = ir_optimize_test_diamond(&input, &function, kind);
            ir_optimize_test_expect(test, created, "diamond fixture allocation");
            for (uint32_t passes = 0; created && passes < 64; passes += 1)
            {
                ir_optimize_test_compare(test, &function, &vector, &scratch, passes);
            }
            arena_pop_to(&input, 0);
        }
        IrFunction loop = { 0 };
        const bool loop_created = ir_optimize_test_loop(&input, &loop);
        ir_optimize_test_expect(test, loop_created, "loop fixture allocation");
        for (uint32_t passes = 0; loop_created && passes < 64; passes += 1)
        {
            ir_optimize_test_compare(test, &loop, &vector, &scratch, passes);
        }
        arena_pop_to(&input, 0);
        for (uint32_t kind = 0; kind < 2; kind += 1)
        {
            IrFunction effects = { 0 };
            const bool effects_created = ir_optimize_test_effects(&input, &effects, kind != 0);
            ir_optimize_test_expect(test, effects_created, "effects fixture allocation");
            for (uint32_t passes = 0; effects_created && passes < 64; passes += 1)
            {
                ir_optimize_test_compare(test, &effects, &vector, &scratch, passes);
            }
            arena_pop_to(&input, 0);
            IrFunction switch_function = { 0 };
            const bool switch_created = ir_optimize_test_switch(&input, &switch_function, kind != 0);
            ir_optimize_test_expect(test, switch_created, "switch fixture allocation");
            for (uint32_t passes = 0; switch_created && passes < 64; passes += 1)
            {
                ir_optimize_test_compare(test, &switch_function, &vector, &scratch, passes);
            }
            arena_pop_to(&input, 0);
            IrFunction jumps = { 0 };
            const bool jumps_created = ir_optimize_test_jumps(&input, &jumps, 67, kind != 0);
            ir_optimize_test_expect(test, jumps_created, "jump chain fixture allocation");
            if (jumps_created)
            {
                ir_optimize_test_compare(test, &jumps, &vector, &scratch, 7);
                ir_optimize_test_compare(test, &jumps, &vector, &scratch, 15);
                ir_optimize_test_compare(test, &jumps, &vector, &scratch, 7 | BUSTER_IR_OPTIMIZE_MERGE);
                ir_optimize_test_compare(test, &jumps, &vector, &scratch, 15 | BUSTER_IR_OPTIMIZE_MERGE);
            }
            arena_pop_to(&input, 0);
        }
        ir_optimize_test_threading(test, &scratch);
        ir_optimize_test_records(test, &input, &vector, &scalar, &scratch);
        ir_optimize_test_identities(test, &input, &vector, &scalar, &scratch);
        ir_optimize_test_identity_places(test, &input, &vector, &scratch);
        ir_optimize_test_identity_masks(test);
        ir_optimize_test_vector_compares(test, &input, &vector, &scratch);
        ir_optimize_test_debug_bindings(test, &input, &vector, &scalar, &scratch);
        ir_optimize_test_debug_blocks(test, &input, &vector, &scalar, &scratch);
        ir_optimize_test_limits(test, &input, &vector, &scratch);
        ir_optimize_test_entry_phi(test, &input, &vector, &scratch);
        ir_optimize_test_joins(test, &input, &vector, &scalar, &scratch);
        for (uint32_t length = 0; length < 130; length += 1)
        {
            IrFunction function = { 0 };
            const bool created = ir_optimize_test_random_dag(&input, &function, test, length);
            ir_optimize_test_expect(test, created, "random DAG fixture allocation");
            if (created)
            {
                ir_optimize_test_compare(test, &function, &vector, &scratch, 7);
                ir_optimize_test_compare(test, &function, &vector, &scratch, 7 | BUSTER_IR_OPTIMIZE_MERGE);
            }
            arena_pop_to(&input, 0);
        }
        ir_optimize_test_merges(test, &input, &vector, &scalar, &scratch);
    }
    arena_release(&scratch);
    arena_release(&scalar);
    arena_release(&vector);
    arena_release(&input);
}

// #175's text-form pass fixtures, defined after the per-pass implementations in ir_optimize_text_test.c.
static void ir_optimize_text_tests(IrOptimizeTest* test);
static int ir_optimize_text_print_fixtures(void);
// #2718's generated programs, defined in ir_optimize_memory_test.c, which ir_optimize_text_test.c includes for its parser.
static void ir_optimize_memory_tests(IrOptimizeTest* test);

#include "ir_optimize_simd_test.c"
#include "ir_optimize_layout_test.c"
#endif
#include "ir_if_convert_test.c"
#include "ir_thread_test.c"
#include "ir_switch_table_test.c"
#include "tier1_sink_ir_test.c"

#if BUSTER_IN_UNIT(BUSTER_UNIT_BACKEND)

#include "tier1_schedule_ir_test.c"

// A newly executable block can land on either side of the ring's wrap, with some of its
// instructions already in the main or deferred queue. A second edge activates only leading phis.
static void ir_optimize_test_sccp_queue(IrOptimizeTest* test)
{
    const uint32_t sizes[] = {1, 2, 15, 16, 17, 31, 32, 33, 64, 65};
    for (uint32_t size = 0; size < BUSTER_ARRAY_LENGTH(sizes); size += 1)
    {
        const uint32_t count = sizes[size];
        uint32_t offsets[] = {0, 3, 3 + count};
        const uint32_t capacity = offsets[2];
        uint8_t operations[68] = {0};
        const IrFunction function = {.block_count = 2, .instruction_count = capacity, .block_offsets = offsets, .op = operations};
        for (uint32_t phis = 0; phis <= count; phis += 1)
        {
            memset(operations + 3, IR_PHI, phis);
            memset(operations + 3 + phis, IR_COPY, count - phis);
            for (uint32_t tail = 0; tail < capacity; tail += 1)
            {
                for (uint32_t phi_only = 0; phi_only < 2; phi_only += 1)
                {
                    uint8_t queued[69] = {0};
                    uint32_t queue[69];
                    memset(queue, 0xff, sizeof(queue));
                    uint32_t active = 0;
                    for (uint32_t i = 0; i < capacity; i += 1)
                    {
                        queued[i] = i % 5 == 2 || (i < 3 + phis && i >= 3 && i % 7 == 4);
                        active += i % 5 == 2;
                    }
                    const uint32_t head = (tail + capacity - active) % capacity;
                    uint32_t at = head;
                    for (uint32_t i = 0; i < capacity; i += 1)
                    {
                        if (i % 5 == 2)
                        {
                            queue[at] = i;
                            at = (at + 1) % capacity;
                        }
                    }
                    uint8_t expected_queued[69];
                    uint32_t expected_queue[69];
                    memcpy(expected_queue, queue, sizeof(queue));
                    memcpy(expected_queued, queued, sizeof(queued));
                    uint32_t added = 0;
                    for (uint32_t i = 3; i < (phi_only ? 3 + phis : capacity); i += 1)
                    {
                        if (expected_queued[i] == 0)
                        {
                            expected_queued[i] = 1;
                            expected_queue[at] = i;
                            at = (at + 1) % capacity;
                            added += 1;
                        }
                    }
                    IrOptimizeWork work = {.function = &function, .queued = queued, .queue = queue, .head = head, .tail = tail, .queued_count = active};
                    ir_optimize_enqueue_block(&work, 1, phi_only != 0);
                    ir_optimize_test_expect(test, work.tail == at && work.head == head && work.queued_count == active + added &&
                                            memcmp(queued, expected_queued, sizeof(queued)) == 0 && memcmp(queue, expected_queue, sizeof(queue)) == 0,
                                            "SCCP enqueues eligible instructions once in order and stays inside the ring");
                }
            }
        }
    }
}

static __attribute__((unused)) int run_ir_optimize_tests(int argc, char** argv)
{
    IrOptimizeTest test = {
        .random = BUSTER_IR_OPTIMIZE_TEST_SEED,
        .if_convert_digest = BUSTER_IR_OPTIMIZE_TEST_DIGEST_BASIS,
        .thread_digest = BUSTER_IR_OPTIMIZE_TEST_DIGEST_BASIS,
        .sink_digest = BUSTER_IR_OPTIMIZE_TEST_DIGEST_BASIS,
        .memory_digest = BUSTER_IR_OPTIMIZE_TEST_DIGEST_BASIS,
        .optimize_digest = BUSTER_IR_OPTIMIZE_TEST_DIGEST_BASIS,
    };
    bool arguments_valid = true;
    bool print_text = false;
    for (int i = 1; i < argc; i += 1)
    {
        if (strcmp(argv[i], "--seed") == 0 && i + 1 < argc)
        {
            char* end = 0;
            errno = 0;
            test.random = strtoull(argv[++i], &end, 0);
            arguments_valid = errno == 0 && *end == 0 && test.random != 0;
        }
        else if (strcmp(argv[i], "--print-text") == 0)
        {
            print_text = true;
        }
        else
        {
            arguments_valid = false;
        }
    }
    int result = 2;
    if (arguments_valid && print_text)
    {
        result = ir_optimize_text_print_fixtures();
    }
    else if (arguments_valid)
    {
        const uint64_t seed = test.random;
        ir_optimize_test_folds(&test);
        ir_optimize_test_fold_guards(&test);
        ir_optimize_test_sccp_queue(&test);
        ir_optimize_test_ir(&test);
        ir_optimize_test_layout(&test);
        ir_optimize_test_simd(&test);
        ir_if_convert_tests(&test);
        ir_thread_tests(&test);
        ir_switch_table_tests(&test);
        tier1_schedule_ir_test_empty_segments(&test);
        tier1_schedule_ir_test_segment(&test);
        tier1_schedule_ir_test_extra_values(&test);
        tier1_sink_ir_tests(&test);
        const bool digests = test.if_convert_digest == BUSTER_IR_OPTIMIZE_TEST_IF_CONVERT_DIGEST && test.thread_digest == BUSTER_IR_OPTIMIZE_TEST_THREAD_DIGEST &&
                             test.sink_digest == BUSTER_IR_OPTIMIZE_TEST_SINK_DIGEST;
        ir_optimize_test_expect(&test, digests, "if-conversion's, threading's and the operand sink's results have their frozen digests");
        if (!digests)
        {
            fprintf(stderr, "ir-optimize: digests: if-conversion %#018" PRIx64 ", threading %#018" PRIx64 ", operand sink %#018" PRIx64 "\n", test.if_convert_digest, test.thread_digest,
                    test.sink_digest);
        }
        ir_optimize_text_tests(&test);
        ir_optimize_memory_tests(&test);
        if (seed == BUSTER_IR_OPTIMIZE_TEST_SEED)
        {
            ir_optimize_test_expect(&test, test.memory_digest == BUSTER_IR_OPTIMIZE_TEST_MEMORY_DIGEST, "value numbering with memory's results have their frozen digest");
            if (test.memory_digest != BUSTER_IR_OPTIMIZE_TEST_MEMORY_DIGEST)
            {
                fprintf(stderr, "ir-optimize: memory digest %#018" PRIx64 "\n", test.memory_digest);
            }
            ir_optimize_test_expect(&test, test.optimize_digest == BUSTER_IR_OPTIMIZE_TEST_OPTIMIZE_DIGEST, "the verified optimizer's results have their frozen digest");
            if (test.optimize_digest != BUSTER_IR_OPTIMIZE_TEST_OPTIMIZE_DIGEST)
            {
                fprintf(stderr, "ir-optimize: optimize digest %#018" PRIx64 "\n", test.optimize_digest);
            }
        }
        printf("ir-optimize: %" PRIu64 " checks, %" PRIu64 " failures\n", test.checks, test.failures);
        result = test.failures == 0 ? 0 : 1;
    }
    else
    {
        fprintf(stderr, "usage: test-ir-optimize [--seed N] [--print-text]\n");
    }
    return result;
}

#endif
