// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Selector tests: the cover's frozen digest and its costs' definition, exact effective-use handoff and
// target/form validation. Native execution against independent C arithmetic runs in a child; a bad instruction or
// address fails the test. The backend unit owns these fixtures. The bottom-up rewrite's common checks stay at their
// original include point for the checker's code-certificate corpus. No arbitrary external IR or machine code runs.

#include <stdio.h>
#include <inttypes.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>
#if BUSTER_IN_UNIT(BUSTER_UNIT_BACKEND)
// The digest and count of every plan the fixtures select (tier1_select_test_digest), frozen on a tree where both host
// paths still agreed on every plan (#2924). A change to any cover shows here; once the change is checked, set them to
// the values test-tier1-select prints.
#define BUSTER_TIER1_SELECT_TEST_PLAN_DIGEST UINT64_C(0x1a747cdc8a3c7aba)
#define BUSTER_TIER1_SELECT_TEST_PLANS UINT64_C(6145)

typedef struct Tier1SelectTest Tier1SelectTest;
struct Tier1SelectTest
{
    uint64_t checks;
    uint64_t failures;
    // Every plan the generated and walked fixtures select, folded (tier1_select_test_digest): the default seed's must be
    // BUSTER_TIER1_SELECT_TEST_PLAN_DIGEST, taken where both host paths still agreed (#2924).
    uint64_t plan_digest;
    uint64_t plans_digested;
    uint8_t* executable;
    uint8_t* allowed;
    const uint8_t* native_allowed;
    uint64_t native_skipped;
    uint64_t emitted_records[3];
    uint64_t unknown_costs[3];
    // #221: the records whose forms x86_semantics.c doesn't cover, which the effects' consumers (the scheduler, #172)
    // need of each record Tier 1 emits; and the first such form.
    uint64_t uncovered[3];
    uint16_t uncovered_form;
    uint64_t missing_columns[3][X86_COST_COLUMN_COUNT];
    // #181: the records without a Zen 5 row that accounts for every column (x86_zen5_accounts), and the first's form.
    uint64_t incomplete[3];
    uint16_t incomplete_form;
    bool manifest;
};

static void tier1_select_test_expect(Tier1SelectTest* test, bool passed, const char* label)
{
    test->checks += 1;
    if (!passed)
    {
        if (test->failures < 20)
        {
            fprintf(stderr, "test-tier1-select: %s\n", label);
        }
        test->failures += 1;
    }
}

static uint64_t tier1_select_test_random(uint64_t* state)
{
    uint64_t value = *state;
    value ^= value << 13;
    value ^= value >> 7;
    value ^= value << 17;
    *state = value;
    return value;
}

static uint64_t tier1_select_test_binary(X86Operation operation, uint32_t width, uint64_t a, uint64_t b)
{
    const uint64_t mask = width == 4 ? UINT32_MAX : UINT64_MAX;
    uint64_t result = 0;
    a &= mask;
    b &= mask;
    switch (operation)
    {
    case X86_OPERATION_ADD:
        result = a + b;
        break;
    case X86_OPERATION_SUB:
        result = a - b;
        break;
    case X86_OPERATION_IMUL:
        result = a * b;
        break;
    case X86_OPERATION_AND:
        result = a & b;
        break;
    case X86_OPERATION_OR:
        result = a | b;
        break;
    case X86_OPERATION_XOR:
        result = a ^ b;
        break;
    case X86_OPERATION_SHL:
        result = a << (b & (width * 8 - 1));
        break;
    case X86_OPERATION_SHR:
        result = a >> (b & (width * 8 - 1));
        break;
    case X86_OPERATION_SAR:
    {
        const uint32_t shift = (uint32_t)b & (width * 8 - 1);
        const uint64_t sign = a >> (width * 8 - 1);
        result = (a >> shift) | (shift != 0 && sign != 0 ? mask << (width * 8 - shift) : 0);
        break;
    }
    default:
        break;
    }
    return result & mask;
}

static bool tier1_select_test_compare(uint32_t condition, uint32_t width, uint64_t a, uint64_t b)
{
    const uint64_t mask = width == 4 ? UINT32_MAX : UINT64_MAX;
    const uint64_t sign = UINT64_C(1) << (width * 8 - 1);
    a &= mask;
    b &= mask;
    bool result = false;
    switch (condition)
    {
    case 0:
        result = a == b;
        break;
    case 1:
        result = a != b;
        break;
    case 2:
        result = (a ^ sign) < (b ^ sign);
        break;
    case 3:
        result = (a ^ sign) <= (b ^ sign);
        break;
    case 4:
        result = (a ^ sign) > (b ^ sign);
        break;
    case 5:
        result = (a ^ sign) >= (b ^ sign);
        break;
    case 6:
        result = a < b;
        break;
    case 7:
        result = a <= b;
        break;
    case 8:
        result = a > b;
        break;
    case 9:
        result = a >= b;
        break;
    }
    return result;
}

static const char* const tier1_select_test_origins[] = {"plan", "expansion", "wrapper"};
static const char* const tier1_select_test_cost_columns[] = {"latency", "throughput", "retired_ops", "flags_latency", "load_extra", "fp_ops", "pipes"};

// The records [selected_first, selected_end) are the selection's, the others the test's wrapper around them.
static bool tier1_select_test_load_records(Tier1SelectTest* test, const X86Instruction* records, uint32_t count, uint32_t selected_first, uint32_t selected_end, bool plan)
{
    const uint32_t valid = x86_target_validate(test->allowed, records, count);
    tier1_select_test_expect(test, valid == count, "record valid and eligible for x86-64 baseline");
    for (uint32_t i = 0; i < valid; i += 1)
    {
        const uint32_t origin = i < selected_first || i >= selected_end ? 2 : plan ? 0 : 1;
        test->emitted_records[origin] += 1;
        const bool covered = x86_effects(records[i].form)->operation != X86_OPERATION_NONE;
        test->uncovered_form = !covered && test->uncovered[0] + test->uncovered[1] + test->uncovered[2] == 0 ? records[i].form : test->uncovered_form;
        test->uncovered[origin] += !covered;
        const uint8_t id = x86_zen5_id(&records[i]);
        test->unknown_costs[origin] += id == 0;
        const bool complete = x86_zen5_accounts(id, BUSTER_X86_COST_ALL_COLUMNS);
        test->incomplete_form = !complete && origin != 2 && test->incomplete[0] + test->incomplete[1] == 0 ? records[i].form : test->incomplete_form;
        test->incomplete[origin] += !complete;
        uint16_t costs[X86_COST_COLUMN_COUNT];
        for (uint32_t column = 0; column < X86_COST_COLUMN_COUNT; column += 1)
        {
            x86_zen5_lookup(&id, 1, (X86CostColumn)column, &costs[column]);
            test->missing_columns[origin][column] += costs[column] == BUSTER_X86_COST_UNKNOWN;
        }
        if (test->manifest)
        {
            const X86Instruction record = records[i];
            printf("%s,%" PRIu64 ",%u,%s,%u,%u,%u,%u,%u,%u,%d,%d,%u", tier1_select_test_origins[origin], test->emitted_records[origin], record.form, x86_form_description(record.form)->mnemonic, record.mode, record.reg, record.rm, record.index, record.vvvv, record.decorations, record.immediate, record.displacement, id);
            for (uint32_t column = 0; column < X86_COST_COLUMN_COUNT; column += 1)
            {
                printf(",%u", costs[column]);
            }
            printf("\n");
        }
    }
    bool ready = valid == count && mprotect(test->executable, 4096, PROT_READ | PROT_WRITE) == 0;
    if (ready)
    {
        ready = x86_encode(records, count, test->executable, 4096, 0, 0) > 0;
        ready = ready && mprotect(test->executable, 4096, PROT_READ | PROT_EXEC) == 0;
    }
    tier1_select_test_expect(test, ready, "encode and protect native function");
    if (ready && test->native_allowed != 0 && x86_target_validate(test->native_allowed, records, count) != count)
    {
        test->native_skipped += 1;
        ready = false;
    }
    return ready;
}

static bool tier1_select_test_load_code(Tier1SelectTest* test, const X86Instruction* records, uint32_t count, uint32_t selected_count, bool plan)
{
    return tier1_select_test_load_records(test, records, count, 0, selected_count, plan);
}

// A node's records with its immediate's form chosen, as the emitters' batch chooses it (a batch of one).
static Tier1SelectRecords tier1_select_test_expand(Tier1SelectTest* test, const Tier1SelectHoles* holes)
{
    Tier1SelectRecords chosen = tier1_select_expand(holes);
    Tier1SelectRequests requests = { 0 };
    tier1_select_requests_add(&requests, &chosen, 0, chosen.records);
    tier1_select_requests_flush(&requests, chosen.records);
    tier1_select_test_expect(test, !chosen.overflowed && chosen.count <= BUSTER_TIER1_SELECT_RECORDS_PER_NODE, "a rule's sequence fits a node's room");
    return chosen;
}

// Generated functions have no compiler-emitted UBSan function metadata before their entry point.
static __attribute__((no_sanitize("function"))) uint64_t tier1_select_test_call(Tier1SelectTest* test, uint64_t a, uint64_t b, uint64_t c)
{
    uint64_t (*function)(uint64_t, uint64_t, uint64_t);
    memcpy(&function, &test->executable, sizeof(function));
    return function(a, b, c);
}

static void tier1_select_test_holes(Tier1SelectTest* test, const Tier1SelectHoles* holes, uint64_t* random)
{
    Tier1SelectRecords selected = tier1_select_test_expand(test, holes);
    X86Instruction records[16];
    uint32_t count = selected.count;
    memcpy(records, selected.records, count * sizeof(*records));
    records[count++] = tier1_select_move(8, X86_REGISTER_RAX, holes->destination);
    records[count++] = (X86Instruction){ .form = X86_FORM_RET };
    if (tier1_select_test_load_code(test, records, count, selected.count, false))
    {
        for (uint32_t sample = 0; sample < 32; sample += 1)
        {
            const uint64_t a = sample < 4 ? (UINT64_MAX >> sample) : tier1_select_test_random(random);
            const uint64_t b = sample < 4 ? (sample == 0 ? UINT64_MAX : 0) : tier1_select_test_random(random);
            const uint64_t c = tier1_select_test_random(random);
            const uint64_t mask = holes->width == 4 ? UINT32_MAX : UINT64_MAX;
            uint64_t expected = 0;
            switch (holes->rule)
            {
            case TIER1_RULE_CONSTANT:
                expected = holes->immediate & mask;
                break;
            case TIER1_RULE_REGISTER:
                expected = tier1_select_test_binary(holes->operation, holes->width, a, b);
                break;
            case TIER1_RULE_IMMEDIATE:
                expected = tier1_select_test_binary(holes->operation, holes->width, a, holes->immediate);
                break;
            case TIER1_RULE_MULTIPLY_SHIFT:
                expected = (a * (UINT64_C(1) << holes->scale)) & mask;
                break;
            case TIER1_RULE_LEA_ADD:
            case TIER1_RULE_LEA_SHIFT:
            case TIER1_RULE_MULTIPLY_LEA:
                expected = (a + (holes->rule == TIER1_RULE_MULTIPLY_LEA ? a : b) * (UINT64_C(1) << holes->scale)) & mask;
                break;
            case TIER1_RULE_COMPARE:
            case TIER1_RULE_COMPARE_IMMEDIATE:
                expected = tier1_select_test_compare(holes->condition, holes->width, a, holes->compare_immediate ? holes->immediate : b);
                break;
            case TIER1_RULE_SELECT:
                expected = ((uint32_t)a != 0 ? b : c) & mask;
                break;
            default:
                tier1_select_test_expect(test, false, "test oracle covers rule");
                break;
            }
            const uint64_t actual = tier1_select_test_call(test, a, b, c);
            if (actual != expected && test->failures < 20)
            {
                fprintf(stderr, "rule=%u op=%u width=%u dst=%u cond=%u imm=%016" PRIx64 " a=%016" PRIx64 " b=%016" PRIx64 " actual=%016" PRIx64 " expected=%016" PRIx64 "\n", holes->rule, holes->operation, holes->width, holes->destination, holes->condition, holes->immediate, a, b, actual, expected);
            }
            tier1_select_test_expect(test, actual == expected, "generated result agrees with C arithmetic");
        }
    }
}

static void tier1_select_test_patterns(Tier1SelectTest* test)
{
    static const uint64_t immediates[] =
    {
        0,
        1,
        127,
        128,
        255,
        256,
        UINT64_MAX - 127,
        UINT64_MAX - 128,
        UINT64_MAX,
        INT32_MAX,
        (uint64_t)(int64_t)INT32_MIN,
        UINT32_MAX,
        UINT64_C(1) << 32,
        UINT64_C(1) << 63,
    };
    static const X86Operation operations[] =
    {
        X86_OPERATION_ADD,
        X86_OPERATION_SUB,
        X86_OPERATION_IMUL,
        X86_OPERATION_AND,
        X86_OPERATION_OR,
        X86_OPERATION_XOR,
    };
    static const uint8_t destinations[] =
    {
        X86_REGISTER_RAX,
        X86_REGISTER_RDI,
        X86_REGISTER_RSI,
        X86_REGISTER_RDX,
        X86_REGISTER_R8,
    };
    uint64_t random = UINT64_C(0xb48e7d2f9439a019);
    for (uint32_t width = 4; width <= 8; width += 4)
    {
        for (uint32_t d = 0; d < BUSTER_ARRAY_LENGTH(destinations); d += 1)
        {
            Tier1SelectHoles holes =
            {
                .width = (uint8_t)width,
                .destination = destinations[d],
                .left = X86_REGISTER_RDI,
                .right = X86_REGISTER_RSI,
                .third = X86_REGISTER_RDX,
            };
            for (uint32_t op = 0; op < BUSTER_ARRAY_LENGTH(operations); op += 1)
            {
                holes.rule = TIER1_RULE_REGISTER;
                holes.operation = operations[op];
                tier1_select_test_holes(test, &holes, &random);
            }
            for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(immediates); i += 1)
            {
                holes.immediate = width == 4 ? (uint32_t)immediates[i] : immediates[i];
                holes.rule = TIER1_RULE_CONSTANT;
                tier1_select_test_holes(test, &holes, &random);
                if (tier1_select_immediate_fits(width, holes.immediate))
                {
                    for (uint32_t op = 0; op < BUSTER_ARRAY_LENGTH(operations); op += 1)
                    {
                        holes.rule = TIER1_RULE_IMMEDIATE;
                        holes.operation = operations[op];
                        tier1_select_test_holes(test, &holes, &random);
                    }
                    for (uint32_t condition = 0; condition < 10; condition += 1)
                    {
                        holes.rule = TIER1_RULE_COMPARE_IMMEDIATE;
                        holes.condition = (uint8_t)condition;
                        holes.compare_immediate = true;
                        tier1_select_test_holes(test, &holes, &random);
                    }
                }
            }
            holes.compare_immediate = false;
            for (uint32_t condition = 0; condition < 10; condition += 1)
            {
                holes.rule = TIER1_RULE_COMPARE;
                holes.condition = (uint8_t)condition;
                tier1_select_test_holes(test, &holes, &random);
            }
            holes.rule = TIER1_RULE_SELECT;
            tier1_select_test_holes(test, &holes, &random);
            for (uint32_t scale = 0; scale < 4; scale += 1)
            {
                holes.scale = (uint8_t)scale;
                holes.memory = (X86Instruction)
                {
                    .rm = X86_REGISTER_RDI,
                    .index = X86_REGISTER_RSI,
                    .mode = (uint8_t)BUSTER_X86_MEMORY_BASE_INDEX(scale),
                };
                holes.rule = TIER1_RULE_LEA_SHIFT;
                tier1_select_test_holes(test, &holes, &random);
                holes.rule = TIER1_RULE_MULTIPLY_LEA;
                holes.memory.index = X86_REGISTER_RDI;
                tier1_select_test_holes(test, &holes, &random);
            }
            for (uint32_t shift = 0; shift < width * 8; shift += 1)
            {
                holes.rule = TIER1_RULE_MULTIPLY_SHIFT;
                holes.scale = (uint8_t)shift;
                tier1_select_test_holes(test, &holes, &random);
                holes.rule = TIER1_RULE_IMMEDIATE;
                holes.immediate = shift;
                for (uint32_t operation = X86_OPERATION_SHL; operation <= X86_OPERATION_SAR; operation += 1)
                {
                    holes.operation = (X86Operation)operation;
                    tier1_select_test_holes(test, &holes, &random);
                }
            }
        }
    }
}

// A load, a load's memory operand of each operation and a store, by a base and an index, its destination elsewhere, the
// base's, the index's or (an operation's) its left operand's. A commutative operation's is two records at most and never
// the scratch register's (#2602): where the destination is in the address, it loads into it, then takes the left.
static void tier1_select_test_memory(Tier1SelectTest* test)
{
    uint8_t bytes[512];
    uint8_t expected[512];
    uint64_t random = UINT64_C(0x4e97a1cbb0f7d329);
    const uint8_t destinations[] =
    {
        X86_REGISTER_RAX,
        X86_REGISTER_RDI,
        X86_REGISTER_RSI,
        X86_REGISTER_RDX,
    };
    static const X86Operation operations[] =
    {
        X86_OPERATION_SUB,
        X86_OPERATION_ADD,
        X86_OPERATION_AND,
        X86_OPERATION_OR,
        X86_OPERATION_XOR,
        X86_OPERATION_IMUL,
    };
    for (uint32_t i = 0; i < sizeof(bytes); i += 1)
    {
        bytes[i] = (uint8_t)tier1_select_test_random(&random);
    }
    for (uint32_t width = 4; width <= 8; width += 4)
    {
        for (uint32_t d = 0; d < BUSTER_ARRAY_LENGTH(destinations); d += 1)
        {
            for (uint32_t scale = 0; scale < 4; scale += 1)
            {
                for (uint32_t step = 0; step < 2 + BUSTER_ARRAY_LENGTH(operations); step += 1)
                {
                    const uint32_t mode = step == 0 ? 0 : step == 1 ? 2 : 1;
                    const X86Operation operation = mode == 1 ? operations[step - 2] : X86_OPERATION_SUB;
                    Tier1SelectHoles holes =
                    {
                        .rule = mode == 0 ? TIER1_RULE_LOAD_ADDRESS : mode == 1 ? TIER1_RULE_LOAD_OPERAND : TIER1_RULE_STORE_ADDRESS,
                        .operation = operation,
                        .memory =
                        {
                            .displacement = -17,
                            .rm = X86_REGISTER_RDI,
                            .index = X86_REGISTER_RSI,
                            .mode = (uint8_t)BUSTER_X86_MEMORY_BASE_INDEX(scale),
                        },
                        .width = (uint8_t)width,
                        .destination = destinations[d],
                        .left = X86_REGISTER_RDX,
                        .right = X86_REGISTER_RDX,
                    };
                    Tier1SelectRecords selected = tier1_select_test_expand(test, &holes);
                    if (mode == 1 && operation != X86_OPERATION_SUB)
                    {
                        bool scratched = false;
                        for (uint32_t r = 0; r < selected.count; r += 1)
                        {
                            scratched |= selected.records[r].reg == BUSTER_TIER1_SELECT_SCRATCH || selected.records[r].rm == BUSTER_TIER1_SELECT_SCRATCH ||
                                         selected.records[r].index == BUSTER_TIER1_SELECT_SCRATCH;
                        }
                        const uint32_t wanted = holes.destination == holes.left ? 1 : 2;
                        tier1_select_test_expect(test, selected.count == wanted && !scratched, "a commutative memory operand is one record in its left's register and two elsewhere, without the scratch register");
                    }
                    X86Instruction records[16];
                    uint32_t count = selected.count;
                    memcpy(records, selected.records, count * sizeof(*records));
                    if (mode != 2)
                    {
                        records[count++] = tier1_select_move(8, X86_REGISTER_RAX, holes.destination);
                    }
                    records[count++] = (X86Instruction){ .form = X86_FORM_RET };
                    if (tier1_select_test_load_code(test, records, count, selected.count, false))
                    {
                        for (uint32_t index = 0; index < 16; index += 1)
                        {
                            const uint64_t value = tier1_select_test_random(&random);
                            const uint32_t offset = 128 + (index << scale) - 17;
                            uint64_t loaded = 0;
                            memcpy(&loaded, bytes + offset, width);
                            memcpy(expected, bytes, sizeof(bytes));
                            if (mode == 2)
                            {
                                memcpy(expected + offset, &value, width);
                            }
                            const uint64_t actual = tier1_select_test_call(test, (uintptr_t)(bytes + 128), index, value);
                            const uint64_t wanted = mode == 0 ? loaded : tier1_select_test_binary(operation, width, value, loaded);
                            tier1_select_test_expect(test, mode == 2 || actual == wanted, "folded memory operand including register/address overlap");
                            tier1_select_test_expect(test, memcmp(expected, bytes, sizeof(bytes)) == 0, "exact memory access width and store position");
                        }
                    }
                }
            }
        }
    }
}

static void tier1_select_test_branches(Tier1SelectTest* test)
{
    uint64_t random = UINT64_C(0xb477306e65f901e7);
    for (uint32_t width = 4; width <= 8; width += 4)
    {
        for (uint32_t condition = 0; condition < 10; condition += 1)
        {
            for (uint32_t immediate = 0; immediate < 2; immediate += 1)
            {
                const Tier1SelectHoles holes =
                {
                    .rule = TIER1_RULE_BRANCH_COMPARE,
                    .width = (uint8_t)width,
                    .left = X86_REGISTER_RDI,
                    .right = X86_REGISTER_RSI,
                    .condition = (uint8_t)condition,
                    .compare_immediate = immediate != 0,
                };
                Tier1SelectRecords selected = tier1_select_test_expand(test, &holes);
                X86Instruction records[7];
                memcpy(records, selected.records, 3 * sizeof(*records));
                records[3] = (X86Instruction){ .immediate = 11, .rm = X86_REGISTER_RAX, .form = X86_FORM_MOV_R32_IMM32 };
                records[4] = (X86Instruction){ .form = X86_FORM_RET };
                records[5] = (X86Instruction){ .immediate = 22, .rm = X86_REGISTER_RAX, .form = X86_FORM_MOV_R32_IMM32 };
                records[6] = (X86Instruction){ .form = X86_FORM_RET };
                const uint32_t branches[] = {1, 2};
                const uint32_t targets[] = {3, 5};
                uint32_t offsets[7];
                const BranchSizingCheck check = branch_sizing_validate(records, 7, branches, targets, 2);
                tier1_select_test_expect(test, check.error == BRANCH_SIZING_OK, "fused compare/branch sizing input");
                const BranchSizing sizing = size_branches(records, 7, branches, targets, 2, offsets);
                tier1_select_test_expect(test, sizing.error == BRANCH_SIZING_OK, "fused compare/branch sized");
                if (sizing.error == BRANCH_SIZING_OK && tier1_select_test_load_code(test, records, 7, selected.count, false))
                {
                    for (uint32_t sample = 0; sample < 64; sample += 1)
                    {
                        const uint64_t a = sample < 2 ? sample : tier1_select_test_random(&random);
                        const uint64_t b = sample < 2 ? 0 : tier1_select_test_random(&random);
                        const uint64_t expected = tier1_select_test_compare(condition, width, a, immediate != 0 ? 0 : b) ? 11 : 22;
                        tier1_select_test_expect(test, tier1_select_test_call(test, a, b, 0) == expected, "fused compare and branch executes with exact flags");
                    }
                }
            }
        }
    }
}

static void tier1_select_test_node(IrFunction* function, uint32_t i, uint8_t op, uint8_t type, uint32_t a, uint32_t b, uint32_t c)
{
    function->op[i] = op;
    function->type[i] = type;
    function->a[i] = a;
    function->b[i] = b;
    function->c[i] = c;
}

// An intrinsic of BMI (#141) of operands of `bits` bits, as the instructions' pseudocode has it, independently of the IR's
// interpreter: pdep and pext through the mask's set bits from its lowest, bzhi and bextr by the bits of the control's
// bytes they keep; the bit operations (#1374) bit by bit and byte by byte, bsf's and bsr's of 0 the width, as the
// others' (which the fixtures' operands never are); the signed overflows (#1385) by the host compiler's builtins on the
// width's signed integers.
static uint64_t tier1_select_test_intrinsic(uint32_t operation, uint32_t bits, uint64_t a, uint64_t b)
{
    uint64_t result = 0;
    if (operation >= BUSTER_IR_INTRINSIC_SADDO && operation <= BUSTER_IR_INTRINSIC_SMULO && bits == 32)
    {
        int32_t sum = 0;
        const int32_t x = (int32_t)(uint32_t)a;
        const int32_t y = (int32_t)(uint32_t)b;
        result = operation == BUSTER_IR_INTRINSIC_SADDO   ? __builtin_add_overflow(x, y, &sum)
                 : operation == BUSTER_IR_INTRINSIC_SSUBO ? __builtin_sub_overflow(x, y, &sum)
                                                          : __builtin_mul_overflow(x, y, &sum);
    }
    else if (operation >= BUSTER_IR_INTRINSIC_SADDO && operation <= BUSTER_IR_INTRINSIC_SMULO)
    {
        int64_t sum = 0;
        const int64_t x = (int64_t)a;
        const int64_t y = (int64_t)b;
        result = operation == BUSTER_IR_INTRINSIC_SADDO   ? __builtin_add_overflow(x, y, &sum)
                 : operation == BUSTER_IR_INTRINSIC_SSUBO ? __builtin_sub_overflow(x, y, &sum)
                                                          : __builtin_mul_overflow(x, y, &sum);
    }
    else if (operation >= BUSTER_IR_INTRINSIC_TZCNT && operation <= BUSTER_IR_INTRINSIC_BSR)
    {
        const bool trailing = operation == BUSTER_IR_INTRINSIC_TZCNT || operation == BUSTER_IR_INTRINSIC_BSF;
        uint32_t zeros = 0;
        while (zeros < bits && ((a >> (trailing ? zeros : bits - 1 - zeros)) & 1) == 0)
        {
            zeros += 1;
        }
        result = operation == BUSTER_IR_INTRINSIC_BSR && zeros < bits ? bits - 1 - zeros : zeros;
    }
    else if (operation == BUSTER_IR_INTRINSIC_POPCNT)
    {
        for (uint32_t bit = 0; bit < bits; bit += 1)
        {
            result += (a >> bit) & 1;
        }
    }
    else if (operation == BUSTER_IR_INTRINSIC_BSWAP)
    {
        for (uint32_t byte = 0; byte < bits / 8; byte += 1)
        {
            result |= ((a >> (8 * byte)) & 0xff) << (bits - 8 - 8 * byte);
        }
    }
    else if (operation == BUSTER_IR_INTRINSIC_PDEP || operation == BUSTER_IR_INTRINSIC_PEXT)
    {
        uint64_t bit = 1;
        for (uint64_t mask = b; mask != 0; mask &= mask - 1)
        {
            const uint64_t lowest = mask & (0 - mask);
            const bool set = operation == BUSTER_IR_INTRINSIC_PDEP ? (a & bit) != 0 : (a & lowest) != 0;
            result |= set ? (operation == BUSTER_IR_INTRINSIC_PDEP ? lowest : bit) : 0;
            bit <<= 1;
        }
    }
    else
    {
        const uint32_t start = operation == BUSTER_IR_INTRINSIC_BEXTR ? (uint32_t)(b & 0xff) : 0;
        const uint32_t length = operation == BUSTER_IR_INTRINSIC_BEXTR ? (uint32_t)((b >> 8) & 0xff) : (uint32_t)(b & 0xff);
        for (uint32_t k = 0; k < length && start + k < bits; k += 1)
        {
            result |= ((a >> (start + k)) & 1) << k;
        }
    }
    return result;
}

// Independent, deliberately direct evaluator for the generated single-block integer fixtures. It never consults a
// selection rule, pattern or physical register. Types, operand IDs and memory accesses come only from the original IR.
static uint64_t tier1_select_test_interpret(const IrFunction* function, uint64_t a, uint64_t b, uint64_t c)
{
    uint64_t values[512] = {0};
    const uint64_t arguments[3] = {a, b, c};
    uint64_t result = 0;
    assert(function->instruction_count <= BUSTER_ARRAY_LENGTH(values));
    for (uint32_t i = 0; i < function->instruction_count; i += 1)
    {
        const uint32_t left = function->a[i];
        const uint32_t right = function->b[i];
        const uint32_t third = function->c[i];
        const uint32_t bits = ir_type_bits[function->type[i]];
        const uint32_t width = (bits + 7) / 8;
        const uint64_t mask = bits < 64 ? (UINT64_C(1) << bits) - 1 : UINT64_MAX;
        switch (function->op[i])
        {
        case IR_PARAM:
            values[i] = arguments[left];
            break;
        case IR_CONST:
            values[i] = function->constants[left].low;
            break;
        case IR_COPY:
        case IR_BITCAST:
        case IR_TRUNC:
        case IR_ZEXT:
        case IR_INTTOPTR:
        case IR_PTRTOINT:
            values[i] = values[left];
            break;
        case IR_SEXT:
        {
            const uint32_t source_bits = ir_type_bits[function->type[left]];
            const uint64_t sign = UINT64_C(1) << (source_bits - 1);
            values[i] = (values[left] ^ sign) - sign;
            break;
        }
        case IR_ADD:
            values[i] = values[left] + values[right];
            break;
        case IR_SUB:
            values[i] = values[left] - values[right];
            break;
        case IR_MUL:
            values[i] = values[left] * values[right];
            break;
        case IR_AND:
            values[i] = values[left] & values[right];
            break;
        case IR_OR:
            values[i] = values[left] | values[right];
            break;
        case IR_XOR:
            values[i] = values[left] ^ values[right];
            break;
        case IR_SHL:
            values[i] = values[left] << values[right];
            break;
        case IR_UDIV:
            values[i] = values[left] / values[right];
            break;
        case IR_UREM:
            values[i] = values[left] % values[right];
            break;
        case IR_SDIV:
        case IR_SREM:
        {
            const uint64_t sign = UINT64_C(1) << (bits - 1);
            const int64_t dividend = (int64_t)((values[left] ^ sign) - sign);
            const int64_t divisor = (int64_t)((values[right] ^ sign) - sign);
            values[i] = (uint64_t)(function->op[i] == IR_SDIV ? dividend / divisor : dividend % divisor);
            break;
        }
        case IR_NEG:
            values[i] = 0 - values[left];
            break;
        case IR_NOT:
            values[i] = ~values[left];
            break;
        case IR_ICMP:
            values[i] = tier1_select_test_compare(third, tier1_select_width(function->type[left]), values[left], values[right]);
            break;
        case IR_SELECT:
            values[i] = values[left] != 0 ? values[right] : values[third];
            break;
        case IR_ADDRESS:
            values[i] = values[left] + (right == BUSTER_IR_NONE ? 0 : values[right] * function->addresses[third].scale) + (uint64_t)function->addresses[third].offset;
            break;
        case IR_LOAD:
            memcpy(&values[i], (const void*)(uintptr_t)values[left], width);
            break;
        case IR_STORE:
            memcpy((void*)(uintptr_t)values[left], &values[right], (ir_type_bits[function->type[right]] + 7) / 8);
            break;
        case IR_RET:
            result = left == BUSTER_IR_NONE ? 0 : values[left];
            break;
        case IR_FENCE:
            // One thread's accesses in program order, as this runs them: nothing to do. A fence orders other threads' views
            // of them (#1059).
            break;
        case IR_INTRINSIC:
            values[i] = tier1_select_test_intrinsic(third, bits, values[left] & mask, right != BUSTER_IR_NONE ? values[right] & mask : 0);
            break;
        case IR_ATOMIC_RMW:
        {
            // An atomic read/modify/write (#1059), as one thread runs it: the old value, and the operand, the sum, or (a
            // compare-exchange's) the desired value where the old one is the expected one, the old one where it isn't,
            // stored.
            uint64_t old = 0;
            memcpy(&old, (const void*)(uintptr_t)values[left], width);
            const uint32_t operation = function->flags[i] & BUSTER_IR_RMW_OPERATION;
            const uint64_t written = operation == BUSTER_IR_RMW_ADD       ? old + values[right]
                                     : operation == BUSTER_IR_RMW_COMPARE ? (old == values[right] ? values[third] : old)
                                                                          : values[right];
            memcpy((void*)(uintptr_t)values[left], &written, width);
            values[i] = old;
            break;
        }
        default:
            assert(false);
            break;
        }
        values[i] &= mask;
    }
    return result;
}

static uint64_t tier1_select_test_fold(uint64_t digest, const void* bytes, uint64_t count)
{
    const uint8_t* byte = bytes;
    for (uint64_t i = 0; i < count; i += 1)
    {
        digest = (digest ^ byte[i]) * UINT64_C(0x100000001b3);
    }
    return digest;
}

// Folds `plan`'s cover into the test's digest: each node's pattern, field by field, its coverage, cost and effective
// uses, and the plan's estimated cost: the fields tier1_select_test_plans_equal compares.
static void tier1_select_test_digest(Tier1SelectTest* test, const Tier1SelectPlan* plan)
{
    const uint32_t count = plan->function->instruction_count;
    uint64_t digest = test->plan_digest == 0 ? UINT64_C(0xcbf29ce484222325) : test->plan_digest;
    digest = tier1_select_test_fold(digest, &count, sizeof(count));
    digest = tier1_select_test_fold(digest, &plan->estimated_cost, sizeof(plan->estimated_cost));
    digest = tier1_select_test_fold(digest, &plan->effective_use_count, sizeof(plan->effective_use_count));
    for (uint32_t node = 0; node < count; node += 1)
    {
        const Tier1SelectPattern* p = &plan->patterns[node];
        const uint64_t fields[] = { p->immediate, (uint64_t)(int64_t)p->displacement, p->stack_object, p->rule, p->operation, p->width, p->source_width, p->storage_width,
                                    p->condition, p->scale, p->fold_count, p->intrinsic_cost, p->compare_immediate, p->compare_memory, p->sign_result, p->nops, p->rip,
                                    plan->covered[node], plan->costs[node], plan->effective_use_offsets[node] };
        digest = tier1_select_test_fold(digest, p->values, sizeof(p->values));
        digest = tier1_select_test_fold(digest, fields, sizeof(fields));
    }
    digest = tier1_select_test_fold(digest, plan->effective_use_values, (uint64_t)plan->effective_use_count * sizeof(uint32_t));
    test->plan_digest = digest;
    test->plans_digested += 1;
}

// Whether two plans of one function are the same, field by field, excluding the host kernel choice. Their arenas'
// bytes may differ by alignment where they start. Both costed paths must publish the same cover and effective uses.
static bool tier1_select_test_plans_equal(const Tier1SelectPlan* a, const Tier1SelectPlan* b)
{
    const uint32_t count = a->function->instruction_count;
    bool equal = a->function == b->function && a->function_verified == b->function_verified && a->estimated_cost == b->estimated_cost && a->effective_use_count == b->effective_use_count &&
                 a->symbol_access == b->symbol_access && a->symbol_count == b->symbol_count && a->unsigned_qword_forms == b->unsigned_qword_forms;
    for (uint32_t node = 0; equal && node < count; node += 1)
    {
        const Tier1SelectPattern* p = &a->patterns[node];
        const Tier1SelectPattern* q = &b->patterns[node];
        equal = p->immediate == q->immediate && memcmp(p->values, q->values, sizeof(p->values)) == 0 && p->displacement == q->displacement &&
                p->stack_object == q->stack_object && p->rule == q->rule && p->operation == q->operation && p->width == q->width &&
                p->source_width == q->source_width && p->storage_width == q->storage_width && p->condition == q->condition && p->scale == q->scale && p->fold_count == q->fold_count &&
                p->intrinsic_cost == q->intrinsic_cost && p->compare_immediate == q->compare_immediate && p->compare_memory == q->compare_memory && p->sign_result == q->sign_result && p->nops == q->nops &&
                p->rip == q->rip;
        equal = equal && a->covered[node] == b->covered[node] && a->costs[node] == b->costs[node] && a->effective_use_offsets[node] == b->effective_use_offsets[node];
    }
    equal = equal && a->effective_use_offsets[count] == b->effective_use_offsets[count];
    equal = equal && (a->effective_use_count == 0 || memcmp(a->effective_use_values, b->effective_use_values, (size_t)a->effective_use_count * sizeof(uint32_t)) == 0);
    return equal;
}

// Plans the verified `function` again by `plan`'s path, by tier1_select_plan with `verify` and otherwise by
// tier1_select_plan_verified: whether that gives `plan`'s plan. It leaves nothing on the arenas.
static bool tier1_select_test_plan_again(const IrFunction* function, const IrDominance* dominance, const Tier1SelectPlan* plan, bool verify, Arena* output, Arena* scratch)
{
    const uint64_t mark = output->length;
    const uint64_t scratch_mark = scratch->length;
    Tier1SelectPlan again;
    uint32_t node = BUSTER_IR_NONE;
    const Tier1SelectError error = verify ? tier1_select_plan_access(function, dominance, plan->symbol_access, plan->symbol_count, plan->unsigned_qword_forms, output, scratch, &again, &node) :
                                            tier1_select_plan_verified(function, dominance, plan->symbol_access, plan->symbol_count, plan->unsigned_qword_forms, output, scratch, &again, &node);
    const bool equal = error == TIER1_SELECT_OK && scratch->length == scratch_mark && tier1_select_test_plans_equal(plan, &again);
    arena_pop_to(output, mark);
    return equal;
}

static void tier1_select_test_plan_execute(Tier1SelectTest* test, const IrFunction* function, const uint8_t* registers, Arena* output, Arena* scratch)
{
    const uint64_t mark = output->length;
    Tier1SelectPlan plan;
    uint32_t node;
    const Tier1SelectError selected = tier1_select_plan(function, 0, output, scratch, &plan, &node);
    tier1_select_test_expect(test, selected == TIER1_SELECT_OK, "real IR produces a bottom-up cover");
    if (selected == TIER1_SELECT_OK)
    {
        tier1_select_test_digest(test, &plan);
        tier1_select_test_expect(test, tier1_select_test_plan_again(function, 0, &plan, false, output, scratch), "a verified function's plan without verification is the same");
        uint64_t cost = 0;
        for (uint32_t i = 0; i < function->instruction_count; i += 1)
        {
            cost += plan.covered[i] == 0 ? plan.patterns[i].intrinsic_cost : 0;
        }
        tier1_select_test_expect(test, plan.estimated_cost == cost, "the plan costs its emitted patterns");
        uint64_t random = UINT64_C(0x7a87b0c525ee96fb);
        Tier1SelectCode code = {0};
        const Tier1SelectError error = tier1_select_emit(&plan, registers, test->allowed, output, &code, &node);
        tier1_select_test_expect(test, error == TIER1_SELECT_OK, "real plan emits allocated records");
        if (error == TIER1_SELECT_OK)
        {
            uint32_t unknown = 0;
            for (uint32_t r = 0; r < code.count; r += 1)
            {
                tier1_select_test_expect(test, code.cost_ids[r] == x86_zen5_id(&code.records[r]), "actual operand case keeps its exact cost id");
                unknown += code.cost_ids[r] == 0;
            }
            tier1_select_test_expect(test, unknown == code.unknown_costs, "unknown costs stay explicit");
            const bool executable = tier1_select_test_load_code(test, code.records, code.count, code.count, true);
            for (uint32_t sample = 0; executable && sample < 64; sample += 1)
            {
                const uint64_t a = tier1_select_test_random(&random);
                const uint64_t b = tier1_select_test_random(&random);
                const uint64_t c = tier1_select_test_random(&random);
                const uint64_t wanted = tier1_select_test_interpret(function, a, b, c);
                const uint64_t actual = tier1_select_test_call(test, a, b, c);
                tier1_select_test_expect(test, actual == wanted, "selected code executes like the original IR");
            }
        }
    }
    arena_pop_to(output, mark);
}

static void tier1_select_test_plans(Tier1SelectTest* test)
{
    Arena input = arena_reserve(1u << 20);
    Arena output = arena_reserve(8u << 20);
    Arena scratch = arena_reserve(8u << 20);
    const uint32_t lengths[] = {0, 1, 15, 16, 17, 31, 32, 33, 63};
    uint64_t random = UINT64_C(0xf0071bd0c8e47935);
    for (uint32_t width = 4; width <= 8; width += 4)
    {
        for (uint32_t length = 0; length < BUSTER_ARRAY_LENGTH(lengths); length += 1)
        {
            for (uint32_t shape = 0; shape < 2; shape += 1)
            {
                const uint32_t operations = lengths[length];
                const uint32_t n = operations * 2 + 2;
                const uint8_t type = width == 4 ? IR_I32 : IR_I64;
                const IrSizes sizes =
                {
                    .instruction_count = n,
                    .block_count = 1,
                    .constant_count = operations,
                    .parameter_count = 1,
                };
                IrFunction function;
                const IrError created = ir_create(&input, &sizes, &function);
                tier1_select_test_expect(test, created == IR_OK, "create generated IR fixture");
                if (created == IR_OK)
                {
                    function.block_offsets[1] = n;
                    function.result_type = type;
                    function.parameter_types[0] = type;
                    uint8_t registers[512];
                    memset(registers, X86_REGISTER_RAX, sizeof(registers));
                    registers[0] = X86_REGISTER_RDI;
                    tier1_select_test_node(&function, 0, IR_PARAM, type, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
                    uint32_t previous = 0;
                    for (uint32_t op = 0; op < operations; op += 1)
                    {
                        const uint32_t constant = shape == 0 ? op * 2 + 1 : op + 1;
                        const uint32_t arithmetic = shape == 0 ? op * 2 + 2 : operations + op + 1;
                        const uint8_t opcode = shape == 1 ? IR_MUL : (const uint8_t[]){IR_ADD, IR_SUB, IR_MUL, IR_AND, IR_OR, IR_XOR, IR_SHL}[op % 7];
                        uint64_t value = shape == 1 ? UINT64_C(1) << (op % (width * 8)) : tier1_select_test_random(&random);
                        value = opcode == IR_SHL ? value % (width * 8) : value;
                        value = width == 4 ? (uint32_t)value : value;
                        function.constants[op].low = value;
                        tier1_select_test_node(&function, constant, IR_CONST, type, op, BUSTER_IR_NONE, BUSTER_IR_NONE);
                        tier1_select_test_node(&function, arithmetic, opcode, type, shape == 0 ? previous : 0, constant, BUSTER_IR_NONE);
                        registers[constant] = X86_REGISTER_RCX;
                        previous = arithmetic;
                    }
                    tier1_select_test_node(&function, n - 1, IR_RET, IR_VOID, previous, BUSTER_IR_NONE, BUSTER_IR_NONE);
                    tier1_select_test_plan_execute(test, &function, registers, &output, &scratch);
                }
                arena_pop_to(&input, 0);
            }
        }
    }
    arena_release(&scratch);
    arena_release(&output);
    arena_release(&input);
}

// The IR's intrinsics of BMI (#141): pdep, pext, bzhi and bextr of an I32 and an I64 of the parameters a and b in either
// order, or of b's bits within 0x3f3f (a bzhi's index and a bextr's start and length within the width, which random
// values seldom are), into a register of their own or an operand's. Emitted for x86-64-v3 (BMI1 and BMI2), the selected
// code runs natively against the test's evaluator where this machine has both; x86-64's baseline, which has neither,
// refuses each as the target's.
// Every form a vector operation's lanes select (#141's element types: tier1_select_lane_forms, _compares and _blends)
// is one x86 semantics covers, whose effects the code certificate decodes (#939): an uncovered form's conservative
// effects would read and write every register and fail --verify.
static void tier1_select_test_lane_forms(Tier1SelectTest* test)
{
    uint32_t forms = 0;
    uint32_t uncovered = 0;
    for (uint32_t encoding = 0; encoding < 3; encoding += 1)
    {
        for (uint32_t operation = 0; operation < BUSTER_TIER1_VECTOR_OPERATIONS; operation += 1)
        {
            for (uint32_t lane = 0; lane < IR_SIMD_LANE_COUNT; lane += 1)
            {
                for (uint32_t width = 0; width < 3; width += 1)
                {
                    const uint16_t form = tier1_select_lane_forms[encoding][operation][lane][width];
                    forms += form != X86_FORM_NONE;
                    if (form != X86_FORM_NONE && x86_effects(form)->operation == X86_OPERATION_NONE)
                    {
                        fprintf(stderr, "uncovered lane form %s (%u)\n", x86_form_description(form)->mnemonic, form);
                        uncovered += 1;
                    }
                }
            }
        }
    }
    for (uint32_t lane = 0; lane < IR_SIMD_LANE_COUNT; lane += 1)
    {
        for (uint32_t width = 0; width < 3; width += 1)
        {
            const uint16_t candidates[3] = { tier1_select_lane_compares[lane][0][width], tier1_select_lane_compares[lane][1][width], tier1_select_lane_blends[lane][width] };
            for (uint32_t k = 0; k < 3; k += 1)
            {
                forms += candidates[k] != X86_FORM_NONE;
                if (candidates[k] != X86_FORM_NONE && x86_effects(candidates[k])->operation == X86_OPERATION_NONE)
                {
                    fprintf(stderr, "uncovered lane form %s (%u)\n", x86_form_description(candidates[k])->mnemonic, candidates[k]);
                    uncovered += 1;
                }
            }
        }
    }
    tier1_select_test_expect(test, forms != 0 && uncovered == 0, "every form a vector operation's lanes select is one x86 semantics covers");
}

// The masked operations' forms (#1840, BUSTER_TIER1_VECTOR_MASKED_BINARY): every BINARY's but the bitwise ones' and
// every valid LANE_OP's EVEX form at each lanes and width that takes a writemask, under one and zeroing where it may,
// has a complete Zen 5 row, so that the fold never emits a record the model can't cost.
static void tier1_select_test_masked_forms(Tier1SelectTest* test)
{
    uint32_t forms = 0;
    uint32_t incomplete = 0;
    for (uint32_t kind = 0; kind < 2; kind += 1)
    {
        const uint32_t operations = kind == 0 ? BUSTER_TIER1_VECTOR_OPERATIONS : 32;
        for (uint32_t operation = 0; operation < operations; operation += 1)
        {
            const bool bitwise = kind == 0 && operation >= BUSTER_TIER1_VECTOR_AND && operation <= BUSTER_TIER1_VECTOR_XOR;
            for (uint32_t lane = 0; !bitwise && (kind == 0 || ir_lane_op_flags_valid(operation)) && lane < (kind == 0 ? IR_SIMD_LANE_COUNT : 1u); lane += 1)
            {
                for (uint32_t width = 16; width <= 64; width *= 2)
                {
                    const uint16_t form = tier1_select_masked_form(kind == 1, operation, lane, width);
                    const uint8_t evex = form != X86_FORM_NONE ? x86_form_description(form)->evex : 0;
                    for (uint32_t zeroing = 0; (evex & BUSTER_X86_EVEX_MASK) != 0 && zeroing < ((evex & BUSTER_X86_EVEX_ZEROING) != 0 ? 2u : 1u); zeroing += 1)
                    {
                        const X86Instruction record = {
                            .form = form,
                            .reg = 1,
                            .vvvv = 2,
                            .rm = 3,
                            .mode = BUSTER_X86_REGISTER_DIRECT,
                            .decorations = (uint8_t)(1u | (zeroing != 0 ? BUSTER_X86_DECORATION_ZEROING : 0u)),
                        };
                        forms += 1;
                        if (!x86_zen5_accounts(x86_zen5_id(&record), BUSTER_X86_COST_ALL_COLUMNS))
                        {
                            fprintf(stderr, "masked form without a complete Zen 5 row: %s %s\n", ir_form_names[form], zeroing != 0 ? "REGISTER" : "MASKED");
                            incomplete += 1;
                        }
                    }
                }
            }
        }
    }
    tier1_select_test_expect(test, forms != 0 && incomplete == 0, "every masked operation's form has a complete Zen 5 row");
}

// A 16-byte vector's NOT, COMPARE and SELECT at a target without AVX (#1425's review): a NOT is pcmpeqd's every bit and
// pxor, in the destination where the operand is elsewhere and in xmm15 where it is the destination; a COMPARE's and a
// SELECT's records are AVX-512's, which the baseline's allow-list refuses, so that emission refuses the function rather
// than give no records.
static void tier1_select_test_sse_vectors(Tier1SelectTest* test)
{
    uint8_t* baseline = malloc(X86_FORM_COUNT);
    if (baseline != NULL)
    {
        const X86Target base = { .architecture = X86_ARCH_BASELINE };
        x86_target_forms(&base, baseline);
        Tier1SelectHoles complement = {
            .rule = TIER1_RULE_VECTOR,
            .width = 16,
            .scale = BUSTER_TIER1_VECTOR_NOT,
            .sse = true,
            .destination = 1,
            .left = 2,
        };
        const Tier1SelectRecords apart = tier1_select_expand(&complement);
        tier1_select_test_expect(test, apart.count == 2 && apart.records[0].form == X86_FORM_PCMPEQD_X_XM128 && apart.records[0].reg == 1 && apart.records[0].rm == 1 &&
                                     apart.records[1].form == X86_FORM_PXOR_X_XM128 && apart.records[1].reg == 1 && apart.records[1].rm == 2,
                                 "an SSE vector NOT into another register is pcmpeqd of the destination and pxor of the operand");
        complement.left = 1;
        const Tier1SelectRecords same = tier1_select_expand(&complement);
        tier1_select_test_expect(test, same.count == 2 && same.records[0].form == X86_FORM_PCMPEQD_X_XM128 && same.records[0].reg == BUSTER_TIER1_SELECT_FLOAT_SCRATCH &&
                                     same.records[0].rm == BUSTER_TIER1_SELECT_FLOAT_SCRATCH && same.records[1].form == X86_FORM_PXOR_X_XM128 && same.records[1].reg == 1 &&
                                     same.records[1].rm == BUSTER_TIER1_SELECT_FLOAT_SCRATCH,
                                 "an SSE vector NOT in place is pcmpeqd of xmm15 and pxor of it");
        bool allowed = true;
        for (uint32_t r = 0; r < 2; r += 1)
        {
            allowed &= x86_target_form_allowed(baseline, apart.records[r].form) && x86_target_form_allowed(baseline, same.records[r].form);
        }
        tier1_select_test_expect(test, allowed, "an SSE vector NOT's records are the baseline's");
        const uint32_t kinds[2] = { BUSTER_TIER1_VECTOR_COMPARE, BUSTER_TIER1_VECTOR_SELECT };
        for (uint32_t k = 0; k < 2; k += 1)
        {
            const Tier1SelectHoles masked = {
                .rule = TIER1_RULE_VECTOR,
                .width = 16,
                .scale = (uint8_t)kinds[k],
                .sse = true,
                .destination = 1,
                .left = 2,
                .right = 3,
                .third = 4,
                .condition = IR_LT,
            };
            const Tier1SelectRecords records = tier1_select_expand(&masked);
            bool refused = records.count != 0;
            for (uint32_t r = 0; r < records.count; r += 1)
            {
                refused &= !x86_target_form_allowed(baseline, records.records[r].form);
            }
            tier1_select_test_expect(test, refused, k == 0 ? "an SSE vector COMPARE's records are none the baseline allows" : "an SSE vector SELECT's records are none the baseline allows");
        }
        free(baseline);
    }
}

// IR_FMA's expansion (#1840, TIER1_RULE_FLOAT_FMA): the FMA3 form whose destination holds an operand already, 213 for b,
// 231 for c and 132 for a, the other two in the formula's order (a * b + c), and b's copy then 213 where none does. Each
// form takes a NaN in the formula's order (IR_FMA, ir_fma_bits), so the four compute the same bits.
static void tier1_select_test_fma(Tier1SelectTest* test)
{
    typedef struct Tier1SelectTestFma Tier1SelectTestFma;
    struct Tier1SelectTestFma
    {
        uint8_t x;
        uint8_t a;
        uint8_t b;
        uint8_t c;
        uint8_t kind;
        bool move;
        const char* name;
    };
    static const Tier1SelectTestFma cases[] = {
        { 2, 1, 2, 3, 0, false, "an fma into b's register is 213 of a and c" },
        { 3, 1, 2, 3, 1, false, "an fma into c's register is 231 of a and b" },
        { 1, 1, 2, 3, 2, false, "an fma into a's register is 132 of c and b" },
        { 4, 1, 2, 3, 0, true, "an fma into a fourth register copies b, then 213" },
        { 2, 2, 2, 3, 0, false, "an fma of a == b into their register is 213" },
        { 3, 1, 3, 3, 0, false, "an fma of b == c into their register is 213" },
        { 5, 6, 7, 6, 0, true, "an fma of a == c into another register copies b, then 213" },
    };
    static const uint16_t forms[2][3] = {
        { X86_FORM_VFMADD213SS_X_X_XM32, X86_FORM_VFMADD231SS_X_X_XM32, X86_FORM_VFMADD132SS_X_X_XM32 },
        { X86_FORM_VFMADD213SD_X_X_XM64, X86_FORM_VFMADD231SD_X_X_XM64, X86_FORM_VFMADD132SD_X_X_XM64 },
    };
    for (uint32_t d = 0; d < 2; d += 1)
    {
        for (uint32_t k = 0; k < BUSTER_ARRAY_LENGTH(cases); k += 1)
        {
            const Tier1SelectTestFma* fma = &cases[k];
            const Tier1SelectHoles holes = {
                .rule = TIER1_RULE_FLOAT_FMA,
                .width = (uint8_t)(d == 0 ? 4 : 8),
                .destination = fma->x,
                .left = fma->a,
                .right = fma->b,
                .third = fma->c,
            };
            const Tier1SelectRecords records = tier1_select_expand(&holes);
            const uint32_t at = fma->move ? 1 : 0;
            const X86Instruction* record = &records.records[at];
            const uint8_t vvvv = fma->kind == 2 ? fma->c : fma->a;
            const uint8_t rm = fma->kind == 0 ? fma->c : fma->b;
            bool exact = records.count == at + 1 && record->form == forms[d][fma->kind] && record->reg == fma->x && record->vvvv == vvvv && record->rm == rm &&
                         record->mode == BUSTER_X86_REGISTER_DIRECT && record->decorations == 0;
            if (fma->move)
            {
                exact = exact && records.records[0].form == X86_FORM_MOVAPS_X_XM && records.records[0].reg == fma->x && records.records[0].rm == fma->b;
            }
            tier1_select_test_expect(test, exact, fma->name);
        }
    }
}

// #3308: legacy cvtss2sd and cvtsd2ss write their destination's low lane alone, so a resize into another register than its
// operand's zeroes that register first (xorps), which breaks its dependence on the value it held; in place it doesn't,
// since the zero would clobber the operand. Every pair of registers, both precisions.
static void tier1_select_test_resize_zero(Tier1SelectTest* test)
{
    static const uint16_t forms[2] = { X86_FORM_CVTSS2SD_X_XM32, X86_FORM_CVTSD2SS_X_XM64 };
    bool exact = true;
    for (uint32_t d = 0; d < 2; d += 1)
    {
        for (uint8_t x = 0; x < 16; x += 1)
        {
            for (uint8_t left = 0; left < 16; left += 1)
            {
                const Tier1SelectHoles holes = {
                    .rule = TIER1_RULE_FLOAT_CONVERT,
                    .width = (uint8_t)(d == 0 ? 8 : 4),
                    .source_width = (uint8_t)(d == 0 ? 4 : 8),
                    .destination = x,
                    .left = left,
                    .scale = BUSTER_TIER1_FLOAT_RESIZE,
                };
                const Tier1SelectRecords records = tier1_select_expand(&holes);
                const uint32_t at = x != left ? 1 : 0;
                const X86Instruction* record = &records.records[at];
                bool right = records.count == at + 1 && record->form == forms[d] && record->reg == x && record->rm == left && record->mode == BUSTER_X86_REGISTER_DIRECT;
                if (x != left)
                {
                    const X86Instruction* zero = &records.records[0];
                    right = right && zero->form == X86_FORM_XORPS_X_XM128 && zero->reg == x && zero->rm == x && zero->mode == BUSTER_X86_REGISTER_DIRECT;
                }
                exact = exact && right;
            }
        }
    }
    tier1_select_test_expect(test, exact, "a float resize into another register zeroes it first, and in place doesn't (#3308)");
}

static void tier1_select_test_intrinsics(Tier1SelectTest* test)
{
    Arena input = arena_reserve(1u << 20);
    Arena output = arena_reserve(8u << 20);
    Arena scratch = arena_reserve(8u << 20);
    X86Target v3 = {0};
    const X86Target host = x86_target_native();
    uint8_t* allowed = malloc(X86_FORM_COUNT);
    uint8_t* native = malloc(X86_FORM_COUNT);
    const bool parsed = x86_target_parse("x86-64-v3", strlen("x86-64-v3"), &v3) && allowed != 0 && native != 0;
    tier1_select_test_expect(test, parsed, "x86-64-v3's forms");
    // The manifest is x86-64 baseline's records, which measure-tier1-model takes: these, of x86-64-v3's forms, stay out
    // of it and of its counts, but not out of the check that every emitted form is covered.
    const bool manifest = test->manifest;
    uint64_t emitted_records[3];
    uint64_t unknown_costs[3];
    uint64_t missing_columns[3][X86_COST_COLUMN_COUNT];
    memcpy(emitted_records, test->emitted_records, sizeof(emitted_records));
    memcpy(unknown_costs, test->unknown_costs, sizeof(unknown_costs));
    memcpy(missing_columns, test->missing_columns, sizeof(missing_columns));
    test->manifest = false;
    if (parsed)
    {
        x86_target_forms(&v3, allowed);
        x86_target_forms(&host, native);
        static const uint8_t operations[] = { BUSTER_IR_INTRINSIC_PDEP, BUSTER_IR_INTRINSIC_PEXT, BUSTER_IR_INTRINSIC_BZHI, BUSTER_IR_INTRINSIC_BEXTR };
        static const uint8_t destinations[] = { X86_REGISTER_RAX, X86_REGISTER_RDI, X86_REGISTER_RSI };
        for (uint32_t k = 0; k < BUSTER_ARRAY_LENGTH(operations); k += 1)
        {
            for (uint32_t width = 4; width <= 8; width += 4)
            {
                for (uint32_t shape = 0; shape < 3; shape += 1)
                {
                    for (uint32_t d = 0; d < BUSTER_ARRAY_LENGTH(destinations); d += 1)
                    {
                        // Shape 0 takes (a, b), 1 (b, a), and 2 (a, b & 0x3f3f).
                        const uint8_t type = width == 4 ? IR_I32 : IR_I64;
                        const IrSizes sizes = {
                            .instruction_count = 6,
                            .block_count = 1,
                            .constant_count = 1,
                            .parameter_count = 2,
                        };
                        IrFunction function;
                        const IrError created = ir_create(&input, &sizes, &function);
                        tier1_select_test_expect(test, created == IR_OK, "create intrinsic IR fixture");
                        if (created == IR_OK)
                        {
                            function.block_offsets[1] = 6;
                            function.result_type = type;
                            function.parameter_types[0] = type;
                            function.parameter_types[1] = type;
                            function.constants[0].low = 0x3f3f;
                            uint8_t registers[6] = { X86_REGISTER_RDI, X86_REGISTER_RSI, X86_REGISTER_RCX, X86_REGISTER_RCX, destinations[d], X86_REGISTER_RAX };
                            tier1_select_test_node(&function, 0, IR_PARAM, type, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
                            tier1_select_test_node(&function, 1, IR_PARAM, type, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
                            tier1_select_test_node(&function, 2, IR_CONST, type, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
                            tier1_select_test_node(&function, 3, IR_AND, type, 1, 2, BUSTER_IR_NONE);
                            tier1_select_test_node(&function, 4, IR_INTRINSIC, type, shape == 1 ? 1 : 0, shape == 0 ? 1 : shape == 1 ? 0 : 3, operations[k]);
                            tier1_select_test_node(&function, 5, IR_RET, IR_VOID, 4, BUSTER_IR_NONE, BUSTER_IR_NONE);
                            const bool verified = ir_verify(&function, &scratch, 0).error == IR_OK;
                            tier1_select_test_expect(test, verified, "intrinsic IR fixture passes the IR verifier");
                            uint8_t* const baseline = test->allowed;
                            test->allowed = allowed;
                            test->native_allowed = native;
                            tier1_select_test_plan_execute(test, &function, registers, &output, &scratch);
                            test->allowed = baseline;
                            test->native_allowed = 0;
                            Tier1SelectPlan plan;
                            Tier1SelectCode code;
                            uint32_t node = 0;
                            const Tier1SelectError planned = tier1_select_plan(&function, 0, &output, &scratch, &plan, &node);
                            const Tier1SelectError emitted = planned == TIER1_SELECT_OK ? tier1_select_emit(&plan, registers, test->allowed, &output, &code, &node) : planned;
                            tier1_select_test_expect(test, planned == TIER1_SELECT_OK && plan.patterns[4].rule == TIER1_RULE_INTRINSIC && emitted == TIER1_SELECT_ERROR_TARGET && node == 4,
                                                     "x86-64's baseline refuses a BMI intrinsic as the target's");
                            arena_pop_to(&output, 0);
                        }
                        arena_pop_to(&input, 0);
                    }
                }
            }
        }
        // The bit operations (#1374), of a parameter or-ed with 1 (never 0, for bsf and bsr), into a destination apart
        // from its operand's register and into that register (bswap's in place there, moved elsewhere), run natively
        // against the independent evaluator; tzcnt, lzcnt and popcnt refused at x86-64's baseline as the target's.
        static const uint8_t bits[] = { BUSTER_IR_INTRINSIC_TZCNT, BUSTER_IR_INTRINSIC_BSF, BUSTER_IR_INTRINSIC_LZCNT, BUSTER_IR_INTRINSIC_BSR,
                                        BUSTER_IR_INTRINSIC_POPCNT, BUSTER_IR_INTRINSIC_BSWAP };
        static const uint8_t bit_destinations[] = { X86_REGISTER_RAX, X86_REGISTER_RDI, X86_REGISTER_RSI };
        for (uint32_t k = 0; k < BUSTER_ARRAY_LENGTH(bits); k += 1)
        {
            for (uint32_t width = 4; width <= 8; width += 4)
            {
                for (uint32_t d = 0; d < BUSTER_ARRAY_LENGTH(bit_destinations); d += 1)
                {
                    const uint8_t type = width == 4 ? IR_I32 : IR_I64;
                    const IrSizes sizes = {
                        .instruction_count = 5,
                        .block_count = 1,
                        .constant_count = 1,
                        .parameter_count = 1,
                    };
                    IrFunction function;
                    const IrError created = ir_create(&input, &sizes, &function);
                    tier1_select_test_expect(test, created == IR_OK, "create bit intrinsic IR fixture");
                    if (created == IR_OK)
                    {
                        function.block_offsets[1] = 5;
                        function.result_type = type;
                        function.parameter_types[0] = type;
                        function.constants[0].low = 1;
                        uint8_t registers[5] = { X86_REGISTER_RDI, X86_REGISTER_RCX, X86_REGISTER_RDI, bit_destinations[d], X86_REGISTER_RAX };
                        tier1_select_test_node(&function, 0, IR_PARAM, type, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
                        tier1_select_test_node(&function, 1, IR_CONST, type, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
                        tier1_select_test_node(&function, 2, IR_OR, type, 0, 1, BUSTER_IR_NONE);
                        tier1_select_test_node(&function, 3, IR_INTRINSIC, type, 2, BUSTER_IR_NONE, bits[k]);
                        tier1_select_test_node(&function, 4, IR_RET, IR_VOID, 3, BUSTER_IR_NONE, BUSTER_IR_NONE);
                        const bool verified = ir_verify(&function, &scratch, 0).error == IR_OK;
                        tier1_select_test_expect(test, verified, "bit intrinsic IR fixture passes the IR verifier");
                        uint8_t* const baseline = test->allowed;
                        test->allowed = allowed;
                        test->native_allowed = native;
                        tier1_select_test_plan_execute(test, &function, registers, &output, &scratch);
                        test->allowed = baseline;
                        test->native_allowed = 0;
                        Tier1SelectPlan plan;
                        Tier1SelectCode code;
                        uint32_t node = 0;
                        const Tier1SelectError planned = tier1_select_plan(&function, 0, &output, &scratch, &plan, &node);
                        const Tier1SelectError emitted = planned == TIER1_SELECT_OK ? tier1_select_emit(&plan, registers, test->allowed, &output, &code, &node) : planned;
                        const bool needs = bits[k] == BUSTER_IR_INTRINSIC_TZCNT || bits[k] == BUSTER_IR_INTRINSIC_LZCNT || bits[k] == BUSTER_IR_INTRINSIC_POPCNT;
                        tier1_select_test_expect(test, planned == TIER1_SELECT_OK && plan.patterns[3].rule == TIER1_RULE_INTRINSIC &&
                                                     (needs ? emitted == TIER1_SELECT_ERROR_TARGET && node == 3 : emitted == TIER1_SELECT_OK),
                                                 "x86-64's baseline refuses tzcnt, lzcnt and popcnt as the target's, and takes bsf, bsr and bswap");
                        arena_pop_to(&output, 0);
                    }
                    arena_pop_to(&input, 0);
                }
            }
        }
    }
    // The signed overflows (#1385), of both widths: of the parameters in both orders, of one and the other masked small, and
    // of one masked value twice, into a destination apart and into either operand's register, run natively against
    // the host compiler's builtins; their forms are x86-64's baseline's.
    static const uint8_t overflows[] = { BUSTER_IR_INTRINSIC_SADDO, BUSTER_IR_INTRINSIC_SSUBO, BUSTER_IR_INTRINSIC_SMULO };
    static const uint8_t overflow_destinations[] = { X86_REGISTER_RAX, X86_REGISTER_RDI, X86_REGISTER_RSI, X86_REGISTER_RCX };
    for (uint32_t k = 0; k < BUSTER_ARRAY_LENGTH(overflows); k += 1)
    {
        for (uint32_t width = 4; width <= 8; width += 4)
        {
            for (uint32_t shape = 0; shape < 4; shape += 1)
            {
                for (uint32_t d = 0; d < BUSTER_ARRAY_LENGTH(overflow_destinations); d += 1)
                {
                    // Shape 0 takes (a, b), 1 (b, a), 2 (a, b & 0x3f3f) and 3 (b & 0x3f3f, b & 0x3f3f).
                    const uint8_t type = width == 4 ? IR_I32 : IR_I64;
                    const IrSizes sizes = {
                        .instruction_count = 6,
                        .block_count = 1,
                        .constant_count = 1,
                        .parameter_count = 2,
                    };
                    IrFunction function;
                    const IrError created = ir_create(&input, &sizes, &function);
                    tier1_select_test_expect(test, created == IR_OK, "create overflow intrinsic IR fixture");
                    if (created == IR_OK)
                    {
                        function.block_offsets[1] = 6;
                        function.result_type = type;
                        function.parameter_types[0] = type;
                        function.parameter_types[1] = type;
                        function.constants[0].low = 0x3f3f;
                        uint8_t registers[6] = { X86_REGISTER_RDI, X86_REGISTER_RSI, X86_REGISTER_RCX, X86_REGISTER_RCX, overflow_destinations[d], X86_REGISTER_RAX };
                        tier1_select_test_node(&function, 0, IR_PARAM, type, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
                        tier1_select_test_node(&function, 1, IR_PARAM, type, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
                        tier1_select_test_node(&function, 2, IR_CONST, type, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
                        tier1_select_test_node(&function, 3, IR_AND, type, 1, 2, BUSTER_IR_NONE);
                        const uint32_t left = shape == 1 ? 1 : shape == 3 ? 3 : 0;
                        const uint32_t right = shape == 0 ? 1 : shape == 1 ? 0 : 3;
                        tier1_select_test_node(&function, 4, IR_INTRINSIC, type, left, right, overflows[k]);
                        tier1_select_test_node(&function, 5, IR_RET, IR_VOID, 4, BUSTER_IR_NONE, BUSTER_IR_NONE);
                        const bool verified = ir_verify(&function, &scratch, 0).error == IR_OK;
                        tier1_select_test_expect(test, verified, "overflow intrinsic IR fixture passes the IR verifier");
                        tier1_select_test_plan_execute(test, &function, registers, &output, &scratch);
                        Tier1SelectPlan plan;
                        uint32_t node = 0;
                        const Tier1SelectError planned = tier1_select_plan(&function, 0, &output, &scratch, &plan, &node);
                        tier1_select_test_expect(test, planned == TIER1_SELECT_OK && plan.patterns[4].rule == TIER1_RULE_INTRINSIC, "an overflow intrinsic is its rule's");
                        arena_pop_to(&output, 0);
                    }
                    arena_pop_to(&input, 0);
                }
            }
        }
    }
    test->manifest = manifest;
    memcpy(test->emitted_records, emitted_records, sizeof(emitted_records));
    memcpy(test->unknown_costs, unknown_costs, sizeof(unknown_costs));
    memcpy(test->missing_columns, missing_columns, sizeof(missing_columns));
    free(native);
    free(allowed);
    arena_release(&scratch);
    arena_release(&output);
    arena_release(&input);
}

#include "tier1_address_arithmetic_test.c"
#include "tier1_address_coalesce_test.c"

static void tier1_select_test_memory_plans(Tier1SelectTest* test)
{
    tier1_select_test_address_arithmetic(test);
    tier1_select_test_coalesced_addresses(test);
    tier1_select_test_in_place_sums(test);
    tier1_select_test_masked_forms(test);
    Arena input = arena_reserve(1u << 20);
    Arena output = arena_reserve(1u << 20);
    Arena scratch = arena_reserve(1u << 20);
    for (uint32_t variant = 0; variant < 4; variant += 1)
    {
        const bool extra = variant == 1 || variant == 3;
        const uint32_t subtract = extra ? 6 : 5;
        const uint32_t count = subtract + 2;
        const IrSizes sizes =
        {
            .instruction_count = count,
            .block_count = 1,
            .address_count = 1,
            .parameter_count = 3,
        };
        IrFunction function;
        if (ir_create(&input, &sizes, &function) == IR_OK)
        {
            function.result_type = IR_I64;
            function.block_offsets[1] = count;
            function.parameter_types[0] = IR_PTR;
            function.parameter_types[1] = IR_I64;
            function.parameter_types[2] = IR_I64;
            function.addresses[0].scale = 1;
            tier1_select_test_node(&function, 0, IR_PARAM, IR_PTR, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
            tier1_select_test_node(&function, 1, IR_PARAM, IR_I64, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
            tier1_select_test_node(&function, 2, IR_PARAM, IR_I64, 2, BUSTER_IR_NONE, BUSTER_IR_NONE);
            tier1_select_test_node(&function, 3, IR_ADDRESS, IR_PTR, 0, 1, 0);
            tier1_select_test_node(&function, 4, IR_LOAD, IR_I64, 3, BUSTER_IR_NONE, BUSTER_IR_NONE);
            function.flags[4] = variant == 2 ? BUSTER_IR_VOLATILE : 0;
            if (variant == 1)
            {
                tier1_select_test_node(&function, 5, IR_STORE, IR_VOID, 0, 2, BUSTER_IR_NONE);
            }
            if (variant == 3)
            {
                tier1_select_test_node(&function, 5, IR_COPY, IR_I64, 4, BUSTER_IR_NONE, BUSTER_IR_NONE);
            }
            tier1_select_test_node(&function, subtract, IR_SUB, IR_I64, 2, 4, BUSTER_IR_NONE);
            tier1_select_test_node(&function, count - 1, IR_RET, IR_VOID, subtract, BUSTER_IR_NONE, BUSTER_IR_NONE);
            uint8_t registers[8] =
            {
                X86_REGISTER_RDI,
                X86_REGISTER_RSI,
                X86_REGISTER_RDX,
                X86_REGISTER_R8,
                X86_REGISTER_RCX,
                X86_REGISTER_R9,
                X86_REGISTER_RAX,
                X86_REGISTER_RAX,
            };
            registers[subtract] = X86_REGISTER_RAX;
            Tier1SelectPlan plan;
            uint32_t error_node;
            const Tier1SelectError error = tier1_select_plan(&function, 0, &output, &scratch, &plan, &error_node);
            tier1_select_test_expect(test, error == TIER1_SELECT_OK, "memory fixture selects");
            if (error == TIER1_SELECT_OK)
            {
                tier1_select_test_expect(test, (plan.covered[4] != 0) == (variant == 0), "load folding requires a single use, no store between and a nonvolatile access");
                if (variant == 0)
                {
                    bool uses[5] = {0};
                    for (uint32_t u = plan.effective_use_offsets[subtract]; u < plan.effective_use_offsets[subtract + 1]; u += 1)
                    {
                        uses[plan.effective_use_values[u]] = true;
                    }
                    tier1_select_test_expect(test, uses[0] && uses[1] && uses[2] && !uses[3] && !uses[4], "folded base and index live through consuming arithmetic");
                }
                Tier1SelectCode code;
                const Tier1SelectError emitted = tier1_select_emit(&plan, registers, test->allowed, &output, &code, &error_node);
                tier1_select_test_expect(test, emitted == TIER1_SELECT_OK, "memory fixture emits");
                if (emitted == TIER1_SELECT_OK && tier1_select_test_load_code(test, code.records, code.count, code.count, true))
                {
                    uint64_t actual_memory[4] = {73, 19, 51, 99};
                    uint64_t expected_memory[4];
                    memcpy(expected_memory, actual_memory, sizeof(actual_memory));
                    const uint64_t expected = tier1_select_test_interpret(&function, (uintptr_t)expected_memory, 0, 112);
                    const uint64_t actual = tier1_select_test_call(test, (uintptr_t)actual_memory, 0, 112);
                    tier1_select_test_expect(test, expected == actual && memcmp(actual_memory, expected_memory, sizeof(actual_memory)) == 0, "load/store ordering agrees with original IR");
                }
            }
            arena_pop_to(&output, 0);
        }
        else
        {
            tier1_select_test_expect(test, false, "create memory fixture");
        }
        arena_pop_to(&input, 0);
    }
    arena_release(&scratch);
    arena_release(&output);
    arena_release(&input);
}

// #141: a load folds into its single consumer past nodes that neither write memory, call, access a volatile object nor
// fence, and past none that do. Each function is one block: a pointer p, an index i and a value v, then the shape's
// nodes. Its load reads p + i (address 0); address 1 is p + 8 and address 2 p + 16; constant 0 is 7. The consumers
// have no lea for the costed cover to prefer over the fold (an add's: the cover keeps its load apart). A call's shape
// is planned alone, since this emitter refuses calls (tier1_select_test_call_barriers runs them through the native
// one); a fence (#1059), a thread fence of seq_cst's mfence or a signal fence's no record, keeps the load's own record
// before it. An atomic load and an atomic read/modify/write are barriers too, and an atomic load folds into nothing
// itself (#1059). Nor does a load fold past another load (#1059's audit): the IR doesn't know whether an unflagged one is
// a volatile object's, whose reads keep their order.
typedef struct Tier1SelectTestBarrier Tier1SelectTestBarrier;
struct Tier1SelectTestBarrier
{
    const char* name;
    uint8_t op[8];
    uint8_t type[8];
    uint8_t flags[8];
    uint32_t a[8];
    uint32_t b[8];
    uint32_t c[8];
    uint32_t count;
    uint32_t load;
    uint32_t consumer;
    bool folds;
};

#define N BUSTER_IR_NONE
static const Tier1SelectTestBarrier tier1_select_test_barriers[] =
{
    { "adjacent", { IR_ADDRESS, IR_LOAD, IR_SUB, IR_RET }, { IR_PTR, IR_I64, IR_I64, IR_VOID }, {0}, { 0, 3, 2, 5 }, { 1, N, 4, N }, { 0, N, N, N }, 4, 4, 5, true },
    { "past arithmetic", { IR_ADDRESS, IR_LOAD, IR_ADD, IR_SUB, IR_RET }, { IR_PTR, IR_I64, IR_I64, IR_I64, IR_VOID }, {0}, { 0, 3, 2, 5, 6 }, { 1, N, 1, 4, N }, { 0, N, N, N, N }, 5, 4, 6, true },
    { "not past another load", { IR_ADDRESS, IR_LOAD, IR_ADDRESS, IR_LOAD, IR_SUB, IR_RET }, { IR_PTR, IR_I64, IR_PTR, IR_I64, IR_I64, IR_VOID }, {0}, { 0, 3, 0, 5, 6, 7 }, { 1, N, N, N, 4, N }, { 0, N, 1, N, N, N }, 6, 4, 7, false },
    { "past a constant and its immediate", { IR_ADDRESS, IR_LOAD, IR_CONST, IR_ADD, IR_SUB, IR_RET }, { IR_PTR, IR_I64, IR_I64, IR_I64, IR_I64, IR_VOID }, {0}, { 0, 3, 0, 2, 6, 7 }, { 1, N, N, 5, 4, N }, { 0, N, N, N, N, N }, 6, 4, 7, true },
    { "a commutative consumer's left operand", { IR_ADDRESS, IR_LOAD, IR_ADD, IR_XOR, IR_RET }, { IR_PTR, IR_I64, IR_I64, IR_I64, IR_VOID }, {0}, { 0, 3, 2, 4, 6 }, { 1, N, 1, 5, N }, { 0, N, N, N, N }, 5, 4, 6, true },
    { "after a store before the load", { IR_ADDRESS, IR_STORE, IR_ADDRESS, IR_LOAD, IR_ADD, IR_SUB, IR_RET }, { IR_PTR, IR_VOID, IR_PTR, IR_I64, IR_I64, IR_I64, IR_VOID }, {0}, { 0, 3, 0, 5, 2, 7, 8 }, { N, 2, 1, N, 1, 6, N }, { 2, N, 0, N, N, N, N }, 7, 6, 8, true },
    { "not past a store to its address", { IR_ADDRESS, IR_LOAD, IR_STORE, IR_SUB, IR_RET }, { IR_PTR, IR_I64, IR_VOID, IR_I64, IR_VOID }, {0}, { 0, 3, 0, 2, 6 }, { 1, N, 2, 4, N }, { 0, N, N, N, N }, 5, 4, 6, false },
    { "not past a store elsewhere", { IR_ADDRESS, IR_LOAD, IR_ADDRESS, IR_STORE, IR_SUB, IR_RET }, { IR_PTR, IR_I64, IR_PTR, IR_VOID, IR_I64, IR_VOID }, {0}, { 0, 3, 0, 5, 2, 7 }, { 1, N, N, 2, 4, N }, { 0, N, 2, N, N, N }, 6, 4, 7, false },
    { "not past a volatile load", { IR_ADDRESS, IR_LOAD, IR_ADDRESS, IR_LOAD, IR_SUB, IR_RET }, { IR_PTR, IR_I64, IR_PTR, IR_I64, IR_I64, IR_VOID }, { 0, 0, 0, BUSTER_IR_VOLATILE }, { 0, 3, 0, 5, 6, 7 }, { 1, N, N, N, 4, N }, { 0, N, 1, N, N, N }, 6, 4, 7, false },
    { "not past a volatile store", { IR_ADDRESS, IR_LOAD, IR_ADDRESS, IR_STORE, IR_SUB, IR_RET }, { IR_PTR, IR_I64, IR_PTR, IR_VOID, IR_I64, IR_VOID }, { 0, 0, 0, BUSTER_IR_VOLATILE }, { 0, 3, 0, 5, 2, 7 }, { 1, N, N, 2, 4, N }, { 0, N, 2, N, N, N }, 6, 4, 7, false },
    { "not a volatile load", { IR_ADDRESS, IR_LOAD, IR_ADD, IR_SUB, IR_RET }, { IR_PTR, IR_I64, IR_I64, IR_I64, IR_VOID }, { 0, BUSTER_IR_VOLATILE }, { 0, 3, 2, 5, 6 }, { 1, N, 1, 4, N }, { 0, N, N, N, N }, 5, 4, 6, false },
    { "not a load used twice", { IR_ADDRESS, IR_LOAD, IR_ADD, IR_SUB, IR_RET }, { IR_PTR, IR_I64, IR_I64, IR_I64, IR_VOID }, {0}, { 0, 3, 2, 5, 6 }, { 1, N, 4, 4, N }, { 0, N, N, N, N }, 5, 4, 6, false },
    { "not past a call", { IR_ADDRESS, IR_LOAD, IR_CALL, IR_SUB, IR_RET }, { IR_PTR, IR_I64, IR_VOID, IR_I64, IR_VOID }, {0}, { 0, 3, 1, 2, 6 }, { 1, N, 0, 4, N }, { 0, N, N, N, N }, 5, 4, 6, false },
    { "not past a thread fence", { IR_ADDRESS, IR_LOAD, IR_FENCE, IR_SUB, IR_RET }, { IR_PTR, IR_I64, IR_VOID, IR_I64, IR_VOID }, {0}, { 0, 3, BUSTER_IR_FENCE_SEQ_CST, 2, 6 }, { 1, N, N, 4, N }, { 0, N, N, N, N }, 5, 4, 6, false },
    { "not past a signal fence", { IR_ADDRESS, IR_LOAD, IR_FENCE, IR_SUB, IR_RET }, { IR_PTR, IR_I64, IR_VOID, IR_I64, IR_VOID }, {0}, { 0, 3, 2 | BUSTER_IR_FENCE_SIGNAL, 2, 6 }, { 1, N, N, 4, N }, { 0, N, N, N, N }, 5, 4, 6, false },
    { "after a fence before the load", { IR_FENCE, IR_ADDRESS, IR_LOAD, IR_SUB, IR_RET }, { IR_VOID, IR_PTR, IR_I64, IR_I64, IR_VOID }, {0}, { BUSTER_IR_FENCE_SEQ_CST, 0, 4, 2, 6 }, { N, 1, N, 5, N }, { N, 0, N, N, N }, 5, 5, 6, true },
    { "not past an acquire fence", { IR_ADDRESS, IR_LOAD, IR_FENCE, IR_SUB, IR_RET }, { IR_PTR, IR_I64, IR_VOID, IR_I64, IR_VOID }, {0}, { 0, 3, 2, 2, 6 }, { 1, N, N, 4, N }, { 0, N, N, N, N }, 5, 4, 6, false },
    { "not past an atomic load", { IR_ADDRESS, IR_LOAD, IR_ADDRESS, IR_LOAD, IR_SUB, IR_RET }, { IR_PTR, IR_I64, IR_PTR, IR_I64, IR_I64, IR_VOID }, { 0, 0, 0, BUSTER_IR_ATOMIC | 2u << BUSTER_IR_ORDER_SHIFT }, { 0, 3, 0, 5, 6, 7 }, { 1, N, N, N, 4, N }, { 0, N, 1, N, N, N }, 6, 4, 7, false },
    { "not an atomic load", { IR_ADDRESS, IR_LOAD, IR_ADD, IR_SUB, IR_RET }, { IR_PTR, IR_I64, IR_I64, IR_I64, IR_VOID }, { 0, BUSTER_IR_ATOMIC | 5u << BUSTER_IR_ORDER_SHIFT }, { 0, 3, 2, 5, 6 }, { 1, N, 1, 4, N }, { 0, N, N, N, N }, 5, 4, 6, false },
    { "not past an atomic exchange", { IR_ADDRESS, IR_LOAD, IR_ADDRESS, IR_ATOMIC_RMW, IR_SUB, IR_RET }, { IR_PTR, IR_I64, IR_PTR, IR_I64, IR_I64, IR_VOID }, { 0, 0, 0, BUSTER_IR_ATOMIC | 5u << BUSTER_IR_ORDER_SHIFT | BUSTER_IR_RMW_EXCHANGE }, { 0, 3, 0, 5, 2, 7 }, { 1, N, N, 2, 4, N }, { 0, N, 2, N, N, N }, 6, 4, 7, false },
    { "not past an atomic addition", { IR_ADDRESS, IR_LOAD, IR_ADDRESS, IR_ATOMIC_RMW, IR_SUB, IR_RET }, { IR_PTR, IR_I64, IR_PTR, IR_I64, IR_I64, IR_VOID }, { 0, 0, 0, BUSTER_IR_ATOMIC | BUSTER_IR_RMW_ADD }, { 0, 3, 0, 5, 2, 7 }, { 1, N, N, 2, 4, N }, { 0, N, 2, N, N, N }, 6, 4, 7, false },
    { "not past an atomic compare-exchange", { IR_ADDRESS, IR_LOAD, IR_ADDRESS, IR_ATOMIC_RMW, IR_SUB, IR_RET }, { IR_PTR, IR_I64, IR_PTR, IR_I64, IR_I64, IR_VOID }, { 0, 0, 0, BUSTER_IR_ATOMIC | 5u << BUSTER_IR_ORDER_SHIFT | BUSTER_IR_RMW_COMPARE }, { 0, 3, 0, 5, 2, 7 }, { 1, N, N, 2, 4, N }, { 0, N, 2, 1, N, N }, 6, 4, 7, false },
};
#undef N

// tier1_select_barriers against an oracle (each node's last barrier before it, by a scan back), on
// random kinds and flags (stores, calls, indirect calls, allocations, restores of the stack, fences, atomic
// read/modify/writes, loads volatile, atomic or neither, each a barrier, other nodes, and flag bits besides theirs) at every count to 100 and some past it, the kinds, the flags and the entries each ending at a PROT_NONE
// page, the entries' page poisoned before them.
static void tier1_select_test_barrier_scan(Tier1SelectTest* test)
{
    const uint64_t page = 4096;
    const uint32_t most = 4096;
    // The kinds' page and its guard, the flags' and theirs, then the entries' four pages and their guard.
    uint8_t* mapping = mmap(0, page * 9, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    bool ready = mapping != MAP_FAILED;
    ready = ready && mprotect(mapping + page, page, PROT_NONE) == 0 && mprotect(mapping + page * 3, page, PROT_NONE) == 0 && mprotect(mapping + page * 8, page, PROT_NONE) == 0;
    uint32_t* oracle = calloc(most, sizeof(uint32_t));
    tier1_select_test_expect(test, ready && oracle != 0, "barrier scan's guarded columns");
    // The masked and compressing stores and the scatters are barriers, and the masked loads and gathers fold barriers as
    // loads are (#1840).
    static const uint8_t kinds[] = { IR_STORE, IR_CALL, IR_CALL_INDIRECT, IR_ALLOCA, IR_STACK_RESTORE, IR_FENCE, IR_ATOMIC_RMW, IR_MASKED_STORE, IR_COMPRESS_STORE, IR_SCATTER,
                                     IR_LOAD, IR_LOAD, IR_LOAD, IR_MASKED_LOAD, IR_GATHER, IR_ADD, IR_CONST, IR_ADDRESS, IR_PARAM, IR_BR, IR_RET };
    const uint32_t barrier_kinds = 10;
    static const uint32_t counts[] = { 255, 256, 257, 1000, 4095, 4096 };
    uint64_t random = UINT64_C(0x2c1b3c6dd9b0f6a1);
    bool same = ready && oracle != 0;
    for (uint32_t c = 0; same && c < 101 + BUSTER_ARRAY_LENGTH(counts); c += 1)
    {
        const uint32_t count = c < 101 ? c : counts[c - 101];
        uint8_t* op = mapping + page - count;
        uint8_t* flags = mapping + page * 3 - count;
        uint32_t* entries = (uint32_t*)(void*)(mapping + page * 8) - count;
        for (uint32_t node = 0; node < count; node += 1)
        {
            const uint64_t bits = tier1_select_test_random(&random);
            // One in eight nodes a barrier's kind, or a load's half the time.
            op[node] = (bits & 7) == 0 ? kinds[(bits >> 3) % barrier_kinds] : kinds[barrier_kinds + (bits >> 3) % (BUSTER_ARRAY_LENGTH(kinds) - barrier_kinds)];
            flags[node] = (uint8_t)(bits >> 16);
        }
        memset(mapping + page * 4, 0xa5, page * 4);
        const IrFunction function = { .op = op, .flags = flags };
        tier1_select_barriers(&function, count, entries);
        for (uint32_t node = 0; node < count; node += 1)
        {
            uint32_t before = node;
            const uint8_t* ops = op;
            while (before != 0 && !(ops[before - 1] == IR_STORE || ops[before - 1] == IR_CALL || ops[before - 1] == IR_CALL_INDIRECT || ops[before - 1] == IR_ALLOCA || ops[before - 1] == IR_STACK_RESTORE ||
                                    ops[before - 1] == IR_FENCE || ops[before - 1] == IR_ATOMIC_RMW || ops[before - 1] == IR_LOAD || ops[before - 1] == IR_MASKED_STORE ||
                                    ops[before - 1] == IR_COMPRESS_STORE || ops[before - 1] == IR_SCATTER || ops[before - 1] == IR_MASKED_LOAD || ops[before - 1] == IR_GATHER))
            {
                before -= 1;
            }
            oracle[node] = before;
        }
        bool untouched = true;
        for (uint8_t* byte = mapping + page * 4; byte < (uint8_t*)entries; byte += 1)
        {
            untouched &= *byte == 0xa5;
        }
        same = untouched && (count == 0 || memcmp(entries, oracle, count * sizeof(uint32_t)) == 0);
    }
    tier1_select_test_expect(test, same, "barrier scan: the barriers and the oracle agree within guarded columns");
    free(oracle);
    if (mapping != MAP_FAILED)
    {
        munmap(mapping, page * 9);
    }
}

static void tier1_select_test_load_barriers(Tier1SelectTest* test)
{
    Arena input = arena_reserve(1u << 20);
    Arena output = arena_reserve(1u << 20);
    Arena scratch = arena_reserve(1u << 20);
    for (uint32_t s = 0; s < BUSTER_ARRAY_LENGTH(tier1_select_test_barriers); s += 1)
    {
        const Tier1SelectTestBarrier* shape = &tier1_select_test_barriers[s];
        const uint32_t count = 3 + shape->count;
        bool calls = false;
        for (uint32_t i = 0; i < shape->count; i += 1)
        {
            calls |= shape->op[i] == IR_CALL;
        }
        const IrSizes sizes =
        {
            .instruction_count = count,
            .block_count = 1,
            .constant_count = 1,
            .address_count = 3,
            .call_count = calls,
            .parameter_count = 3,
        };
        IrFunction function;
        const bool created = ir_create(&input, &sizes, &function) == IR_OK;
        tier1_select_test_expect(test, created, "create load barrier fixture");
        if (created)
        {
            function.result_type = IR_I64;
            function.block_offsets[1] = count;
            function.parameter_types[0] = IR_PTR;
            function.parameter_types[1] = IR_I64;
            function.parameter_types[2] = IR_I64;
            function.constants[0].low = 7;
            if (calls)
            {
                // A direct call of symbol 1 without arguments or a result.
                function.symbol_count = 2;
                function.calls[0].result_type = IR_VOID;
            }
            for (uint32_t address = 0; address < 3; address += 1)
            {
                function.addresses[address].scale = 1;
                function.addresses[address].offset = (int64_t)address * 8;
            }
            tier1_select_test_node(&function, 0, IR_PARAM, IR_PTR, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
            tier1_select_test_node(&function, 1, IR_PARAM, IR_I64, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
            tier1_select_test_node(&function, 2, IR_PARAM, IR_I64, 2, BUSTER_IR_NONE, BUSTER_IR_NONE);
            // Each value its own caller-saved register, the consumer's rax.
            static const uint8_t pool[] = { X86_REGISTER_R8, X86_REGISTER_RCX, X86_REGISTER_R9, X86_REGISTER_R10 };
            uint8_t registers[16] = { X86_REGISTER_RDI, X86_REGISTER_RSI, X86_REGISTER_RDX };
            uint32_t next = 0;
            for (uint32_t i = 0; i < shape->count; i += 1)
            {
                const uint32_t node = 3 + i;
                tier1_select_test_node(&function, node, shape->op[i], shape->type[i], shape->a[i], shape->b[i], shape->c[i]);
                function.flags[node] = shape->flags[i];
                // An atomic access's natural alignment, its i64's, which the verifier requires.
                function.alignment_log2[node] = (shape->flags[i] & BUSTER_IR_ATOMIC) != 0 ? 3 : 0;
                const bool pooled = node != shape->consumer && shape->type[i] != IR_VOID;
                assert(!pooled || next < BUSTER_ARRAY_LENGTH(pool));
                registers[node] = pooled ? pool[next++] : X86_REGISTER_RAX;
            }
            Tier1SelectPlan plan;
            uint32_t failed = 0;
            const Tier1SelectError planned = tier1_select_plan(&function, 0, &output, &scratch, &plan, &failed);
            char message[160];
            snprintf(message, sizeof(message), "load barrier fixture selects: %s", shape->name);
            tier1_select_test_expect(test, planned == TIER1_SELECT_OK, message);
            if (planned == TIER1_SELECT_OK)
            {
                const bool folded = plan.covered[shape->load] != 0 && plan.patterns[shape->consumer].rule == TIER1_RULE_LOAD_OPERAND;
                snprintf(message, sizeof(message), "a load folds into its consumer past no barrier: %s", shape->name);
                tier1_select_test_expect(test, folded == shape->folds && (plan.covered[shape->load] != 0) == shape->folds, message);
                Tier1SelectCode code;
                const Tier1SelectError emitted = calls ? TIER1_SELECT_ERROR_UNSUPPORTED : tier1_select_emit(&plan, registers, test->allowed, &output, &code, &failed);
                snprintf(message, sizeof(message), "load barrier fixture emits: %s", shape->name);
                tier1_select_test_expect(test, calls || emitted == TIER1_SELECT_OK, message);
                if (emitted == TIER1_SELECT_OK && tier1_select_test_load_code(test, code.records, code.count, code.count, true))
                {
                    // The load's address p + i: the stored-to word itself at i = 0, the next one at 8.
                    for (uint64_t index = 0; index <= 8; index += 8)
                    {
                        uint64_t actual_memory[4] = {73, 19, 51, 99};
                        uint64_t expected_memory[4];
                        memcpy(expected_memory, actual_memory, sizeof(actual_memory));
                        const uint64_t expected = tier1_select_test_interpret(&function, (uintptr_t)expected_memory, index, 112);
                        const uint64_t actual = tier1_select_test_call(test, (uintptr_t)actual_memory, index, 112);
                        snprintf(message, sizeof(message), "the folded load reads what the original IR's does: %s", shape->name);
                        tier1_select_test_expect(test, expected == actual && memcmp(actual_memory, expected_memory, sizeof(actual_memory)) == 0, message);
                    }
                }
            }
            arena_pop_to(&output, 0);
        }
        arena_pop_to(&input, 0);
    }
    arena_release(&scratch);
    arena_release(&output);
    arena_release(&input);
}

// #1396: every store width at relaxed, release and seq_cst, with its address direct or folded, returns the still-live
// desired parameter. Guard bytes distinguish the access's width from its register's, and xchg must destroy only r11.
static void tier1_select_test_atomic_stores(Tier1SelectTest* test)
{
    Arena input = arena_reserve(1u << 20);
    Arena output = arena_reserve(1u << 20);
    Arena scratch = arena_reserve(1u << 20);
    static const uint8_t types[] = { IR_I8, IR_I16, IR_I32, IR_I64 };
    static const uint8_t orders[] = { 0, 3, BUSTER_IR_FENCE_SEQ_CST };
    static const uint32_t exchanges[] = { X86_FORM_XCHG_RM8_R8, X86_FORM_XCHG_RM16_R16, X86_FORM_XCHG_RM32_R32, X86_FORM_XCHG_RM64_R64 };
    for (uint32_t t = 0; t < BUSTER_ARRAY_LENGTH(types); t += 1)
    {
        for (uint32_t order = 0; order < BUSTER_ARRAY_LENGTH(orders); order += 1)
        {
            for (uint32_t folded = 0; folded < 2; folded += 1)
            {
                const uint8_t type = types[t];
                const bool narrow = type != IR_I64;
                const bool sequential = orders[order] == BUSTER_IR_FENCE_SEQ_CST;
                const uint32_t store = 3 + folded;
                const uint32_t count = store + 2 + narrow;
                const IrSizes sizes = { .instruction_count = count, .block_count = 1, .parameter_count = 3, .address_count = folded };
                IrFunction function;
                const bool created = ir_create(&input, &sizes, &function) == IR_OK;
                tier1_select_test_expect(test, created, "create atomic store fixture");
                if (created)
                {
                    function.result_type = IR_I64;
                    function.block_offsets[1] = count;
                    function.parameter_types[0] = IR_PTR;
                    function.parameter_types[1] = type;
                    function.parameter_types[2] = IR_I64;
                    tier1_select_test_node(&function, 0, IR_PARAM, IR_PTR, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
                    tier1_select_test_node(&function, 1, IR_PARAM, type, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
                    tier1_select_test_node(&function, 2, IR_PARAM, IR_I64, 2, BUSTER_IR_NONE, BUSTER_IR_NONE);
                    if (folded != 0)
                    {
                        function.addresses[0] = (IrAddress){ .offset = 8, .scale = 1 };
                        tier1_select_test_node(&function, 3, IR_ADDRESS, IR_PTR, 0, BUSTER_IR_NONE, 0);
                    }
                    tier1_select_test_node(&function, store, IR_STORE, IR_VOID, folded != 0 ? 3 : 0, 1, BUSTER_IR_NONE);
                    function.flags[store] = (uint8_t)(BUSTER_IR_ATOMIC | orders[order] << BUSTER_IR_ORDER_SHIFT);
                    function.alignment_log2[store] = (uint8_t)t;
                    if (narrow)
                    {
                        tier1_select_test_node(&function, store + 1, IR_ZEXT, IR_I64, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
                    }
                    tier1_select_test_node(&function, count - 1, IR_RET, IR_VOID, narrow ? store + 1 : 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
                    uint8_t registers[8] = { X86_REGISTER_RDI, X86_REGISTER_RSI, X86_REGISTER_RDX, X86_REGISTER_R8, X86_REGISTER_RAX, X86_REGISTER_RAX, X86_REGISTER_RAX };
                    Tier1SelectPlan plan;
                    uint32_t failed = 0;
                    const Tier1SelectError planned = tier1_select_plan(&function, 0, &output, &scratch, &plan, &failed);
                    const uint8_t rule = folded != 0 ? TIER1_RULE_STORE_ADDRESS : TIER1_RULE_STORE;
                    tier1_select_test_expect(test, planned == TIER1_SELECT_OK && plan.patterns[store].rule == rule &&
                                                       (plan.patterns[store].operation == X86_OPERATION_XCHG) == sequential,
                                              "only a seq_cst store selects xchg, including its folded address");
                    Tier1SelectCode code;
                    const Tier1SelectError emitted = planned == TIER1_SELECT_OK ? tier1_select_emit(&plan, registers, test->allowed, &output, &code, &failed) : planned;
                    tier1_select_test_expect(test, emitted == TIER1_SELECT_OK, "an atomic store emits");
                    uint32_t exchanged = 0;
                    uint32_t fences = 0;
                    bool exact = true;
                    for (uint32_t r = 0; emitted == TIER1_SELECT_OK && r < code.count; r += 1)
                    {
                        const X86Instruction record = code.records[r];
                        fences += record.form == X86_FORM_MFENCE;
                        if (record.form >= X86_FORM_XCHG_RM8_R8 && record.form <= X86_FORM_XCHG_RM64_R64)
                        {
                            exchanged += 1;
                            exact &= record.form == exchanges[t] && (record.mode & BUSTER_X86_MODE_MEMORY) != 0 && record.reg == BUSTER_TIER1_SELECT_SCRATCH;
                        }
                    }
                    tier1_select_test_expect(test, emitted == TIER1_SELECT_OK && exact && exchanged == (uint32_t)sequential && fences == 0,
                                              "a seq_cst store exchanges its exact width through the scratch, without mfence; weaker stores do neither");
                    if (emitted == TIER1_SELECT_OK && tier1_select_test_load_code(test, code.records, code.count, code.count, true))
                    {
                        uint64_t actual_memory[3] = { UINT64_C(0xa5a5a5a5a5a5a5a5), UINT64_C(0xfedcba98f0f1f2f3), UINT64_C(0x5a5a5a5a5a5a5a5a) };
                        uint64_t expected_memory[3];
                        memcpy(expected_memory, actual_memory, sizeof(actual_memory));
                        // The raw selector consumer receives canonical I8/I16 parameters; the production CFG
                        // consumer establishes them with entry MOVZX. Keep I32's upper bits to exercise its ZEXT.
                        const uint64_t desired = UINT64_C(0x8182838485868788) & (type == IR_I8 ? UINT8_MAX : type == IR_I16 ? UINT16_MAX : UINT64_MAX);
                        const uint64_t expected = tier1_select_test_interpret(&function, (uintptr_t)&expected_memory[1 - folded], desired, 0);
                        const uint64_t actual = tier1_select_test_call(test, (uintptr_t)&actual_memory[1 - folded], desired, 0);
                        tier1_select_test_expect(test, expected == actual && memcmp(actual_memory, expected_memory, sizeof(actual_memory)) == 0,
                                                  "an atomic store preserves its live desired value and writes only its object's bytes");
                    }
                    arena_pop_to(&output, 0);
                }
                arena_pop_to(&input, 0);
            }
        }
    }
    arena_release(&scratch);
    arena_release(&output);
    arena_release(&input);
}

// #1059's atomic read/modify/writes of every width, an exchange and an addition, selected and run on a
// word of guard bytes: the result and the memory the original IR's, so that a byte's or a short's xchg or lock xadd
// writes its object's bytes alone, never its 32-bit register's.
static void tier1_select_test_atomic_rmw_widths(Tier1SelectTest* test)
{
    Arena input = arena_reserve(1u << 20);
    Arena output = arena_reserve(1u << 20);
    Arena scratch = arena_reserve(1u << 20);
    static const uint8_t types[] = { IR_I8, IR_I16, IR_I32, IR_I64 };
    for (uint32_t t = 0; t < BUSTER_ARRAY_LENGTH(types); t += 1)
    {
        for (uint32_t operation = BUSTER_IR_RMW_EXCHANGE; operation <= BUSTER_IR_RMW_ADD; operation += BUSTER_IR_RMW_ADD)
        {
            const uint8_t type = types[t];
            const bool narrow = type != IR_I64;
            const uint32_t count = narrow ? 6 : 5;
            const IrSizes sizes =
            {
                .instruction_count = count,
                .block_count = 1,
                .parameter_count = 3,
            };
            IrFunction function;
            const bool created = ir_create(&input, &sizes, &function) == IR_OK;
            tier1_select_test_expect(test, created, "create atomic read/modify/write fixture");
            if (created)
            {
                function.result_type = IR_I64;
                function.block_offsets[1] = count;
                function.parameter_types[0] = IR_PTR;
                function.parameter_types[1] = type;
                function.parameter_types[2] = IR_I64;
                tier1_select_test_node(&function, 0, IR_PARAM, IR_PTR, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
                tier1_select_test_node(&function, 1, IR_PARAM, type, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
                tier1_select_test_node(&function, 2, IR_PARAM, IR_I64, 2, BUSTER_IR_NONE, BUSTER_IR_NONE);
                tier1_select_test_node(&function, 3, IR_ATOMIC_RMW, type, 0, 1, BUSTER_IR_NONE);
                function.flags[3] = (uint8_t)(BUSTER_IR_ATOMIC | 5u << BUSTER_IR_ORDER_SHIFT | operation);
                function.alignment_log2[3] = (uint8_t)t;
                if (narrow)
                {
                    tier1_select_test_node(&function, 4, IR_ZEXT, IR_I64, 3, BUSTER_IR_NONE, BUSTER_IR_NONE);
                }
                tier1_select_test_node(&function, count - 1, IR_RET, IR_VOID, count - 2, BUSTER_IR_NONE, BUSTER_IR_NONE);
                uint8_t registers[8] = { X86_REGISTER_RDI, X86_REGISTER_RSI, X86_REGISTER_RDX, narrow ? X86_REGISTER_R8 : X86_REGISTER_RAX, X86_REGISTER_RAX, X86_REGISTER_RAX };
                Tier1SelectPlan plan;
                uint32_t failed = 0;
                const Tier1SelectError planned = tier1_select_plan(&function, 0, &output, &scratch, &plan, &failed);
                char message[160];
                snprintf(message, sizeof(message), "an i%u atomic %s selects", ir_type_bits[type], operation == BUSTER_IR_RMW_ADD ? "addition" : "exchange");
                tier1_select_test_expect(test, planned == TIER1_SELECT_OK && plan.patterns[3].rule == TIER1_RULE_ATOMIC_RMW, message);
                Tier1SelectCode code;
                const Tier1SelectError emitted = planned == TIER1_SELECT_OK ? tier1_select_emit(&plan, registers, test->allowed, &output, &code, &failed) : planned;
                snprintf(message, sizeof(message), "an i%u atomic %s emits", ir_type_bits[type], operation == BUSTER_IR_RMW_ADD ? "addition" : "exchange");
                tier1_select_test_expect(test, emitted == TIER1_SELECT_OK, message);
                if (emitted == TIER1_SELECT_OK && tier1_select_test_load_code(test, code.records, code.count, code.count, true))
                {
                    // The object the middle word's first bytes, its neighbours guard bytes whose sum with the operand
                    // carries past any narrower width.
                    uint64_t actual_memory[3] = { 0xa5a5a5a5a5a5a5a5u, 0xfedcba98f0f1f2f3u, 0x5a5a5a5a5a5a5a5au };
                    uint64_t expected_memory[3];
                    memcpy(expected_memory, actual_memory, sizeof(actual_memory));
                    const uint64_t operand = 0x8182838485868788u;
                    const uint64_t expected = tier1_select_test_interpret(&function, (uintptr_t)&expected_memory[1], operand, 0);
                    const uint64_t actual = tier1_select_test_call(test, (uintptr_t)&actual_memory[1], operand, 0);
                    snprintf(message, sizeof(message), "an i%u atomic %s returns the old value and writes its object's bytes alone", ir_type_bits[type],
                             operation == BUSTER_IR_RMW_ADD ? "addition" : "exchange");
                    tier1_select_test_expect(test, expected == actual && memcmp(actual_memory, expected_memory, sizeof(actual_memory)) == 0, message);
                }
                arena_pop_to(&output, 0);
            }
            arena_pop_to(&input, 0);
        }
    }
    arena_release(&scratch);
    arena_release(&output);
    arena_release(&input);
}

// #1059's atomic compare-exchanges of every width, selected and run on a word of guard bytes, with the
// expected value the object's (the desired value stored) and another (the old value kept): the result and the memory the
// original IR's. In turn none of its operands and each of them is in rax (a copy's), which cmpxchg takes for the expected
// value, and the result is in r8 or, for an i64's, in rax, so that each of the expansion's paths around rax runs.
static void tier1_select_test_atomic_cas(Tier1SelectTest* test)
{
    Arena input = arena_reserve(1u << 20);
    Arena output = arena_reserve(1u << 20);
    Arena scratch = arena_reserve(1u << 20);
    static const uint8_t types[] = { IR_I8, IR_I16, IR_I32, IR_I64 };
    for (uint32_t t = 0; t < BUSTER_ARRAY_LENGTH(types); t += 1)
    {
        // The operand a copy puts in rax: none (3), the address (0), the expected value (1) or the desired one (2).
        for (uint32_t moved = 0; moved < 4; moved += 1)
        {
            const uint8_t type = types[t];
            const bool narrow = type != IR_I64;
            const uint32_t count = 6 + narrow;
            const IrSizes sizes =
            {
                .instruction_count = count,
                .block_count = 1,
                .parameter_count = 3,
            };
            IrFunction function;
            const bool created = ir_create(&input, &sizes, &function) == IR_OK;
            tier1_select_test_expect(test, created, "create atomic compare-exchange fixture");
            if (created)
            {
                function.result_type = IR_I64;
                function.block_offsets[1] = count;
                function.parameter_types[0] = IR_PTR;
                function.parameter_types[1] = type;
                function.parameter_types[2] = type;
                tier1_select_test_node(&function, 0, IR_PARAM, IR_PTR, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
                tier1_select_test_node(&function, 1, IR_PARAM, type, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
                tier1_select_test_node(&function, 2, IR_PARAM, type, 2, BUSTER_IR_NONE, BUSTER_IR_NONE);
                const uint32_t copied = moved < 3 ? moved : 0;
                tier1_select_test_node(&function, 3, IR_COPY, function.type[copied], copied, BUSTER_IR_NONE, BUSTER_IR_NONE);
                const uint32_t operands[3] = {
                    moved == 0 ? 3 : 0,
                    moved == 1 ? 3 : 1,
                    moved == 2 ? 3 : 2,
                };
                tier1_select_test_node(&function, 4, IR_ATOMIC_RMW, type, operands[0], operands[1], operands[2]);
                function.flags[4] = (uint8_t)(BUSTER_IR_ATOMIC | 5u << BUSTER_IR_ORDER_SHIFT | BUSTER_IR_RMW_COMPARE);
                function.alignment_log2[4] = (uint8_t)t;
                if (narrow)
                {
                    tier1_select_test_node(&function, 5, IR_ZEXT, IR_I64, 4, BUSTER_IR_NONE, BUSTER_IR_NONE);
                }
                tier1_select_test_node(&function, count - 1, IR_RET, IR_VOID, count - 2, BUSTER_IR_NONE, BUSTER_IR_NONE);
                // The copy in rax (or, with none moved, r9, an unused copy's); the result in r8, or an i64's in rax where no
                // operand is.
                const uint8_t result = narrow || moved < 3 ? X86_REGISTER_R8 : X86_REGISTER_RAX;
                uint8_t registers[8] = { X86_REGISTER_RDI, X86_REGISTER_RSI, X86_REGISTER_RDX, moved < 3 ? X86_REGISTER_RAX : X86_REGISTER_R9, result, X86_REGISTER_RAX, X86_REGISTER_RAX };
                Tier1SelectPlan plan;
                uint32_t failed = 0;
                const Tier1SelectError planned = tier1_select_plan(&function, 0, &output, &scratch, &plan, &failed);
                char message[192];
                snprintf(message, sizeof(message), "an i%u atomic compare-exchange (operand %u in rax) selects", ir_type_bits[type], moved);
                tier1_select_test_expect(test, planned == TIER1_SELECT_OK && plan.patterns[4].rule == TIER1_RULE_ATOMIC_RMW, message);
                Tier1SelectCode code;
                const Tier1SelectError emitted = planned == TIER1_SELECT_OK ? tier1_select_emit(&plan, registers, test->allowed, &output, &code, &failed) : planned;
                snprintf(message, sizeof(message), "an i%u atomic compare-exchange (operand %u in rax) emits", ir_type_bits[type], moved);
                tier1_select_test_expect(test, emitted == TIER1_SELECT_OK, message);
                for (uint32_t success = 0; emitted == TIER1_SELECT_OK && success < 2 && tier1_select_test_load_code(test, code.records, code.count, code.count, true); success += 1)
                {
                    uint64_t actual_memory[3] = { 0xa5a5a5a5a5a5a5a5u, 0xfedcba98f0f1f2f3u, 0x5a5a5a5a5a5a5a5au };
                    uint64_t expected_memory[3];
                    memcpy(expected_memory, actual_memory, sizeof(actual_memory));
                    const uint64_t compared = success != 0 ? actual_memory[1] : 0x8182838485868788u;
                    const uint64_t desired = 0x1122334455667788u;
                    const uint64_t expected = tier1_select_test_interpret(&function, (uintptr_t)&expected_memory[1], compared, desired);
                    const uint64_t actual = tier1_select_test_call(test, (uintptr_t)&actual_memory[1], compared, desired);
                    snprintf(message, sizeof(message), "an i%u atomic compare-exchange (operand %u in rax, %s) returns the old value and writes its object's bytes alone",
                             ir_type_bits[type], moved, success != 0 ? "succeeding" : "failing");
                    tier1_select_test_expect(test, expected == actual && memcmp(actual_memory, expected_memory, sizeof(actual_memory)) == 0 &&
                                                       (success == 0 || memcmp(&actual_memory[1], &desired, ir_type_bits[type] / 8) == 0),
                                             message);
                }
                arena_pop_to(&output, 0);
            }
            arena_pop_to(&input, 0);
        }
    }
    arena_release(&scratch);
    arena_release(&output);
    arena_release(&input);
}

static void tier1_select_test_errors(Tier1SelectTest* test)
{
    Arena input = arena_reserve(1u << 20);
    Arena output = arena_reserve(1u << 20);
    Arena scratch = arena_reserve(1u << 20);
    IrFunction function;
    const IrSizes sizes =
    {
        .instruction_count = 4,
        .block_count = 1,
        .constant_count = 1,
        .parameter_count = 1,
    };
    if (ir_create(&input, &sizes, &function) == IR_OK)
    {
        function.result_type = IR_I64;
        function.block_offsets[1] = 4;
        function.parameter_types[0] = IR_I64;
        function.constants[0].low = 8;
        tier1_select_test_node(&function, 0, IR_PARAM, IR_I64, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_select_test_node(&function, 1, IR_CONST, IR_I64, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_select_test_node(&function, 2, IR_MUL, IR_I64, 0, 1, BUSTER_IR_NONE);
        tier1_select_test_node(&function, 3, IR_RET, IR_VOID, 2, BUSTER_IR_NONE, BUSTER_IR_NONE);
        Tier1SelectPlan plan;
        memset(&plan, 0xa5, sizeof(plan));
        const Tier1SelectPlan before = plan;
        uint32_t node;
        // A narrow multiplication, which the selector doesn't take.
        for (uint32_t value = 0; value < 3; value += 1)
        {
            function.type[value] = IR_I16;
        }
        function.parameter_types[0] = IR_I16;
        function.result_type = IR_I16;
        Tier1SelectError error = tier1_select_plan(&function, 0, &output, &scratch, &plan, &node);
        tier1_select_test_expect(test, error == TIER1_SELECT_ERROR_UNSUPPORTED && node == 2, "unsupported narrow multiplication stays explicit");
        tier1_select_test_expect(test, output.length == 0 && scratch.length == 0 && memcmp(&plan, &before, sizeof(plan)) == 0, "failed planning is transactional");
        for (uint32_t value = 0; value < 3; value += 1)
        {
            function.type[value] = IR_I64;
        }
        function.parameter_types[0] = IR_I64;
        function.result_type = IR_I64;
        function.a[2] = 2;
        error = tier1_select_plan(&function, 0, &output, &scratch, &plan, &node);
        tier1_select_test_expect(test, error == TIER1_SELECT_ERROR_INVALID && node == 2, "semantic invalidity is not an unsupported-pattern fallback");
        function.a[2] = 0;
        Arena tiny = {0};
        error = tier1_select_plan(&function, 0, &tiny, &scratch, &plan, &node);
        tier1_select_test_expect(test, error == TIER1_SELECT_ERROR_MEMORY && tiny.length == 0 && scratch.length == 0, "plan capacity exhaustion restores both arenas");
        error = tier1_select_plan(&function, 0, &output, &scratch, &plan, &node);
        tier1_select_test_expect(test, error == TIER1_SELECT_OK, "valid fixture selects after failures");
        if (error == TIER1_SELECT_OK)
        {
            const uint64_t mark = output.length;
            uint8_t registers[4] = {X86_REGISTER_RDI, X86_REGISTER_RCX, UINT8_MAX, 0};
            Tier1SelectCode code;
            memset(&code, 0xa5, sizeof(code));
            const Tier1SelectCode previous = code;
            error = tier1_select_emit(&plan, registers, test->allowed, &output, &code, &node);
            tier1_select_test_expect(test, error == TIER1_SELECT_ERROR_ALLOCATION && output.length == mark && memcmp(&code, &previous, sizeof(code)) == 0, "unlowered spill rejected transactionally");
            registers[2] = X86_REGISTER_R11;
            error = tier1_select_emit(&plan, registers, test->allowed, &output, &code, &node);
            tier1_select_test_expect(test, error == TIER1_SELECT_ERROR_ALLOCATION, "reserved scratch register rejected");
            registers[2] = X86_REGISTER_RAX;
            const uint8_t allowed_return = test->allowed[X86_FORM_RET];
            test->allowed[X86_FORM_RET] = 0;
            error = tier1_select_emit(&plan, registers, test->allowed, &output, &code, &node);
            test->allowed[X86_FORM_RET] = allowed_return;
            tier1_select_test_expect(test, error == TIER1_SELECT_ERROR_TARGET && output.length == mark, "target form eligibility fails closed");
            registers[0] = X86_REGISTER_RSI;
            error = tier1_select_emit(&plan, registers, test->allowed, &output, &code, &node);
            tier1_select_test_expect(test, error == TIER1_SELECT_ERROR_ALLOCATION && node == 0, "incoming argument register cannot be guessed");
        }
        arena_pop_to(&output, 0);
    }
    else
    {
        tier1_select_test_expect(test, false, "create failure fixture");
    }
    arena_pop_to(&input, 0);
    if (ir_create(&input, &(IrSizes){0}, &function) == IR_OK)
    {
        Tier1SelectPlan plan;
        Tier1SelectCode code;
        uint32_t node;
        const Tier1SelectError planned = tier1_select_plan(&function, 0, &output, &scratch, &plan, &node);
        const Tier1SelectError emitted = planned == TIER1_SELECT_OK ? tier1_select_emit(&plan, 0, test->allowed, &output, &code, &node) : planned;
        tier1_select_test_expect(test, emitted == TIER1_SELECT_OK && code.count == 0 && code.branch_count == 0 && plan.effective_use_count == 0, "empty function accepts null value columns");
    }
    arena_release(&scratch);
    arena_release(&output);
    arena_release(&input);
}

static void tier1_select_test_guarded(Tier1SelectTest* test)
{
    Arena input = arena_reserve(1u << 20);
    Arena output = arena_reserve(1u << 20);
    Arena scratch = arena_reserve(1u << 20);
    const uint32_t counts[] = {1, 15, 16, 17, 31, 32, 33};
    for (uint32_t t = 0; t < BUSTER_ARRAY_LENGTH(counts); t += 1)
    {
        const uint32_t n = counts[t];
        IrFunction function;
        const IrSizes sizes =
        {
            .instruction_count = n,
            .block_count = 1,
            .constant_count = n - 1,
        };
        if (ir_create(&input, &sizes, &function) == IR_OK)
        {
            function.block_offsets[1] = n;
            function.result_type = n == 1 ? IR_VOID : IR_I64;
            for (uint32_t i = 0; i + 1 < n; i += 1)
            {
                function.constants[i].low = i * 17;
                tier1_select_test_node(&function, i, IR_CONST, IR_I64, i, BUSTER_IR_NONE, BUSTER_IR_NONE);
            }
            tier1_select_test_node(&function, n - 1, IR_RET, IR_VOID, n == 1 ? BUSTER_IR_NONE : n - 2, BUSTER_IR_NONE, BUSTER_IR_NONE);
            uint8_t* mapping = mmap(0, 14 * 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
            if (mapping != MAP_FAILED)
            {
                void* source[7] = {function.op, function.type, function.flags, function.alignment_log2, function.a, function.b, function.c};
                void* columns[7];
                bool protected = true;
                for (uint32_t column = 0; column < 7; column += 1)
                {
                    const uint32_t bytes = n * (column < 4 ? 1 : 4);
                    columns[column] = mapping + (column * 2 + 1) * 4096 - bytes;
                    memcpy(columns[column], source[column], bytes);
                    protected &= mprotect(mapping + (column * 2 + 1) * 4096, 4096, PROT_NONE) == 0;
                }
                function.op = columns[0];
                function.type = columns[1];
                function.flags = columns[2];
                function.alignment_log2 = columns[3];
                function.a = columns[4];
                function.b = columns[5];
                function.c = columns[6];
                tier1_select_test_expect(test, protected, "guard pages protected");
                Tier1SelectPlan plan;
                uint32_t node;
                const Tier1SelectError error = tier1_select_plan(&function, 0, &output, &scratch, &plan, &node);
                tier1_select_test_expect(test, error == TIER1_SELECT_OK, "exact unpadded IR columns at guard pages");
                arena_pop_to(&output, 0);
                munmap(mapping, 14 * 4096);
            }
            else
            {
                tier1_select_test_expect(test, false, "guard mapping");
            }
        }
        arena_pop_to(&input, 0);
    }
    arena_release(&scratch);
    arena_release(&output);
    arena_release(&input);
}

static void tier1_select_test_calls(Tier1SelectTest* test)
{
    Arena input = arena_reserve(1u << 20);
    Arena output = arena_reserve(8u << 20);
    Arena scratch = arena_reserve(8u << 20);
    const uint8_t result_types[] =
    {
        IR_VOID,
        IR_I32,
        IR_I64,
        IR_PTR,
    };
    const uint8_t parameter_types[] =
    {
        IR_I32,
        IR_I64,
        IR_PTR,
        IR_I32,
        IR_I64,
        IR_PTR,
    };
    const uint32_t ordered[] =
    {
        5,
        0,
        1,
        1,
        4,
        2,
        0,
    };
    for (uint32_t type = 0; type < BUSTER_ARRAY_LENGTH(result_types); type += 1)
    {
        for (uint32_t arguments = 0; arguments <= BUSTER_TIER1_SELECT_CALL_ARGUMENTS; arguments += 1)
        {
            for (uint32_t mode = 0; mode < 2; mode += 1)
            {
                const uint32_t calls = mode == 0 ? 1 : 17;
                const uint32_t count = 6 + calls + 1;
                const IrSizes sizes =
                {
                    .instruction_count = count,
                    .block_count = 1,
                    .extra_count = BUSTER_TIER1_SELECT_MAX_ARGUMENTS + 1,
                    .call_count = 1,
                    .call_type_count = BUSTER_TIER1_SELECT_MAX_ARGUMENTS + 1,
                    .parameter_count = 6,
                };
                IrFunction function;
                const bool created = ir_create(&input, &sizes, &function) == IR_OK;
                tier1_select_test_expect(test, created, "create direct-call selection fixture");
                if (created)
                {
                    function.result_type = result_types[type];
                    function.symbol_count = 2;
                    function.block_offsets[1] = count;
                    memcpy(function.parameter_types, parameter_types, sizeof(parameter_types));
                    for (uint32_t p = 0; p < 6; p += 1)
                    {
                        tier1_select_test_node(&function, p, IR_PARAM, parameter_types[p], p, BUSTER_IR_NONE, BUSTER_IR_NONE);
                    }
                    // Room for one argument more than a call passes, the arguments past the seventh repeating them.
                    for (uint32_t p = 0; p < BUSTER_TIER1_SELECT_MAX_ARGUMENTS + 1; p += 1)
                    {
                        function.extra[p] = ordered[p % 7];
                        function.call_types[p] = parameter_types[ordered[p % 7]];
                    }
                    function.calls[0] = (IrCall)
                    {
                        .argument_count = arguments,
                        .parameter_count = arguments,
                        .result_type = result_types[type],
                    };
                    for (uint32_t c = 0; c < calls; c += 1)
                    {
                        tier1_select_test_node(&function, 6 + c, IR_CALL, result_types[type], 1, 0, BUSTER_IR_NONE);
                    }
                    tier1_select_test_node(&function, count - 1, IR_RET, IR_VOID, result_types[type] == IR_VOID ? BUSTER_IR_NONE : count - 2, BUSTER_IR_NONE, BUSTER_IR_NONE);
                    Tier1SelectPlan selected;
                    uint32_t failed_node = 0;
                    const Tier1SelectError planned_error = tier1_select_plan(&function, 0, &output, &scratch, &selected, &failed_node);
                    tier1_select_test_expect(test, planned_error == TIER1_SELECT_OK && failed_node == BUSTER_IR_NONE && scratch.length == 0, "bounded direct call selects");
                    if (planned_error == TIER1_SELECT_OK)
                    {
                        const uint32_t expected_uses = calls * arguments + (result_types[type] != IR_VOID);
                        tier1_select_test_expect(test, selected.effective_use_count == expected_uses, "call CSR capacity covers more than three uses per instruction");
                        const Tier1SelectPlan* plan = &selected;
                        for (uint32_t c = 0; c < calls; c += 1)
                        {
                            const uint32_t node = 6 + c;
                            const Tier1SelectPattern* pattern = &plan->patterns[node];
                            tier1_select_test_expect(test, pattern->rule == TIER1_RULE_CALL && pattern->immediate == 1 && pattern->width == tier1_select_width(result_types[type]) && pattern->fold_count == 0 && plan->covered[node] == 0, "CALL pattern publishes symbol and result width without folding");
                            for (uint32_t p = 0; p < BUSTER_TIER1_SELECT_VALUES; p += 1)
                            {
                                tier1_select_test_expect(test, pattern->values[p] == BUSTER_IR_NONE, "CALL ordinary value slots remain absent");
                            }
                            const uint32_t first = plan->effective_use_offsets[node];
                            tier1_select_test_expect(test, plan->effective_use_offsets[node + 1] - first == arguments, "one effective use per ordered call argument");
                            for (uint32_t p = 0; p < arguments; p += 1)
                            {
                                tier1_select_test_expect(test, plan->effective_use_values[first + p] == ordered[p], "call argument order and duplicate uses are retained");
                            }
                        }
                        uint8_t registers[24];
                        memset(registers, UINT8_MAX, sizeof(registers));
                        Tier1SelectCode code;
                        memset(&code, 0xa5, sizeof(code));
                        const Tier1SelectCode before = code;
                        const uint64_t mark = output.length;
                        uint32_t failed = 0;
                        const Tier1SelectError error = tier1_select_emit(plan, registers, test->allowed, &output, &code, &failed);
                        tier1_select_test_expect(test, error == TIER1_SELECT_ERROR_UNSUPPORTED && failed == 6 && output.length == mark && memcmp(&code, &before, sizeof(code)) == 0, "legacy emitter refuses call plan transactionally before allocation checks");
                    }
                    if (calls == 1 && arguments == 6 && result_types[type] == IR_I64)
                    {
                        for (uint32_t refusal = 0; refusal < 9; refusal += 1)
                        {
                            const IrCall saved = function.calls[0];
                            if (refusal == 0)
                            {
                                function.calls[0].variadic = true;
                            }
                            else if (refusal == 1)
                            {
                                function.calls[0].argument_count = BUSTER_TIER1_SELECT_MAX_ARGUMENTS + 1;
                                function.calls[0].parameter_count = BUSTER_TIER1_SELECT_MAX_ARGUMENTS + 1;
                            }
                            else if (refusal == 7)
                            {
                                function.calls[0].argument_count = 7;
                                function.calls[0].parameter_count = 7;
                            }
                            else if (refusal == 2)
                            {
                                function.op[6] = IR_CALL_INDIRECT;
                                function.a[6] = 2;
                            }
                            else if (refusal == 3)
                            {
                                function.parameter_types[5] = IR_I1;
                                function.type[5] = IR_I1;
                                function.call_types[0] = IR_I1;
                            }
                            else if (refusal == 4 || refusal == 8)
                            {
                                // A double's result is taken (#141), and a long double's, in st0 (#141).
                                const uint8_t floating = refusal == 4 ? IR_F64 : IR_F80;
                                function.result_type = floating;
                                function.type[6] = floating;
                                function.calls[0].result_type = floating;
                            }
                            else if (refusal == 5)
                            {
                                function.calls[0].result_type = IR_I32;
                            }
                            else
                            {
                                function.calls[0].argument_first = function.extra_count;
                            }
                            Tier1SelectPlan rejected;
                            memset(&rejected, 0xa5, sizeof(rejected));
                            const Tier1SelectPlan before = rejected;
                            const uint64_t mark = output.length;
                            uint32_t failed = 0;
                            const Tier1SelectError error = tier1_select_plan(&function, 0, &output, &scratch, &rejected, &failed);
                            // A variadic call of integer arguments (its AL zero), a call through a pointer
                            // (tier1_call_test.c runs both), a call of seven, its last on the stack, a double's
                            // result (#141, tier1_stack_test.c and tier1_float_test.c) and a long double's (#141,
                            // tier1_wide_test.c) are taken.
                            const bool taken = refusal == 0 || refusal == 2 || refusal == 4 || refusal == 7 || refusal == 8;
                            const bool unsupported = refusal < 5;
                            const Tier1SelectError expected = taken ? TIER1_SELECT_OK : unsupported ? TIER1_SELECT_ERROR_UNSUPPORTED : TIER1_SELECT_ERROR_INVALID;
                            tier1_select_test_expect(test, error == expected && (taken || !unsupported || failed == 6), "unsupported call ABI and invalid IR remain distinct");
                            tier1_select_test_expect(test, error == TIER1_SELECT_OK || (output.length == mark && scratch.length == 0 && memcmp(&rejected, &before, sizeof(rejected)) == 0), "call refusal preserves result and arena lengths");
                            arena_pop_to(&output, mark);
                            function.calls[0] = saved;
                            function.op[6] = IR_CALL;
                            function.a[6] = 1;
                            function.parameter_types[5] = parameter_types[5];
                            function.type[5] = parameter_types[5];
                            function.call_types[0] = parameter_types[5];
                            function.result_type = IR_I64;
                            function.type[6] = IR_I64;
                        }
                    }
                }
                arena_pop_to(&input, 0);
                arena_pop_to(&output, 0);
            }
        }
    }
    arena_release(&scratch);
    arena_release(&output);
    arena_release(&input);
}

static void tier1_select_test_call_barriers(Tier1SelectTest* test)
{
    Arena input = arena_reserve(1u << 20);
    Arena output = arena_reserve(8u << 20);
    Arena scratch = arena_reserve(8u << 20);
    for (uint32_t shape = 0; shape < 6; shape += 1)
    {
        const IrSizes sizes =
        {
            .instruction_count = shape == 3 ? 5 : 6,
            .block_count = 1,
            .constant_count = 1,
            .address_count = 1,
            .call_count = 1,
            .parameter_count = shape == 1 || shape == 2 ? 2 : 1,
        };
        IrFunction function;
        const bool created = ir_create(&input, &sizes, &function) == IR_OK;
        tier1_select_test_expect(test, created, "create call barrier fixture");
        if (created)
        {
            function.result_type = IR_I64;
            function.symbol_count = 2;
            function.block_offsets[1] = function.instruction_count;
            function.parameter_types[0] = shape == 1 || shape == 2 ? IR_PTR : IR_I64;
            function.constants[0].low = 3;
            function.addresses[0].scale = 1;
            tier1_select_test_node(&function, 0, IR_PARAM, function.parameter_types[0], 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
            function.calls[0].result_type = IR_VOID;
            if (shape == 0 || shape == 4)
            {
                const uint32_t constant = shape == 0 ? 1 : 2;
                const uint32_t shift = shape == 0 ? 2 : 3;
                const uint32_t call = shape == 0 ? 3 : 1;
                tier1_select_test_node(&function, constant, IR_CONST, IR_I64, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
                tier1_select_test_node(&function, shift, IR_SHL, IR_I64, 0, constant, BUSTER_IR_NONE);
                tier1_select_test_node(&function, call, IR_CALL, IR_VOID, 1, 0, BUSTER_IR_NONE);
                tier1_select_test_node(&function, 4, IR_ADD, IR_I64, 0, shift, BUSTER_IR_NONE);
                tier1_select_test_node(&function, 5, IR_RET, IR_VOID, 4, BUSTER_IR_NONE, BUSTER_IR_NONE);
            }
            else if (shape == 1 || shape == 2)
            {
                function.parameter_types[1] = IR_I64;
                tier1_select_test_node(&function, 1, IR_PARAM, IR_I64, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
                tier1_select_test_node(&function, 2, shape == 1 ? IR_LOAD : IR_ADDRESS, shape == 1 ? IR_I64 : IR_PTR, 0, shape == 1 ? BUSTER_IR_NONE : 1, shape == 1 ? BUSTER_IR_NONE : 0);
                tier1_select_test_node(&function, 3, IR_CALL, IR_VOID, 1, 0, BUSTER_IR_NONE);
                tier1_select_test_node(&function, 4, shape == 1 ? IR_ADD : IR_LOAD, IR_I64, shape == 1 ? 1 : 2, shape == 1 ? 2 : BUSTER_IR_NONE, BUSTER_IR_NONE);
                tier1_select_test_node(&function, 5, IR_RET, IR_VOID, 4, BUSTER_IR_NONE, BUSTER_IR_NONE);
            }
            else if (shape == 3)
            {
                tier1_select_test_node(&function, 1, IR_CONST, IR_I64, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
                tier1_select_test_node(&function, 2, IR_CALL, IR_VOID, 1, 0, BUSTER_IR_NONE);
                tier1_select_test_node(&function, 3, IR_ADD, IR_I64, 0, 1, BUSTER_IR_NONE);
                tier1_select_test_node(&function, 4, IR_RET, IR_VOID, 3, BUSTER_IR_NONE, BUSTER_IR_NONE);
            }
            else
            {
                tier1_select_test_node(&function, 1, IR_CONST, IR_I64, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
                tier1_select_test_node(&function, 2, IR_CALL, IR_VOID, 1, 0, BUSTER_IR_NONE);
                tier1_select_test_node(&function, 3, IR_SHL, IR_I64, 0, 1, BUSTER_IR_NONE);
                tier1_select_test_node(&function, 4, IR_COPY, IR_I64, 3, BUSTER_IR_NONE, BUSTER_IR_NONE);
                tier1_select_test_node(&function, 5, IR_RET, IR_VOID, 4, BUSTER_IR_NONE, BUSTER_IR_NONE);
            }
            Tier1SelectPlan plan;
            uint32_t failed = 0;
            const Tier1SelectError error = tier1_select_plan(&function, 0, &output, &scratch, &plan, &failed);
            tier1_select_test_expect(test, error == TIER1_SELECT_OK, "call-separated patterns remain selectable");
            if (error == TIER1_SELECT_OK)
            {
                const uint32_t before = shape == 3 || shape == 5 ? 1 : shape == 4 ? 3 : 2;
                const uint32_t consumer = shape == 3 || shape == 5 ? 3 : 4;
                tier1_select_test_expect(test, (plan.covered[before] != 0) == (shape != 1), "calls block memory folding while preserving pure and constant folds");
                if (shape == 1)
                {
                    bool used = false;
                    for (uint32_t use = plan.effective_use_offsets[consumer]; use < plan.effective_use_offsets[consumer + 1]; use += 1)
                    {
                        used |= plan.effective_use_values[use] == before;
                    }
                    tier1_select_test_expect(test, used, "pre-call load remains a physical use after call");
                }
                else if (shape == 5)
                {
                    tier1_select_test_expect(test, plan.patterns[3].rule == TIER1_RULE_IMMEDIATE && plan.patterns[3].immediate == 3, "constant before call still selects an immediate shift after call");
                }
            }
            arena_pop_to(&output, 0);
        }
        arena_pop_to(&input, 0);
    }
    arena_release(&scratch);
    arena_release(&output);
    arena_release(&input);
}

static void tier1_select_test_conversions(Tier1SelectTest* test)
{
    Arena input = arena_reserve(1u << 20);
    Arena output = arena_reserve(1u << 20);
    Arena scratch = arena_reserve(1u << 20);
    const uint8_t types[] =
    {
        IR_I1,
        IR_I8,
        IR_I16,
        IR_I32,
        IR_I64,
    };
    const uint8_t operations[] =
    {
        IR_TRUNC,
        IR_ZEXT,
        IR_SEXT,
    };
    const uint8_t destinations[] =
    {
        X86_REGISTER_RAX,
        X86_REGISTER_RDI,
        X86_REGISTER_RSI,
        X86_REGISTER_R8,
        X86_REGISTER_R10,
    };
    const uint64_t samples[] =
    {
        0,
        1,
        0x7f,
        0x80,
        0xff,
        0x100,
        0x7fff,
        0x8000,
        0xffff,
        0x10000,
        INT32_MAX,
        UINT64_C(0x80000000),
        UINT32_MAX,
        UINT64_C(0x100000000),
        UINT64_MAX,
    };
    uint64_t random = UINT64_C(0xba5e48d301c7602f);
    for (uint32_t operation = 0; operation < BUSTER_ARRAY_LENGTH(operations); operation += 1)
    {
        for (uint32_t from = 0; from < BUSTER_ARRAY_LENGTH(types); from += 1)
        {
            for (uint32_t to = 1; to < BUSTER_ARRAY_LENGTH(types); to += 1)
            {
                const uint32_t op = operations[operation];
                const bool supported = op == IR_TRUNC ? from > to : from < to && (op == IR_ZEXT || from != 0);
                if (supported)
                {
                    const uint32_t converted = from == 0 ? 3 : from == 4 ? 1 : 2;
                    const uint32_t returned = converted + (to != 4);
                    const uint32_t count = returned + 2;
                    const IrSizes sizes =
                    {
                        .instruction_count = count,
                        .block_count = 1,
                        .constant_count = from == 0,
                        .parameter_count = 1,
                    };
                    IrFunction function;
                    if (ir_create(&input, &sizes, &function) == IR_OK)
                    {
                        function.result_type = IR_I64;
                        function.block_offsets[1] = count;
                        function.parameter_types[0] = IR_I64;
                        tier1_select_test_node(&function, 0, IR_PARAM, IR_I64, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
                        if (from == 0)
                        {
                            tier1_select_test_node(&function, 1, IR_CONST, IR_I64, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
                            tier1_select_test_node(&function, 2, IR_ICMP, IR_I1, 0, 1, IR_NE);
                        }
                        else if (from != 4)
                        {
                            tier1_select_test_node(&function, 1, IR_TRUNC, types[from], 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
                        }
                        tier1_select_test_node(&function, converted, (uint8_t)op, types[to], converted - 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
                        if (to != 4)
                        {
                            tier1_select_test_node(&function, returned, IR_ZEXT, IR_I64, converted, BUSTER_IR_NONE, BUSTER_IR_NONE);
                        }
                        tier1_select_test_node(&function, count - 1, IR_RET, IR_VOID, returned, BUSTER_IR_NONE, BUSTER_IR_NONE);
                        Tier1SelectPlan selected;
                        uint32_t failed;
                        const Tier1SelectError planned = tier1_select_plan(&function, 0, &output, &scratch, &selected, &failed);
                        tier1_select_test_expect(test, planned == TIER1_SELECT_OK && scratch.length == 0, "integer conversion selects with restored scratch");
                        if (planned == TIER1_SELECT_OK)
                        {
                            const Tier1SelectPlan* plan = &selected;
                            const uint32_t first = plan->effective_use_offsets[converted];
                            if (from == 0)
                            {
                                // A comparison's truth value as an integer is the comparison's canonical result.
                                tier1_select_test_expect(test, plan->patterns[converted].rule == TIER1_RULE_COMPARE_IMMEDIATE && plan->patterns[converted].condition == IR_NE &&
                                                                   plan->effective_use_offsets[converted + 1] == first + 1 && plan->effective_use_values[first] == 0 &&
                                                                   plan->covered[1] && plan->covered[2] && !plan->covered[converted],
                                                         "a comparison's zero extension is the comparison's setcc, reading its operand");
                            }
                            else
                            {
                                const bool projected = op == IR_SEXT && from < 4;
                                const uint32_t source = projected ? 0 : converted - 1;
                                tier1_select_test_expect(test, plan->effective_use_offsets[converted + 1] == first + 1 && plan->effective_use_values[first] == source && !plan->covered[converted] &&
                                                           (!projected || plan->covered[converted - 1]), "conversion preserves its exact source use, projecting low bits past a single-use register truncation");
                                const bool narrow_copy = op == IR_ZEXT && (from == 1 || from == 2);
                                if (narrow_copy)
                                {
                                    tier1_select_test_expect(test, plan->patterns[converted].rule == TIER1_RULE_COPY, "zero extension of a canonical narrow value selects a copy");
                                    tier1_select_test_expect(test, plan->patterns[converted].width == tier1_select_width(types[to]) && plan->patterns[converted].source_width == ir_type_bits[types[from]] / 8, "narrow copy keeps canonical width with its narrow source width");
                                }
                                else
                                {
                                    tier1_select_test_expect(test, plan->patterns[converted].width == ir_type_bits[types[to]] / 8 && plan->patterns[converted].source_width == ir_type_bits[types[from]] / 8, "conversion keeps logical widths separately from register storage");
                                }
                            }
                            for (uint32_t destination = 0; destination < BUSTER_ARRAY_LENGTH(destinations); destination += 1)
                            {
                                uint8_t registers[8];
                                memset(registers, destinations[destination], sizeof(registers));
                                registers[0] = X86_REGISTER_RDI;
                                if (from == 0)
                                {
                                    registers[1] = X86_REGISTER_R9;
                                }
                                const uint64_t mark = output.length;
                                Tier1SelectCode code;
                                const Tier1SelectError emitted = tier1_select_emit(plan, registers, test->allowed, &output, &code, &failed);
                                tier1_select_test_expect(test, emitted == TIER1_SELECT_OK, "conversion emits for aliasing and low-byte register assignments");
                                if (emitted == TIER1_SELECT_OK && tier1_select_test_load_code(test, code.records, code.count, code.count, true))
                                {
                                    for (uint32_t sample = 0; sample < 47; sample += 1)
                                    {
                                        const uint64_t value = sample < BUSTER_ARRAY_LENGTH(samples) ? samples[sample] : tier1_select_test_random(&random);
                                        const uint64_t expected = tier1_select_test_interpret(&function, value, 0, 0);
                                        const uint64_t actual = tier1_select_test_call(test, value, 0, 0);
                                        tier1_select_test_expect(test, actual == expected, "conversion and canonical high bits match independent IR arithmetic");
                                    }
                                }
                                arena_pop_to(&output, mark);
                            }
                        }
                    }
                    else
                    {
                        tier1_select_test_expect(test, false, "create integer conversion fixture");
                    }
                    arena_pop_to(&input, 0);
                    arena_pop_to(&output, 0);
                }
            }
        }
    }
    arena_release(&scratch);
    arena_release(&output);
    arena_release(&input);
}

static void tier1_select_test_copy_elision(Tier1SelectTest* test)
{
    // Issue #981: a copy from canonical storage in its own register is nothing. Issue #1116: so is a 32-bit copy of an
    // I32 and a truncation to I32, whose upper half is unspecified. Zero extensions and narrow truncations always emit.
    for (uint32_t width = 4; width <= 8; width += 4)
    {
        const Tier1SelectHoles same =
        {
            .rule = TIER1_RULE_COPY,
            .width = (uint8_t)width,
            .source_width = 0,
            .destination = X86_REGISTER_RAX,
            .left = X86_REGISTER_RAX,
        };
        tier1_select_test_expect(test, tier1_select_expand(&same).count == 0, "same-register copy emits nothing at either width");
        Tier1SelectHoles moved = same;
        moved.left = X86_REGISTER_RCX;
        const Tier1SelectRecords copy = tier1_select_expand(&moved);
        tier1_select_test_expect(test, copy.count == 1 && copy.records[0].form == (width == 8 ? X86_FORM_MOV_R64_RM64 : X86_FORM_MOV_R32_RM32), "copy to another register moves the full storage width");
    }
    const uint8_t narrow_widths[] = {1, 2, 4};
    for (uint32_t s = 0; s < 3; s += 1)
    {
        const uint8_t source = narrow_widths[s];
        Tier1SelectHoles narrow =
        {
            .rule = TIER1_RULE_COPY,
            .width = 4,
            .source_width = source,
            .destination = X86_REGISTER_RAX,
            .left = X86_REGISTER_RAX,
        };
        tier1_select_test_expect(test, tier1_select_expand(&narrow).count == 0, "same-register copy of a canonical narrow value emits nothing");
        narrow.left = X86_REGISTER_RCX;
        const Tier1SelectRecords moved = tier1_select_expand(&narrow);
        tier1_select_test_expect(test, moved.count == 1 && moved.records[0].form == X86_FORM_MOV_R32_RM32, "narrow copy to another register moves");
        Tier1SelectHoles wide =
        {
            .rule = TIER1_RULE_COPY,
            .width = 8,
            .source_width = source,
            .destination = X86_REGISTER_RAX,
            .left = X86_REGISTER_RAX,
        };
        tier1_select_test_expect(test, tier1_select_expand(&wide).count == 0, "same-register 64-bit narrow copy emits nothing");
        wide.left = X86_REGISTER_RCX;
        const Tier1SelectRecords wide_moved = tier1_select_expand(&wide);
        tier1_select_test_expect(test, wide_moved.count == 1 && wide_moved.records[0].form == X86_FORM_MOV_R64_RM64, "64-bit narrow copy to another register moves the full storage width");
        Tier1SelectHoles zext =
        {
            .rule = TIER1_RULE_ZERO_EXTEND,
            .width = 8,
            .source_width = source,
            .destination = X86_REGISTER_RAX,
            .left = X86_REGISTER_RAX,
        };
        const Tier1SelectRecords extended = tier1_select_expand(&zext);
        tier1_select_test_expect(test, extended.count == 1, "zero extension always emits, even in place");
        Tier1SelectHoles truncated =
        {
            .rule = TIER1_RULE_TRUNCATE,
            .width = source,
            .destination = X86_REGISTER_RAX,
            .left = X86_REGISTER_RAX,
        };
        const Tier1SelectRecords trunc = tier1_select_expand(&truncated);
        const uint16_t clear = source == 1 ? X86_FORM_MOVZX_R32_RM8 : X86_FORM_MOVZX_R32_RM16;
        tier1_select_test_expect(test, source == 4 ? trunc.count == 0 : trunc.count == 1 && trunc.records[0].form == clear,
                                 "same-register narrow truncation clears bits past its width, and one to I32 emits nothing");
        truncated.left = X86_REGISTER_RCX;
        const Tier1SelectRecords trunc_moved = tier1_select_expand(&truncated);
        tier1_select_test_expect(test, trunc_moved.count == 1 && trunc_moved.records[0].form == (source == 4 ? X86_FORM_MOV_R32_RM32 : clear) &&
                                 trunc_moved.records[0].reg == X86_REGISTER_RAX && trunc_moved.records[0].rm == X86_REGISTER_RCX,
                                 "truncation to another register moves or clears into it");
    }
}

// #1219: native values, including unspecified ABI upper halves and no-write identities, alongside selected shapes.
// Deliberately coalesce the whole conversion chain in RDI: moving it to another 32-bit register would hide a bad proof.
static void tier1_select_test_known_bits(Tier1SelectTest* test)
{
    Arena input = arena_reserve(1u << 20);
    Arena output = arena_reserve(1u << 20);
    Arena scratch = arena_reserve(1u << 20);
    const uint64_t samples[] = { 0, 1, 0x7f, 0x80, 0xff, 0x100, 0x7fff, 0x8000, 0xffff, INT32_MAX, UINT32_MAX, UINT64_C(0xa55a120080000000), UINT64_MAX };
    uint64_t random = UINT64_C(0x1219b175a55a9001);
    for (uint32_t shape = 0; shape < 31; shape += 1)
    {
        const bool load = (shape >= 15 && shape <= 18) || shape == 24 || shape == 25 || shape == 29;
        const bool wide = shape == 1 || shape == 11 || shape == 12 || shape == 13 || shape == 14 || shape == 23 || shape == 26;
        const bool dynamic = shape == 9;
        const IrSizes sizes = { .instruction_count = 10, .block_count = 1, .constant_count = shape == 30 ? 3 : shape >= 27 ? 2 : !dynamic, .parameter_count = 1 + dynamic };
        IrFunction function;
        const bool created = ir_create(&input, &sizes, &function) == IR_OK;
        tier1_select_test_expect(test, created, "create known-bit regression");
        if (created)
        {
            function.result_type = IR_I64;
            function.parameter_types[0] = load ? IR_PTR : wide ? IR_I64 : IR_I32;
            tier1_select_test_node(&function, 0, IR_PARAM, function.parameter_types[0], 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
            if (dynamic)
            {
                function.parameter_types[1] = IR_I32;
                tier1_select_test_node(&function, 1, IR_PARAM, IR_I32, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
            }
            else
            {
                function.constants[0].low = shape == 30 ? UINT32_C(0x1ffffff) : shape == 2 || shape == 11 || shape == 22 || shape == 27 || shape == 28 ? 255 : shape == 3 ? UINT64_C(0x80000000) : shape == 12 || shape >= 19 ? 65535 : shape == 5 || shape == 10 ? 0 : 1;
                tier1_select_test_node(&function, 1, IR_CONST, wide ? IR_I64 : IR_I32, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
            }
            const uint32_t op = shape == 0 ? IR_COPY : shape == 1 || shape == 13 || shape == 14 || shape == 23 || shape == 26 ? IR_TRUNC : shape == 2 || shape == 3 || shape == 11 || shape == 12 || (shape >= 19 && shape <= 22) || shape == 27 || shape == 28 || shape == 30 ? IR_AND :
                                shape == 4 || shape == 5 || dynamic ? IR_LSHR : shape == 10 ? IR_SHL : shape == 6 ? IR_ADD : load ? IR_LOAD : IR_MUL;
            const uint32_t narrow = shape == 16 || shape == 25 || shape == 26 ? IR_I16 : shape == 17 || shape == 29 ? IR_I32 : IR_I8;
            const uint32_t type = load || shape == 13 || shape == 14 || (shape >= 23 && shape <= 26) ? narrow : shape == 11 || shape == 12 ? IR_I64 : IR_I32;
            tier1_select_test_node(&function, 2, (uint8_t)op, (uint8_t)type, shape == 8 ? 1 : 0, shape == 8 ? 0 : op == IR_TRUNC || op == IR_LOAD || op == IR_COPY ? BUSTER_IR_NONE : 1, BUSTER_IR_NONE);
            function.flags[2] = shape == 18 ? BUSTER_IR_VOLATILE : 0;
            uint32_t converted = 3;
            if (shape == 11 || shape == 12)
            {
                tier1_select_test_node(&function, 3, IR_TRUNC, shape == 11 ? IR_I8 : IR_I16, 2, BUSTER_IR_NONE, BUSTER_IR_NONE);
                converted = 4;
            }
            else if (shape == 13)
            {
                tier1_select_test_node(&function, 3, IR_SEXT, IR_I32, 2, BUSTER_IR_NONE, BUSTER_IR_NONE);
                tier1_select_test_node(&function, 4, IR_TRUNC, IR_I8, 3, BUSTER_IR_NONE, BUSTER_IR_NONE);
                converted = 5;
            }
            else if (shape >= 19 && shape <= 22)
            {
                tier1_select_test_node(&function, 3, shape == 19 ? IR_ADD : shape == 20 ? IR_SUB : IR_MUL, IR_I32, 2, 2, BUSTER_IR_NONE);
                converted = 4;
            }
            else if (shape >= 23 && shape <= 26)
            {
                tier1_select_test_node(&function, 3, IR_SEXT, IR_I32, 2, BUSTER_IR_NONE, BUSTER_IR_NONE);
                converted = 4;
            }
            else if (shape >= 27)
            {
                function.constants[1].low = shape == 30 ? UINT32_C(0xffffff) : shape == 28 ? (uint32_t)-127 : 127;
                tier1_select_test_node(&function, 3, IR_CONST, IR_I32, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
                tier1_select_test_node(&function, 4, shape == 28 ? IR_ADD : IR_SUB, IR_I32, 2, 3, BUSTER_IR_NONE);
                converted = 5;
                if (shape == 30)
                {
                    function.constants[2].low = 1;
                    tier1_select_test_node(&function, 5, IR_CONST, IR_I32, 2, BUSTER_IR_NONE, BUSTER_IR_NONE);
                    tier1_select_test_node(&function, 6, IR_ADD, IR_I32, 4, 5, BUSTER_IR_NONE);
                    converted = 7;
                }
            }
            const bool sign = shape == 2 || shape == 3 || shape == 4 || shape == 12 || shape >= 13;
            tier1_select_test_node(&function, converted, sign ? IR_SEXT : IR_ZEXT, shape == 13 ? IR_I32 : IR_I64, converted - 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
            uint32_t returned = converted;
            if (shape == 13)
            {
                returned += 1;
                tier1_select_test_node(&function, returned, IR_ZEXT, IR_I64, converted, BUSTER_IR_NONE, BUSTER_IR_NONE);
            }
            tier1_select_test_node(&function, returned + 1, IR_RET, IR_VOID, returned, BUSTER_IR_NONE, BUSTER_IR_NONE);
            function.instruction_count = returned + 2;
            function.block_offsets[1] = function.instruction_count;
            Tier1SelectPlan plan;
            uint32_t failed = BUSTER_IR_NONE;
            const Tier1SelectError planned = tier1_select_plan(&function, 0, &output, &scratch, &plan, &failed);
            tier1_select_test_expect(test, planned == TIER1_SELECT_OK, "known-bit regression selects");
            if (planned == TIER1_SELECT_OK)
            {
                const uint32_t rule = shape == 20 ? TIER1_RULE_REGISTER : shape == 27 || shape == 28 || shape == 30 ? TIER1_RULE_LEA_ADD : load && shape != 18 && shape != 29 ? TIER1_RULE_LOAD_ADDRESS : shape == 2 || shape == 4 || shape == 6 || shape == 11 || shape == 13 || shape == 19 || shape == 22 ? TIER1_RULE_COPY :
                                      sign ? TIER1_RULE_SIGN_EXTEND : TIER1_RULE_ZERO_EXTEND;
                tier1_select_test_expect(test, plan.patterns[converted].rule == rule, "range and physical-storage proofs choose the required extension");
                if (plan.patterns[converted].rule != rule)
                {
                    fprintf(stderr, "  known-bit shape=%u rule=%u expected=%u\n", shape, plan.patterns[converted].rule, rule);
                }
                if (shape == 20)
                {
                    tier1_select_test_expect(test, plan.covered[3] && plan.patterns[converted].width == 8 && plan.patterns[converted].values[0] == 2 && plan.patterns[converted].values[1] == 2,
                                             "the bounded masked difference computes its exact zero directly from both signed-64 operands");
                }
                if (shape >= 23 && shape <= 26)
                {
                    tier1_select_test_expect(test, plan.covered[3] && (load ? plan.covered[2] != 0 : plan.patterns[converted].values[0] == 2),
                                             "successive sign extensions read the original narrow value or its exact-width load");
                }
                if (shape == 27 || shape == 28 || shape == 30)
                {
                    tier1_select_test_expect(test, plan.covered[4] && plan.patterns[converted].values[0] == 2 && plan.patterns[converted].width == 8,
                                             "a proven nonoverflowing signed offset is computed once at 64 bits");
                }
                uint8_t registers[10];
                memset(registers, X86_REGISTER_RDI, sizeof(registers));
                registers[1] = dynamic ? X86_REGISTER_RSI : X86_REGISTER_R9;
                Tier1SelectCode code;
                const Tier1SelectError emitted = tier1_select_emit(&plan, registers, test->allowed, &output, &code, &failed);
                tier1_select_test_expect(test, dynamic ? emitted == TIER1_SELECT_ERROR_UNSUPPORTED && failed == 2 : emitted == TIER1_SELECT_OK,
                                         "known-bit regression emits, with a variable shift reserved for the CFG consumer");
                if (emitted == TIER1_SELECT_OK && tier1_select_test_load_code(test, code.records, code.count, code.count, true))
                {
                    for (uint32_t s = 0; s < BUSTER_ARRAY_LENGTH(samples) + 64; s += 1)
                    {
                        const uint64_t value = s < BUSTER_ARRAY_LENGTH(samples) ? samples[s] : tier1_select_test_random(&random);
                        uint64_t memory = value;
                        const uint32_t w = (uint32_t)value;
                        uint64_t expected = w;
                        switch (shape)
                        {
                        case 2:
                        case 11:
                            expected = w & 255;
                            break;
                        case 3:
                            expected = (uint64_t)(int64_t)(int32_t)(w & UINT32_C(0x80000000));
                            break;
                        case 4:
                            expected = w >> 1;
                            break;
                        case 6:
                            expected = (uint32_t)(w + 1);
                            break;
                        case 12:
                        case 16:
                            expected = (uint64_t)(int64_t)(int16_t)value;
                            break;
                        case 13:
                            expected = (uint32_t)(int32_t)(int8_t)value;
                            break;
                        case 14:
                        case 15:
                        case 18:
                        case 23:
                        case 24:
                            expected = (uint64_t)(int64_t)(int8_t)value;
                            break;
                        case 17:
                            expected = (uint64_t)(int64_t)(int32_t)value;
                            break;
                        case 19:
                            expected = 2 * (w & 65535);
                            break;
                        case 20:
                            expected = 0;
                            break;
                        case 21:
                            expected = (uint64_t)(int64_t)(int32_t)((w & 65535) * (w & 65535));
                            break;
                        case 22:
                            expected = (w & 255) * (w & 255);
                            break;
                        case 25:
                        case 26:
                            expected = (uint64_t)(int64_t)(int16_t)value;
                            break;
                        case 27:
                        case 28:
                            expected = (uint64_t)((int64_t)(w & 255) - 127);
                            break;
                        case 29:
                            expected = (uint64_t)(int64_t)(int32_t)(w - 127);
                            break;
                        case 30:
                            expected = (uint64_t)((int64_t)(w & UINT32_C(0x1ffffff)) - UINT32_C(0xffffff) + 1);
                            break;
                        default:
                            break;
                        }
                        const uint64_t actual = tier1_select_test_call(test, load ? (uint64_t)(uintptr_t)&memory : value, s & 31, 0);
                        tier1_select_test_expect(test, actual == expected, "known-bit code preserves signed boundaries and poisoned ABI upper bits");
                    }
                }
            }
            arena_pop_to(&output, 0);
        }
        arena_pop_to(&input, 0);
    }
    arena_release(&scratch);
    arena_release(&output);
    arena_release(&input);
}

// The arithmetic transfers whose bounds drive widening elision: a bounded negative value survives truncation and
// signed widening, and unsigned division/remainder leave a nonnegative I32 with physically zero upper bits.
static void tier1_select_test_known_arithmetic(Tier1SelectTest* test)
{
    Arena input = arena_reserve(1u << 20);
    Arena output = arena_reserve(1u << 20);
    Arena scratch = arena_reserve(1u << 20);
    const uint64_t samples[] = { 0, 1, 127, 128, 255, 32767, 32768, INT32_MAX, UINT32_C(0x80000000), UINT32_MAX, UINT64_C(0xa55a120080000000), UINT64_MAX };
    uint64_t random = UINT64_C(0x1219a117beef9001);
    const uint8_t operations[] = { IR_NEG, IR_UDIV, IR_UREM };
    for (uint32_t shape = 0; shape < BUSTER_ARRAY_LENGTH(operations); shape += 1)
    {
        const IrSizes sizes = { .instruction_count = 9, .block_count = 1, .constant_count = 2, .parameter_count = 1 };
        IrFunction function;
        const bool created = ir_create(&input, &sizes, &function) == IR_OK;
        tier1_select_test_expect(test, created, "create bounded negation and unsigned division regressions");
        if (created)
        {
            function.result_type = IR_I64;
            function.parameter_types[0] = IR_I32;
            function.constants[0].low = shape == 0 ? 127 : 65535;
            function.constants[1].low = shape == 1 ? 4 : 8;
            tier1_select_test_node(&function, 0, IR_PARAM, IR_I32, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
            tier1_select_test_node(&function, 1, IR_CONST, IR_I32, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
            tier1_select_test_node(&function, 2, shape == 2 ? IR_COPY : IR_AND, IR_I32, 0, shape == 2 ? BUSTER_IR_NONE : 1, BUSTER_IR_NONE);
            tier1_select_test_node(&function, 3, IR_CONST, IR_I32, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
            tier1_select_test_node(&function, 4, operations[shape], IR_I32, 2, shape == 0 ? BUSTER_IR_NONE : 3, BUSTER_IR_NONE);
            const uint32_t converted = shape == 0 ? 6 : 5;
            const uint32_t returned = shape == 0 ? 7 : 5;
            if (shape == 0)
            {
                tier1_select_test_node(&function, 5, IR_TRUNC, IR_I16, 4, BUSTER_IR_NONE, BUSTER_IR_NONE);
                tier1_select_test_node(&function, 6, IR_SEXT, IR_I32, 5, BUSTER_IR_NONE, BUSTER_IR_NONE);
                tier1_select_test_node(&function, 7, IR_ZEXT, IR_I64, 6, BUSTER_IR_NONE, BUSTER_IR_NONE);
            }
            else
            {
                tier1_select_test_node(&function, 5, IR_SEXT, IR_I64, 4, BUSTER_IR_NONE, BUSTER_IR_NONE);
            }
            tier1_select_test_node(&function, returned + 1, IR_RET, IR_VOID, returned, BUSTER_IR_NONE, BUSTER_IR_NONE);
            function.instruction_count = returned + 2;
            function.block_offsets[1] = function.instruction_count;
            Tier1SelectPlan plan;
            uint32_t failed = BUSTER_IR_NONE;
            const Tier1SelectError planned = tier1_select_plan(&function, 0, &output, &scratch, &plan, &failed);
            tier1_select_test_expect(test, planned == TIER1_SELECT_OK, "bounded arithmetic selects");
            if (planned == TIER1_SELECT_OK)
            {
                tier1_select_test_expect(test, plan.patterns[converted].rule == TIER1_RULE_COPY && plan.patterns[converted].values[0] == 4,
                                         "negation's signed bound and unsigned division/remainder bounds remove the redundant widening");
                tier1_select_test_expect(test, shape != 0 || plan.covered[5], "a bounded negative value bypasses its intermediate truncation");
                uint8_t registers[9];
                memset(registers, X86_REGISTER_RDI, sizeof(registers));
                registers[1] = X86_REGISTER_R9;
                registers[3] = X86_REGISTER_R9;
                Tier1SelectCode code;
                const Tier1SelectError emitted = tier1_select_emit(&plan, registers, test->allowed, &output, &code, &failed);
                tier1_select_test_expect(test, emitted == TIER1_SELECT_OK, "bounded arithmetic emits with coalesced registers");
                if (emitted == TIER1_SELECT_OK && tier1_select_test_load_code(test, code.records, code.count, code.count, true))
                {
                    for (uint32_t sample = 0; sample < BUSTER_ARRAY_LENGTH(samples) + 64; sample += 1)
                    {
                        const uint64_t value = sample < BUSTER_ARRAY_LENGTH(samples) ? samples[sample] : tier1_select_test_random(&random);
                        const uint32_t low = (uint32_t)value;
                        const uint64_t expected = shape == 0 ? (uint32_t)(0 - (low & 127)) : shape == 1 ? (low & 65535) / 4 : low % 8;
                        tier1_select_test_expect(test, tier1_select_test_call(test, value, 0, 0) == expected,
                                                 "bounded negative, quotient and remainder values preserve zero, signed boundaries and poisoned ABI upper bits");
                    }
                }
            }
            arena_pop_to(&output, 0);
        }
        arena_pop_to(&input, 0);
    }
    arena_release(&scratch);
    arena_release(&output);
    arena_release(&input);
}

static void tier1_select_test_known_tails(Tier1SelectTest* test)
{
    const long page = sysconf(_SC_PAGESIZE);
    uint8_t* memory = page > 0 ? mmap(0, (size_t)page * 4, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0) : MAP_FAILED;
    const bool guarded = memory != MAP_FAILED && mprotect(memory + page, (size_t)page, PROT_NONE) == 0 && mprotect(memory + 3 * page, (size_t)page, PROT_NONE) == 0;
    tier1_select_test_expect(test, guarded, "guard known-bit inputs and outputs at their logical tails");
    if (guarded)
    {
        uint8_t operations[65];
        uint8_t void_types[65] = { 0 };
        uint8_t storage[65] = { 0 };
        uint32_t operands[65] = { 0 };
        uint32_t parameter_requests[65] = { 0 };
        const uint8_t types[] = { IR_I1, IR_I8, IR_I16, IR_I32, IR_I64, IR_PTR, IR_F32 };
        const uint8_t widths[] = { 1, 8, 16, 32, 64, 64, 64 };
        memset(operations, IR_PARAM, sizeof(operations));
        for (uint32_t count = 0; count <= 65; count += 1)
        {
            uint8_t* type = memory + page - count;
            uint16_t* known = (uint16_t*)(memory + 3 * page - count * sizeof(uint16_t));
            for (uint32_t n = 0; n < count; n += 1)
            {
                type[n] = types[n % BUSTER_ARRAY_LENGTH(types)];
            }
            const IrFunction function = { .instruction_count = count, .op = operations, .type = type, .a = operands, .b = operands };
            tier1_select_known_bits(&function, 0, 0, 0, known);
            tier1_select_sign_requests(&function, known, storage, parameter_requests);
            IrFunction scan = function;
            scan.block_count = 2;
            tier1_select_test_expect(test, !tier1_select_induction_bounds(&scan, 0, operands, 0, known),
                                     "guarded type tails admit no induction certificate without a phi");
            scan.op = type;
            scan.type = void_types;
            tier1_select_sign_requests(&scan, known, storage, parameter_requests);
            tier1_select_test_expect(test, !tier1_select_induction_bounds(&scan, 0, operands, 0, known),
                                     "guarded opcode tails admit no induction certificate without an integer phi");
            for (uint32_t n = 0; n < count; n += 1)
            {
                const uint32_t width = widths[n % BUSTER_ARRAY_LENGTH(types)];
                tier1_select_test_expect(test, known[n] == (width | width << 8), "unknown incoming values keep their full semantic range, including every SIMD tail");
            }
            uint32_t* parents = (uint32_t*)(memory + 3 * page - count * sizeof(uint32_t));
            tier1_select_storage_components(&function, storage, parents);
            tier1_select_storage_components(&scan, storage, parents);
        }
        // Spill-width obligations must cross chains longer than the semantic proof budget, in either order. An
        // opaque member acquires storage alone, never SIGN; a disconnected component must remain four bytes.
        uint8_t word_types[65];
        uint32_t firsts[65];
        uint32_t counts[65];
        uint32_t extra[130];
        memset(word_types, IR_I32, sizeof(word_types));
        for (uint32_t count = 2; count <= 65; count += 1)
        {
            const uint32_t offsets[] = { 0, count - 1, count };
            const uint32_t entered[] = { 1, 2 };
            const uint32_t left[] = { 4, 3 };
            const IrDominance dominance = { .enter = (uint32_t*)entered, .leave = (uint32_t*)left };
            uint8_t* guarded_column = memory + page - count;
            uint32_t* parents = (uint32_t*)(memory + 3 * page - count * sizeof(uint32_t));
            memset(operations, IR_PARAM, sizeof(operations));
            operations[count - 2] = IR_BR;
            operations[count - 1] = IR_RET;
            memset(firsts, 0, sizeof(firsts));
            firsts[count - 2] = 1;
            memset(counts, 0, sizeof(counts));
            for (uint32_t column = 0; column < 2; column += 1)
            {
                memcpy(guarded_column, column == 0 ? word_types : operations, count);
                IrFunction function = { .instruction_count = count, .block_count = 2, .block_offsets = (uint32_t*)offsets,
                                        .op = column == 0 ? operations : guarded_column, .type = column == 0 ? guarded_column : word_types, .a = firsts };
                memset(storage, 0, sizeof(storage));
                tier1_select_scoped_ranges(&function, &dominance, counts, 0, storage, operands, parents);
                for (uint32_t n = 0; n < count; n += 1)
                {
                    tier1_select_test_expect(test, storage[n] == 0 && operands[n] == BUSTER_IR_NONE,
                                             "guarded scope scans read only logical opcode and type tails without inventing a guard");
                }
            }
        }
        for (uint32_t count = 0; count <= 65; count += 1)
        {
            uint8_t* op = memory + page - count;
            uint32_t* parents = (uint32_t*)(memory + 3 * page - count * sizeof(uint32_t));
            for (uint32_t shape = 0; shape < 3; shape += 1)
            {
                const uint32_t seed = shape == 1 && count != 0 ? count - 1 : 0;
                for (uint32_t n = 0; n < count; n += 1)
                {
                    const bool phi = shape == 0 ? n != 0 : shape == 1 ? n + 1 < count : n >= 2;
                    op[n] = phi ? IR_PHI : IR_LOAD;
                    firsts[n] = n * 2;
                    counts[n] = phi;
                    extra[n * 2] = 0;
                    extra[n * 2 + 1] = shape == 1 ? n + 1 : n - (shape == 2 ? 2 : 1);
                }
                const IrFunction function = { .instruction_count = count, .op = op, .type = word_types, .a = firsts, .b = counts, .extra = extra };
                for (uint32_t n = 0; n < count; n += 1)
                {
                    storage[n] = n == seed ? BUSTER_TIER1_STORAGE_SIGN : shape == 2 && n == 1 ? BUSTER_TIER1_STORAGE_ZERO : 0;
                }
                tier1_select_storage_components(&function, storage, parents);
                for (uint32_t n = 0; n < count; n += 1)
                {
                    const uint32_t facts = n == seed ? BUSTER_TIER1_STORAGE_SIGN : shape == 2 && n == 1 ? BUSTER_TIER1_STORAGE_ZERO : 0;
                    const bool wide = shape != 2 || (n & 1) == 0;
                    tier1_select_test_expect(test, storage[n] == (facts | (wide ? BUSTER_TIER1_STORAGE_WIDE : 0)),
                                             "phi storage closes long chains without inventing upper-bit facts or crossing components");
                }
            }
        }
    }
    if (memory != MAP_FAILED)
    {
        munmap(memory, (size_t)page * 4);
    }
    {
        const uint8_t op[] = { IR_CBR, IR_BR, IR_BR, IR_BR_INDIRECT, IR_RET };
        const uint32_t offsets[] = { 0, 1, 2, 3, 4, 5 };
        const uint32_t a[] = { 0, 3, 4, 0, 0 };
        const uint32_t b[] = { 1, 0, 0, BUSTER_IR_NONE, 0 };
        const uint32_t c[] = { 2, 0, 0, BUSTER_IR_NONE, 0 };
        const uint32_t labels[] = { 3, BUSTER_IR_NONE };
        uint32_t predecessors[5];
        const IrFunction function = { .instruction_count = 5, .block_count = 5, .label_count = 2, .op = (uint8_t*)op,
                                      .block_offsets = (uint32_t*)offsets, .a = (uint32_t*)a, .b = (uint32_t*)b, .c = (uint32_t*)c, .labels = (uint32_t*)labels };
        tier1_select_test_expect(test, tier1_select_range_predecessors(&function, predecessors) && predecessors[1] == 0 && predecessors[2] == 0 &&
                                 predecessors[3] == BUSTER_IR_NONE - 1 && predecessors[4] == 2,
                                 "indirect branches poison every possible label but preserve unrelated unique edges");
    }
    // An unresolved phi cycle must not certify itself from its initial constant alone.
    Arena input = arena_reserve(1u << 20);
    const IrSizes sizes = { .instruction_count = 4, .block_count = 2, .constant_count = 1, .extra_count = 4 };
    IrFunction loop;
    const bool created = ir_create(&input, &sizes, &loop) == IR_OK;
    tier1_select_test_expect(test, created, "create cyclic known-bit regression");
    if (created)
    {
        loop.block_offsets[1] = 2;
        loop.block_offsets[2] = 4;
        loop.constants[0].low = 7;
        loop.extra[0] = 0;
        loop.extra[1] = 0;
        loop.extra[2] = 1;
        loop.extra[3] = 2;
        tier1_select_test_node(&loop, 0, IR_CONST, IR_I32, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_select_test_node(&loop, 1, IR_BR, IR_VOID, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_select_test_node(&loop, 2, IR_PHI, IR_I32, 0, 2, BUSTER_IR_NONE);
        tier1_select_test_node(&loop, 3, IR_BR, IR_VOID, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
        const uint32_t blocks[] = { 0, 0, 1, 1 };
        uint16_t known[4];
        uint8_t canonical[4];
        uint32_t storage_workspace[4];
        tier1_select_known_bits(&loop, 0, blocks, 0, known);
        tier1_select_canonical(&loop, blocks, known, canonical, storage_workspace);
        tier1_select_test_expect(test, known[2] == (32 | 32 << 8) && canonical[2] == 0, "a backedge does not invent a range or register-storage proof");
    }
    arena_release(&input);
}

static void tier1_select_test_narrow_memory(Tier1SelectTest* test)
{
    Arena input = arena_reserve(1u << 20);
    Arena output = arena_reserve(1u << 20);
    Arena scratch = arena_reserve(1u << 20);
    const long page = sysconf(_SC_PAGESIZE);
    uint8_t* guarded = mmap(0, (uint64_t)page * 2, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    const bool mapped = guarded != MAP_FAILED && mprotect(guarded, (uint64_t)page, PROT_READ | PROT_WRITE) == 0;
    tier1_select_test_expect(test, mapped, "allocate guard page for exact narrow accesses");
    for (uint32_t bytes = 1; mapped && bytes <= 2; bytes += 1)
    {
        for (uint32_t variant = 0; variant < 4; variant += 1)
        {
            const bool sign = (variant & 1) != 0;
            const uint8_t type = bytes == 1 ? IR_I8 : IR_I16;
            const IrSizes sizes =
            {
                .instruction_count = 9,
                .block_count = 1,
                .address_count = 1,
                .parameter_count = 2,
            };
            IrFunction function;
            if (ir_create(&input, &sizes, &function) == IR_OK)
            {
                function.result_type = IR_I64;
                function.block_offsets[1] = 9;
                function.parameter_types[0] = IR_PTR;
                function.parameter_types[1] = IR_I64;
                function.addresses[0].scale = 1;
                function.addresses[0].offset = 1;
                tier1_select_test_node(&function, 0, IR_PARAM, IR_PTR, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
                tier1_select_test_node(&function, 1, IR_PARAM, IR_I64, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
                tier1_select_test_node(&function, 2, IR_ADDRESS, IR_PTR, 0, BUSTER_IR_NONE, 0);
                tier1_select_test_node(&function, 3, IR_TRUNC, type, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
                tier1_select_test_node(&function, 4, IR_STORE, IR_VOID, 2, 3, BUSTER_IR_NONE);
                tier1_select_test_node(&function, 5, IR_ADDRESS, IR_PTR, 0, BUSTER_IR_NONE, 0);
                tier1_select_test_node(&function, 6, IR_LOAD, type, 5, BUSTER_IR_NONE, BUSTER_IR_NONE);
                tier1_select_test_node(&function, 7, sign ? IR_SEXT : IR_ZEXT, IR_I64, 6, BUSTER_IR_NONE, BUSTER_IR_NONE);
                tier1_select_test_node(&function, 8, IR_RET, IR_VOID, 7, BUSTER_IR_NONE, BUSTER_IR_NONE);
                function.flags[4] = variant >= 2 ? BUSTER_IR_VOLATILE : 0;
                function.flags[6] = function.flags[4];
                const uint8_t registers[9] =
                {
                    X86_REGISTER_RDI,
                    X86_REGISTER_RSI,
                    X86_REGISTER_R8,
                    X86_REGISTER_RSI,
                    0,
                    X86_REGISTER_R8,
                    X86_REGISTER_RAX,
                    X86_REGISTER_RAX,
                    0,
                };
                Tier1SelectPlan plan;
                uint32_t failed;
                const Tier1SelectError planned = tier1_select_plan(&function, 0, &output, &scratch, &plan, &failed);
                tier1_select_test_expect(test, planned == TIER1_SELECT_OK, "narrow volatile and ordinary memory selects");
                if (planned == TIER1_SELECT_OK)
                {
                    const bool extending_load = sign && function.flags[6] == 0;
                    tier1_select_test_expect(test, plan.covered[3] && plan.patterns[4].values[2] == 1,
                                             "an exact-width store reads the original value without materializing its truncation");
                    tier1_select_test_expect(test, plan.patterns[4].width == bytes && plan.patterns[extending_load ? 7 : 6].width == bytes && plan.covered[2] && plan.covered[5] &&
                                                     !plan.covered[4] && (plan.covered[6] != 0) == extending_load && !plan.covered[7],
                                             "folded address and signed extension retain the exact memory width and access");
                    Tier1SelectCode code;
                    const Tier1SelectError emitted = tier1_select_emit(&plan, registers, test->allowed, &output, &code, &failed);
                    tier1_select_test_expect(test, emitted == TIER1_SELECT_OK, "narrow memory emits baseline forms");
                    if (emitted == TIER1_SELECT_OK && tier1_select_test_load_code(test, code.records, code.count, code.count, true))
                    {
                        for (uint32_t sample = 0; sample < 32; sample += 1)
                        {
                            const uint64_t value = sample == 0 ? UINT64_MAX : sample == 1 ? UINT64_C(1) << (bytes * 8 - 1) : sample * UINT64_C(0x81db07e35);
                            uint8_t expected[16];
                            uint8_t actual[16];
                            memset(expected, 0x5a, sizeof(expected));
                            memcpy(actual, expected, sizeof(actual));
                            const uint64_t wanted = tier1_select_test_interpret(&function, (uintptr_t)(expected + 5), value, 0);
                            const uint64_t result = tier1_select_test_call(test, (uintptr_t)(actual + 5), value, 0);
                            tier1_select_test_expect(test, wanted == result && memcmp(expected, actual, sizeof(actual)) == 0, "narrow store changes only the declared bytes and signed load result agrees");
                            memset(guarded + page - 16, 0x5a, 16);
                            const uint64_t boundary = tier1_select_test_call(test, (uintptr_t)(guarded + page - bytes - 1), value, 0);
                            tier1_select_test_expect(test, boundary == wanted && guarded[page - bytes - 1] == 0x5a, "narrow load/store at guard boundary accesses no wider bytes");
                        }
                    }
                }
                arena_pop_to(&output, 0);
            }
            else
            {
                tier1_select_test_expect(test, false, "create narrow memory fixture");
            }
            arena_pop_to(&input, 0);
        }
    }
    if (guarded != MAP_FAILED)
    {
        munmap(guarded, (uint64_t)page * 2);
    }
    arena_release(&scratch);
    arena_release(&output);
    arena_release(&input);
}

static void tier1_select_test_narrow_values(Tier1SelectTest* test)
{
    Arena input = arena_reserve(1u << 20);
    Arena output = arena_reserve(1u << 20);
    Arena scratch = arena_reserve(1u << 20);
    for (uint32_t bytes = 1; bytes <= 2; bytes += 1)
    {
        for (uint32_t variant = 0; variant < 4; variant += 1)
        {
            const uint8_t type = bytes == 1 ? IR_I8 : IR_I16;
            const IrSizes sizes =
            {
                .instruction_count = 8,
                .block_count = 1,
                .constant_count = 2,
                .parameter_count = 1,
            };
            IrFunction function;
            if (ir_create(&input, &sizes, &function) == IR_OK)
            {
                function.result_type = IR_I64;
                function.block_offsets[1] = 8;
                function.parameter_types[0] = IR_I64;
                function.constants[0].low = (UINT64_C(1) << (bytes * 8)) - 1;
                function.constants[1].low = variant & 1;
                tier1_select_test_node(&function, 0, IR_PARAM, IR_I64, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
                tier1_select_test_node(&function, 1, IR_TRUNC, type, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
                tier1_select_test_node(&function, 2, IR_CONST, type, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
                tier1_select_test_node(&function, 3, IR_CONST, IR_I1, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
                tier1_select_test_node(&function, 4, IR_SELECT, type, 3, 1, 2);
                tier1_select_test_node(&function, 5, variant >= 2 ? IR_BITCAST : IR_COPY, type, 4, BUSTER_IR_NONE, BUSTER_IR_NONE);
                tier1_select_test_node(&function, 6, IR_ZEXT, IR_I64, 5, BUSTER_IR_NONE, BUSTER_IR_NONE);
                tier1_select_test_node(&function, 7, IR_RET, IR_VOID, 6, BUSTER_IR_NONE, BUSTER_IR_NONE);
                const uint8_t registers[8] =
                {
                    X86_REGISTER_RDI,
                    X86_REGISTER_RSI,
                    X86_REGISTER_RDX,
                    X86_REGISTER_RCX,
                    variant >= 2 ? X86_REGISTER_RSI : X86_REGISTER_RDX,
                    X86_REGISTER_R8,
                    X86_REGISTER_RAX,
                    0,
                };
                tier1_select_test_plan_execute(test, &function, registers, &output, &scratch);
            }
            else
            {
                tier1_select_test_expect(test, false, "create canonical narrow value fixture");
            }
            arena_pop_to(&input, 0);
        }
    }
    arena_release(&scratch);
    arena_release(&output);
    arena_release(&input);
}

static void tier1_select_test_narrow_refusals(Tier1SelectTest* test)
{
    Arena input = arena_reserve(1u << 20);
    Arena output = arena_reserve(1u << 20);
    Arena scratch = arena_reserve(1u << 20);
    for (uint32_t bytes = 1; bytes <= 2; bytes += 1)
    {
        for (uint32_t variant = 0; variant < 12; variant += 1)
        {
            const uint8_t type = bytes == 1 ? IR_I8 : IR_I16;
            const bool parameter = variant == 4 || variant == 9 || variant == 10;
            const IrSizes sizes =
            {
                .instruction_count = 4,
                .block_count = 1,
                .extra_count = variant == 6,
                .constant_count = 2,
                .call_count = variant == 6,
                .call_type_count = variant == 6,
                .parameter_count = parameter,
            };
            IrFunction function;
            if (ir_create(&input, &sizes, &function) == IR_OK)
            {
                function.block_offsets[1] = 4;
                function.constants[0].low = 1;
                function.constants[1].low = 1;
                tier1_select_test_node(&function, 0, IR_CONST, type, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
                tier1_select_test_node(&function, 1, IR_CONST, type, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
                tier1_select_test_node(&function, 2, IR_COPY, type, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
                tier1_select_test_node(&function, 3, IR_RET, IR_VOID, BUSTER_IR_NONE, BUSTER_IR_NONE, BUSTER_IR_NONE);
                switch (variant)
                {
                case 0:
                    tier1_select_test_node(&function, 2, IR_ADD, type, 0, 1, BUSTER_IR_NONE);
                    break;
                case 1:
                    tier1_select_test_node(&function, 2, IR_NOT, type, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
                    break;
                case 2:
                    tier1_select_test_node(&function, 2, IR_SHL, type, 0, 1, BUSTER_IR_NONE);
                    break;
                case 3:
                    tier1_select_test_node(&function, 2, IR_ICMP, IR_I1, 0, 1, IR_EQ);
                    break;
                case 4:
                    function.parameter_types[0] = type;
                    tier1_select_test_node(&function, 0, IR_PARAM, type, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
                    break;
                case 5:
                    function.result_type = type;
                    function.a[3] = 2;
                    break;
                case 6:
                    function.symbol_count = 2;
                    function.extra[0] = 0;
                    function.call_types[0] = type;
                    function.calls[0] = (IrCall)
                    {
                        .argument_count = 1,
                        .parameter_count = 1,
                    };
                    tier1_select_test_node(&function, 2, IR_CALL, IR_VOID, 1, 0, BUSTER_IR_NONE);
                    break;
                case 7:
                    function.type[0] = IR_I1;
                    tier1_select_test_node(&function, 2, IR_SEXT, IR_I32, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
                    break;
                case 8:
                    tier1_select_test_node(&function, 2, IR_TRUNC, IR_I1, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
                    break;
                case 9:
                case 10:
                    function.parameter_types[0] = IR_PTR;
                    tier1_select_test_node(&function, 0, IR_PARAM, IR_PTR, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
                    function.type[1] = IR_I1;
                    tier1_select_test_node(&function, 2, variant == 9 ? IR_LOAD : IR_STORE, variant == 9 ? IR_I1 : IR_VOID, 0, variant == 9 ? BUSTER_IR_NONE : 1, BUSTER_IR_NONE);
                    break;
                case 11:
                    tier1_select_test_node(&function, 2, IR_BITCAST, IR_I32, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
                    break;
                }
                Tier1SelectPlan plan;
                memset(&plan, 0xa5, sizeof(plan));
                const Tier1SelectPlan before = plan;
                const uint64_t mark = output.length;
                uint32_t failed;
                const Tier1SelectError error = tier1_select_plan(&function, 0, &output, &scratch, &plan, &failed);
                // A narrow parameter is taken, which the CFG consumer zero-extends at the entry (tier1_call_test.c runs it),
                // and so is a narrow return, its canonical storage.
                const Tier1SelectError expected = variant == 11 ? TIER1_SELECT_ERROR_INVALID : variant == 4 || variant == 5 ? TIER1_SELECT_OK : TIER1_SELECT_ERROR_UNSUPPORTED;
                tier1_select_test_expect(test, error == expected, "narrow storage admits parameters and returns but not unsupported arithmetic, ABI, I1 memory or invalid widening bitcast");
                tier1_select_test_expect(test, error == TIER1_SELECT_OK || (output.length == mark && scratch.length == 0 && memcmp(&plan, &before, sizeof(plan)) == 0), "narrow refusal preserves result and arenas");
                arena_pop_to(&output, mark);
            }
            else
            {
                tier1_select_test_expect(test, false, "create narrow refusal fixture");
            }
            arena_pop_to(&input, 0);
        }
    }
    arena_release(&scratch);
    arena_release(&output);
    arena_release(&input);
}

static void tier1_select_test_unreachable(Tier1SelectTest* test)
{
    Arena input = arena_reserve(1u << 20);
    Arena output = arena_reserve(1u << 20);
    Arena scratch = arena_reserve(1u << 20);
    IrFunction function;
    const IrSizes sizes =
    {
        .instruction_count = 1,
        .block_count = 1,
    };
    if (ir_create(&input, &sizes, &function) == IR_OK)
    {
        function.block_offsets[1] = 1;
        tier1_select_test_node(&function, 0, IR_UNREACHABLE, IR_VOID, BUSTER_IR_NONE, BUSTER_IR_NONE, BUSTER_IR_NONE);
        Tier1SelectPlan plan;
        uint32_t failed;
        const Tier1SelectError planned = tier1_select_plan(&function, 0, &output, &scratch, &plan, &failed);
        tier1_select_test_expect(test, planned == TIER1_SELECT_OK && scratch.length == 0, "unreachable terminal selects and restores scratch");
        if (planned == TIER1_SELECT_OK)
        {
            tier1_select_test_expect(test, plan.patterns[0].rule == TIER1_RULE_UNREACHABLE && plan.patterns[0].width == 0 && plan.effective_use_count == 0 && !plan.covered[0], "unreachable has no value, operands or effective uses");
            const uint8_t registers[1] = {UINT8_MAX};
            Tier1SelectCode code;
            const Tier1SelectError emitted = tier1_select_emit(&plan, registers, test->allowed, &output, &code, &failed);
            tier1_select_test_expect(test, emitted == TIER1_SELECT_OK && code.count == 1 && code.records[0].form == X86_FORM_UD2 && code.branch_count == 0, "legacy terminal expands to one baseline UD2 without a register");
            if (emitted == TIER1_SELECT_OK)
            {
                uint8_t bytes[BUSTER_X86_ENCODER_CAPACITY(1)];
                const int64_t encoded = x86_encode(code.records, code.count, bytes, sizeof(bytes), 0, 0);
                tier1_select_test_expect(test, encoded == 2 && bytes[0] == 0x0f && bytes[1] == 0x0b, "unreachable encodes exact UD2 bytes without executing the trap");
                tier1_select_test_load_code(test, code.records, code.count, code.count, true);
            }
            const uint8_t allowed = test->allowed[X86_FORM_UD2];
            test->allowed[X86_FORM_UD2] = 0;
            memset(&code, 0xa5, sizeof(code));
            const Tier1SelectCode before = code;
            const uint64_t mark = output.length;
            const Tier1SelectError denied = tier1_select_emit(&plan, registers, test->allowed, &output, &code, &failed);
            tier1_select_test_expect(test, denied == TIER1_SELECT_ERROR_TARGET && failed == 0 && output.length == mark && memcmp(&code, &before, sizeof(code)) == 0, "target-denied UD2 preserves result and output arena");
            test->allowed[X86_FORM_UD2] = allowed;
        }
        arena_pop_to(&output, 0);
    }
    else
    {
        tier1_select_test_expect(test, false, "create unreachable fixture");
    }
    arena_release(&scratch);
    arena_release(&output);
    arena_release(&input);
}

// The plan of `function` in `plans[0]`, which planning again without verification must give again. Returns how many
// planned: 1, or 0.
static uint32_t tier1_select_test_walk_plans(Tier1SelectTest* test, const IrFunction* function, const IrDominance* dominance, Arena* output, Arena* scratch, Tier1SelectPlan* plans, const char* label)
{
    uint32_t failed = 0;
    const Tier1SelectError error = tier1_select_plan(function, dominance, output, scratch, &plans[0], &failed);
    tier1_select_test_expect(test, error == TIER1_SELECT_OK && scratch->length == 0, label);
    const uint32_t planned = error == TIER1_SELECT_OK ? 1 : 0;
    if (planned == 1)
    {
        tier1_select_test_digest(test, &plans[0]);
        tier1_select_test_expect(test, tier1_select_test_plan_again(function, dominance, &plans[0], false, output, scratch), "a walked function's plan without verification is the same");
    }
    return planned;
}

// The plan's code by the uniform emitter with `registers`, its branches sized, encoded and protected for
// tier1_select_test_call.
static bool tier1_select_test_walk_load(Tier1SelectTest* test, const Tier1SelectPlan* plan, const uint8_t* registers, Arena* output)
{
    Tier1SelectCode code = { 0 };
    uint32_t failed = 0;
    const Tier1SelectError emitted = tier1_select_emit(plan, registers, test->allowed, output, &code, &failed);
    tier1_select_test_expect(test, emitted == TIER1_SELECT_OK, "walked plan emits");
    bool ready = emitted == TIER1_SELECT_OK;
    if (ready && code.branch_count != 0)
    {
        uint32_t offsets[256];
        ready = code.count <= BUSTER_ARRAY_LENGTH(offsets) && size_branches(code.records, code.count, code.branches, code.targets, code.branch_count, offsets).error == BRANCH_SIZING_OK;
        tier1_select_test_expect(test, ready, "walked plan's branches sized");
    }
    return ready && tier1_select_test_load_code(test, code.records, code.count, code.count, true);
}

// A truth value's chain: icmp `predicate` of a and b (with `immediate`, of a and a constant) at `width`, `links` links,
// the j-th `eq` where bit j of `negations` is set, then the root, by `shape`: a zero extension to I32 that is returned
// (0), a branch to blocks returning 11 and 22 (1), or (2 to 5, #2676) the constants 11 and 22, which put two nodes
// between the chain and its root, and a select of them that is returned, of the comparison's width (2 and 4) or the
// other (3 and 5), in a register of its own (2 and 3), the 11's (4: the cmov inverted) or a's (5). The root's pattern
// must be the comparison's (negated for an odd number of `eq` links) on a and b, the chain covered, and its code must
// give the chain's truth.
static void tier1_select_test_truth_walk(Tier1SelectTest* test, uint32_t width, bool immediate, uint32_t links, uint32_t negations, uint32_t predicate, uint32_t shape, Arena* input,
                                         Arena* output, Arena* scratch, uint64_t* random)
{
    const uint8_t type = width == 4 ? IR_I32 : IR_I64;
    const bool branch = shape == 1;
    const bool select = shape >= 2;
    const uint8_t select_type = (shape & 1) != 0 ? (width == 4 ? IR_I64 : IR_I32) : type;
    const uint32_t chain = 3 + 3 * links;
    const uint32_t root = select ? chain + 2 : chain;
    const uint32_t count = branch ? root + 5 : root + 2;
    const IrSizes sizes =
    {
        .instruction_count = count,
        .block_count = branch ? 3 : 1,
        .constant_count = links + 3,
        .parameter_count = 2,
    };
    IrFunction function;
    const bool created = ir_create(input, &sizes, &function) == IR_OK;
    tier1_select_test_expect(test, created, "create truth fixture");
    Tier1SelectPlan plans[2];
    if (created)
    {
        function.result_type = select ? select_type : IR_I32;
        function.parameter_types[0] = type;
        function.parameter_types[1] = type;
        const int64_t constant = (int64_t)(int32_t)tier1_select_test_random(random);
        function.constants[links].low = width == 4 ? (uint32_t)constant : (uint64_t)constant;
        function.constants[links + 1].low = 11;
        function.constants[links + 2].low = 22;
        tier1_select_test_node(&function, 0, IR_PARAM, type, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_select_test_node(&function, 1, immediate ? IR_CONST : IR_PARAM, type, immediate ? links : 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_select_test_node(&function, 2, IR_ICMP, IR_I1, 0, 1, predicate);
        for (uint32_t link = 0; link < links; link += 1)
        {
            const uint32_t first = 3 + 3 * link;
            tier1_select_test_node(&function, first, IR_ZEXT, IR_I32, first - 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
            tier1_select_test_node(&function, first + 1, IR_CONST, IR_I32, link, BUSTER_IR_NONE, BUSTER_IR_NONE);
            tier1_select_test_node(&function, first + 2, IR_ICMP, IR_I1, first, first + 1, (negations >> link) & 1 ? IR_EQ : IR_NE);
        }
        if (branch)
        {
            function.block_offsets[1] = root + 1;
            function.block_offsets[2] = root + 3;
            function.block_offsets[3] = count;
            tier1_select_test_node(&function, root, IR_CBR, IR_VOID, root - 1, 1, 2);
            tier1_select_test_node(&function, root + 1, IR_CONST, IR_I32, links + 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
            tier1_select_test_node(&function, root + 2, IR_RET, IR_VOID, root + 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
            tier1_select_test_node(&function, root + 3, IR_CONST, IR_I32, links + 2, BUSTER_IR_NONE, BUSTER_IR_NONE);
            tier1_select_test_node(&function, root + 4, IR_RET, IR_VOID, root + 3, BUSTER_IR_NONE, BUSTER_IR_NONE);
        }
        else if (select)
        {
            function.block_offsets[1] = count;
            tier1_select_test_node(&function, chain, IR_CONST, select_type, links + 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
            tier1_select_test_node(&function, chain + 1, IR_CONST, select_type, links + 2, BUSTER_IR_NONE, BUSTER_IR_NONE);
            tier1_select_test_node(&function, root, IR_SELECT, select_type, chain - 1, chain, chain + 1);
            tier1_select_test_node(&function, root + 1, IR_RET, IR_VOID, root, BUSTER_IR_NONE, BUSTER_IR_NONE);
        }
        else
        {
            function.block_offsets[1] = count;
            tier1_select_test_node(&function, root, IR_ZEXT, IR_I32, root - 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
            tier1_select_test_node(&function, root + 1, IR_RET, IR_VOID, root, BUSTER_IR_NONE, BUSTER_IR_NONE);
        }
    }
    if (created && tier1_select_test_walk_plans(test, &function, 0, output, scratch, plans, "truth fixture selects") == 1)
    {
        const bool odd = (__builtin_popcount(negations) & 1) != 0;
        const uint8_t condition = odd ? tier1_select_negations[predicate] : (uint8_t)predicate;
        const Tier1SelectPattern* pattern = &plans[0].patterns[root];
        const uint8_t rule = select ? TIER1_RULE_SELECT_COMPARE : branch ? TIER1_RULE_BRANCH_COMPARE : immediate ? TIER1_RULE_COMPARE_IMMEDIATE : TIER1_RULE_COMPARE;
        bool covered = plans[0].covered[1] == immediate;
        for (uint32_t node = 2; node < chain; node += 1)
        {
            covered &= plans[0].covered[node] != 0;
        }
        // A select's values are its own uses past the comparison's, and its width its own, the comparison's apart.
        const uint32_t first = plans[0].effective_use_offsets[root];
        const uint32_t uses = plans[0].effective_use_offsets[root + 1] - first;
        const uint32_t own = select ? 2u : 0u;
        const bool widths = select ? pattern->width == tier1_select_width(select_type) && pattern->source_width == width : pattern->width == width;
        const bool values = !select || (pattern->values[2] == chain && pattern->values[3] == chain + 1 && plans[0].covered[chain] == 0 && plans[0].covered[chain + 1] == 0);
        tier1_select_test_expect(test, pattern->rule == rule && pattern->condition == condition && widths && values && covered && uses == (immediate ? 1u : 2u) + own &&
                                           plans[0].effective_use_values[first] == 0,
                                 "a truth value's chain is its comparison's, negated for an odd number of eq links");
        uint8_t registers[32];
        memset(registers, X86_REGISTER_RAX, sizeof(registers));
        registers[0] = X86_REGISTER_RDI;
        registers[1] = immediate ? X86_REGISTER_RCX : X86_REGISTER_RSI;
        if (select)
        {
            static const uint8_t destinations[4] = { X86_REGISTER_RAX, X86_REGISTER_RAX, X86_REGISTER_RDX, X86_REGISTER_RDI };
            registers[chain] = X86_REGISTER_RDX;
            registers[chain + 1] = X86_REGISTER_R8;
            registers[root] = destinations[shape - 2];
        }
        const uint64_t mark = output->length;
        if (tier1_select_test_walk_load(test, &plans[0], registers, output))
        {
            for (uint32_t sample = 0; sample < 32; sample += 1)
            {
                const uint64_t right = immediate ? function.constants[links].low : tier1_select_test_random(random);
                const uint64_t step = sample % 4 == 0 ? 0 : sample % 4 == 1 ? 1 : sample % 4 == 2 ? UINT64_MAX : tier1_select_test_random(random) - right;
                const uint64_t a = right + step;
                const bool truth = tier1_select_test_compare(predicate, width, a, right) != odd;
                const uint64_t expected = branch ? (truth ? 11 : 22) : tier1_select_test_interpret(&function, a, right, 0);
                const bool chosen = select ? expected == (truth ? 11u : 22u) : branch || expected == truth;
                tier1_select_test_expect(test, tier1_select_test_call(test, a, right, 0) == expected && chosen, "a walked truth value's comparison executes as the chain");
            }
        }
        arena_pop_to(output, mark);
    }
    arena_pop_to(output, 0);
    arena_pop_to(input, 0);
}

// An address's walk: p and i, 64-bit integers as the typed stream's are, then `inttoptr p`, address A (p + 16, or
// p + i * 2 + 4), the conversions, address B (A + i * 4 + 8, or A + 3 * 8 + 8), the conversions, with `added` a 64-bit
// addition of 40, then the shape's access: a load (0) returned, a store (1) of a copy of i, or the pointer itself (2)
// returned. Variant 0 gives B the index, 1 gives it A, 2 both, which the walk takes once, leaving A's lea, and 3
// neither, A's offset 2^31 - 16 and B's 40 past a 32-bit displacement together, so that p starts 2^31 - 16 before the
// memory. The access's pattern must read p (or A) and i at the walked displacement, and its code access the original
// address.
static void tier1_select_test_address_walk(Tier1SelectTest* test, uint32_t variant, bool added, uint32_t shape, uint32_t width, Arena* input, Arena* output, Arena* scratch,
                                           uint64_t* random)
{
    const uint8_t type = width == 4 ? IR_I32 : IR_I64;
    const uint32_t access = added ? 14 : 12;
    const uint32_t count = shape == 1 ? access + 3 : access + 2;
    const bool index_a = variant == 1 || variant == 2;
    const bool index_b = variant == 0 || variant == 2;
    const IrSizes sizes =
    {
        .instruction_count = count,
        .block_count = 1,
        .constant_count = 3,
        .address_count = 2,
        .parameter_count = 2,
    };
    IrFunction function;
    const bool created = ir_create(input, &sizes, &function) == IR_OK;
    tier1_select_test_expect(test, created, "create address fixture");
    Tier1SelectPlan plans[2];
    if (created)
    {
        function.result_type = shape == 0 ? type : IR_I64;
        function.block_offsets[1] = count;
        function.parameter_types[0] = IR_I64;
        function.parameter_types[1] = IR_I64;
        function.constants[0].low = variant == 3 ? UINT64_C(0x7ffffff0) : 16;
        function.constants[1].low = 3;
        function.constants[2].low = 40;
        function.addresses[0] = (IrAddress){ .offset = index_a ? 4 : 0, .scale = index_a ? 2 : 1 };
        function.addresses[1] = (IrAddress){ .offset = variant == 3 ? 16 : 8, .scale = index_b ? 4 : 8 };
        tier1_select_test_node(&function, 0, IR_PARAM, IR_I64, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_select_test_node(&function, 1, IR_PARAM, IR_I64, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_select_test_node(&function, 2, IR_INTTOPTR, IR_PTR, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_select_test_node(&function, 3, IR_CONST, IR_I64, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_select_test_node(&function, 4, IR_ADDRESS, IR_PTR, 2, index_a ? 1 : 3, 0);
        tier1_select_test_node(&function, 5, IR_PTRTOINT, IR_I64, 4, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_select_test_node(&function, 6, IR_INTTOPTR, IR_PTR, 5, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_select_test_node(&function, 7, IR_CONST, IR_I64, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_select_test_node(&function, 8, IR_ADDRESS, IR_PTR, 6, index_b ? 1 : 7, 1);
        tier1_select_test_node(&function, 9, IR_PTRTOINT, IR_I64, 8, BUSTER_IR_NONE, BUSTER_IR_NONE);
        if (added)
        {
            tier1_select_test_node(&function, 10, IR_CONST, IR_I64, 2, BUSTER_IR_NONE, BUSTER_IR_NONE);
            tier1_select_test_node(&function, 11, IR_ADD, IR_I64, 9, 10, BUSTER_IR_NONE);
        }
        tier1_select_test_node(&function, access - 2, IR_COPY, IR_I64, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_select_test_node(&function, access - 1, IR_INTTOPTR, IR_PTR, added ? 11 : 9, BUSTER_IR_NONE, BUSTER_IR_NONE);
        if (shape == 0)
        {
            tier1_select_test_node(&function, access, IR_LOAD, type, access - 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
            tier1_select_test_node(&function, access + 1, IR_RET, IR_VOID, access, BUSTER_IR_NONE, BUSTER_IR_NONE);
        }
        else if (shape == 1)
        {
            tier1_select_test_node(&function, access, IR_STORE, IR_VOID, access - 1, access - 2, BUSTER_IR_NONE);
            tier1_select_test_node(&function, access + 1, IR_COPY, IR_I64, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
            tier1_select_test_node(&function, access + 2, IR_RET, IR_VOID, access + 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
        }
        else
        {
            tier1_select_test_node(&function, access, IR_PTRTOINT, IR_I64, access - 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
            tier1_select_test_node(&function, access + 1, IR_RET, IR_VOID, access, BUSTER_IR_NONE, BUSTER_IR_NONE);
        }
    }
    if (created && tier1_select_test_walk_plans(test, &function, 0, output, scratch, plans, "address fixture selects") == 1)
    {
        const Tier1SelectPattern* pattern = &plans[0].patterns[access];
        // Where both addresses have an index, or their offsets together pass 32 bits, the walk stops at A.
        const bool whole = variant == 0 || variant == 1;
        const int64_t a_offset = index_a ? 4 : 16;
        const int64_t b_offset = (variant == 3 ? 16 : 8) + (index_b ? 0 : 3 * 8) + (added ? 40 : 0);
        const uint8_t rule = shape == 0 ? TIER1_RULE_LOAD_ADDRESS : shape == 1 ? TIER1_RULE_STORE_ADDRESS : TIER1_RULE_ADDRESS;
        const uint32_t index = index_a || index_b ? 1 : BUSTER_IR_NONE;
        const uint8_t scale = index_b ? 2 : 1;
        tier1_select_test_expect(test, pattern->rule == rule && pattern->values[0] == (whole ? 0u : 4u) && pattern->values[1] == index && (index == BUSTER_IR_NONE || pattern->scale == scale) &&
                                           pattern->displacement == (whole ? a_offset + b_offset : b_offset) && plans[0].covered[2] && plans[0].covered[4] == whole && plans[0].covered[5] &&
                                           plans[0].covered[6] && plans[0].covered[8] && plans[0].covered[9] && plans[0].covered[access - 1],
                                 "an address's walk takes the conversions, both addresses while one index is left, the constants and an addition");
        uint8_t registers[32];
        memset(registers, X86_REGISTER_RAX, sizeof(registers));
        registers[0] = X86_REGISTER_RDI;
        registers[1] = X86_REGISTER_RSI;
        registers[4] = X86_REGISTER_R8;
        registers[access - 2] = X86_REGISTER_R9;
        const uint64_t mark = output->length;
        if (tier1_select_test_walk_load(test, &plans[0], registers, output))
        {
            for (uint64_t i = 0; i < 4; i += 1)
            {
                uint64_t memory[64];
                uint64_t expected_memory[64];
                for (uint32_t word = 0; word < BUSTER_ARRAY_LENGTH(memory); word += 1)
                {
                    memory[word] = tier1_select_test_random(random);
                }
                memcpy(expected_memory, memory, sizeof(memory));
                const uint64_t before = variant == 3 ? UINT64_C(0x7ffffff0) : 0;
                const uint64_t p = (uintptr_t)memory - before;
                const uint64_t expected_p = (uintptr_t)expected_memory - before;
                const uint64_t expected = tier1_select_test_interpret(&function, expected_p, i, 0);
                const uint64_t actual = tier1_select_test_call(test, p, i, 0);
                // A store returns p, and a pointer its address: each relative to its own memory.
                const bool same = shape == 0 ? actual == expected : actual - p == expected - expected_p;
                tier1_select_test_expect(test, same && (shape != 1 || memcmp(memory, expected_memory, sizeof(memory)) == 0), "a walked memory operand accesses the original address");
            }
        }
        arena_pop_to(output, mark);
    }
    arena_pop_to(output, 0);
    arena_pop_to(input, 0);
}

// A frame object's address in its users' memory operands: object 0 (8 bytes) and object 1 (200 bytes), each reached
// directly (variant 0), through a 64-bit addition of 16 (1) or -8 after the typed stream's conversions (2), or of
// 0x7fffffff (3, which folds) or 0x80000000 (4, past 32 bits, whose address keeps its lea). Variant 5 uses the address
// twice: memory operands fold it independently, while address-valued consumers retain the shared lea (#1217).
// Variant 6 takes a slot aligned past a page (#1450), which the frame realigns.
// Variant 7 repeats variant 1 with the object in the entry block past the walk's block, as the producer's preheader
// does. The
// shape's access is a load returned (0), a store of the second parameter (1), or the pointer itself returned (2). A
// folded access's pattern reads no base value: its stack_object is the object at the walked displacement, and the
// object is covered. The legacy emitter takes no frame layout, so these fixtures stop at the plan; tier1_emit_test.c
// runs the native ones.
static void tier1_select_test_stack_walk(Tier1SelectTest* test, uint32_t shape, uint32_t variant, uint32_t width, Arena* input, Arena* output, Arena* scratch)
{
    const uint8_t type = width == 4 ? IR_I32 : IR_I64;
    const uint32_t object = variant == 6 ? 2 : variant % 2;
    const uint32_t chain = variant == 0 ? 2 : variant == 1 || variant == 3 || variant == 4 ? 6 : variant == 2 ? 8 : variant == 7 ? 7 : 3;
    const uint32_t root = variant == 5 || variant == 6 ? 3 : chain + 1;
    const uint32_t count = variant == 5 ? 7 : variant == 6 ? 5 : chain + 3;
    const bool constants = variant == 1 || variant == 2 || variant == 3 || variant == 4 || variant == 7;
    // Variant 7 keeps the object in the entry block past the walk's block, as the producer's preheader does: the entry
    // dominates the use, with hand-rolled intervals for the two blocks.
    uint32_t dominance_enter[2] = {0, 1};
    uint32_t dominance_leave[2] = {2, 2};
    const IrDominance preheader = { .enter = dominance_enter, .leave = dominance_leave, .block_count = 2 };
    const IrDominance* dominance = variant == 7 ? &preheader : 0;
    const IrSizes sizes =
    {
        .instruction_count = count,
        .block_count = variant == 7 ? 2 : 1,
        .constant_count = constants ? 1 : 0,
        .slot_count = 3,
        .parameter_count = 2,
    };
    IrFunction function;
    const bool created = ir_create(input, &sizes, &function) == IR_OK;
    tier1_select_test_expect(test, created, "create stack fixture");
    Tier1SelectPlan plans[2];
    if (created)
    {
        function.result_type = shape == 0 ? type : IR_I64;
        function.block_offsets[1] = variant == 7 ? 4 : count;
        if (variant == 7)
        {
            function.block_offsets[2] = count;
        }
        function.parameter_types[0] = IR_I64;
        function.parameter_types[1] = IR_I64;
        function.slots[0] = (IrSlot){ .size = 8, .alignment = 8, .type = IR_I64, .flags = BUSTER_IR_SLOT_ADDRESS_TAKEN };
        function.slots[1] = (IrSlot){ .size = 200, .alignment = 8, .type = IR_I64, .flags = BUSTER_IR_SLOT_ADDRESS_TAKEN };
        function.slots[2] = (IrSlot){ .size = 8, .alignment = 8192, .type = IR_I64, .flags = BUSTER_IR_SLOT_ADDRESS_TAKEN };
        if (constants)
        {
            function.constants[0].low = variant == 1 || variant == 7 ? 16 : variant == 2 ? UINT64_C(0xfffffffffffffff8) : variant == 3 ? UINT64_C(0x7fffffff) : UINT64_C(0x80000000);
        }
        tier1_select_test_node(&function, 0, IR_PARAM, IR_I64, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_select_test_node(&function, 1, IR_PARAM, IR_I64, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_select_test_node(&function, 2, IR_STACK_ADDR, IR_PTR, object, BUSTER_IR_NONE, BUSTER_IR_NONE);
        if (variant == 1 || variant == 3 || variant == 4)
        {
            tier1_select_test_node(&function, 3, IR_PTRTOINT, IR_I64, 2, BUSTER_IR_NONE, BUSTER_IR_NONE);
            tier1_select_test_node(&function, 4, IR_CONST, IR_I64, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
            tier1_select_test_node(&function, 5, IR_ADD, IR_I64, 3, 4, BUSTER_IR_NONE);
            tier1_select_test_node(&function, 6, IR_INTTOPTR, IR_PTR, 5, BUSTER_IR_NONE, BUSTER_IR_NONE);
        }
        else if (variant == 7)
        {
            tier1_select_test_node(&function, 3, IR_BR, IR_VOID, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
            tier1_select_test_node(&function, 4, IR_PTRTOINT, IR_I64, 2, BUSTER_IR_NONE, BUSTER_IR_NONE);
            tier1_select_test_node(&function, 5, IR_CONST, IR_I64, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
            tier1_select_test_node(&function, 6, IR_ADD, IR_I64, 4, 5, BUSTER_IR_NONE);
            tier1_select_test_node(&function, 7, IR_INTTOPTR, IR_PTR, 6, BUSTER_IR_NONE, BUSTER_IR_NONE);
        }
        else if (variant == 2)
        {
            tier1_select_test_node(&function, 3, IR_PTRTOINT, IR_I64, 2, BUSTER_IR_NONE, BUSTER_IR_NONE);
            tier1_select_test_node(&function, 4, IR_INTTOPTR, IR_PTR, 3, BUSTER_IR_NONE, BUSTER_IR_NONE);
            tier1_select_test_node(&function, 5, IR_PTRTOINT, IR_I64, 4, BUSTER_IR_NONE, BUSTER_IR_NONE);
            tier1_select_test_node(&function, 6, IR_CONST, IR_I64, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
            tier1_select_test_node(&function, 7, IR_ADD, IR_I64, 5, 6, BUSTER_IR_NONE);
            tier1_select_test_node(&function, 8, IR_INTTOPTR, IR_PTR, 7, BUSTER_IR_NONE, BUSTER_IR_NONE);
        }
        if (variant == 5)
        {
            if (shape == 0)
            {
                tier1_select_test_node(&function, 3, IR_LOAD, type, 2, BUSTER_IR_NONE, BUSTER_IR_NONE);
                tier1_select_test_node(&function, 4, IR_LOAD, type, 2, BUSTER_IR_NONE, BUSTER_IR_NONE);
                tier1_select_test_node(&function, 5, IR_XOR, type, 3, 4, BUSTER_IR_NONE);
            }
            else if (shape == 1)
            {
                tier1_select_test_node(&function, 3, IR_STORE, IR_VOID, 2, 1, BUSTER_IR_NONE);
                tier1_select_test_node(&function, 4, IR_LOAD, IR_I64, 2, BUSTER_IR_NONE, BUSTER_IR_NONE);
                tier1_select_test_node(&function, 5, IR_XOR, IR_I64, 4, 1, BUSTER_IR_NONE);
            }
            else
            {
                tier1_select_test_node(&function, 3, IR_PTRTOINT, IR_I64, 2, BUSTER_IR_NONE, BUSTER_IR_NONE);
                tier1_select_test_node(&function, 4, IR_PTRTOINT, IR_I64, 2, BUSTER_IR_NONE, BUSTER_IR_NONE);
                tier1_select_test_node(&function, 5, IR_ADD, IR_I64, 3, 4, BUSTER_IR_NONE);
            }
            tier1_select_test_node(&function, 6, IR_RET, IR_VOID, 5, BUSTER_IR_NONE, BUSTER_IR_NONE);
        }
        else if (variant == 6)
        {
            if (shape == 0)
            {
                tier1_select_test_node(&function, 3, IR_LOAD, type, 2, BUSTER_IR_NONE, BUSTER_IR_NONE);
                tier1_select_test_node(&function, 4, IR_RET, IR_VOID, 3, BUSTER_IR_NONE, BUSTER_IR_NONE);
            }
            else if (shape == 1)
            {
                tier1_select_test_node(&function, 3, IR_STORE, IR_VOID, 2, 1, BUSTER_IR_NONE);
                tier1_select_test_node(&function, 4, IR_RET, IR_VOID, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
            }
            else
            {
                tier1_select_test_node(&function, 3, IR_PTRTOINT, IR_I64, 2, BUSTER_IR_NONE, BUSTER_IR_NONE);
                tier1_select_test_node(&function, 4, IR_RET, IR_VOID, 3, BUSTER_IR_NONE, BUSTER_IR_NONE);
            }
        }
        else if (shape == 0)
        {
            tier1_select_test_node(&function, chain + 1, IR_LOAD, type, chain, BUSTER_IR_NONE, BUSTER_IR_NONE);
            tier1_select_test_node(&function, chain + 2, IR_RET, IR_VOID, chain + 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
        }
        else if (shape == 1)
        {
            tier1_select_test_node(&function, chain + 1, IR_STORE, IR_VOID, chain, 1, BUSTER_IR_NONE);
            tier1_select_test_node(&function, chain + 2, IR_RET, IR_VOID, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
        }
        else
        {
            tier1_select_test_node(&function, chain + 1, IR_PTRTOINT, IR_I64, chain, BUSTER_IR_NONE, BUSTER_IR_NONE);
            tier1_select_test_node(&function, chain + 2, IR_RET, IR_VOID, chain + 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
        }
    }
    if (created && variant == 6)
    {
        // Past the frame planner's bound (1 << 30) a slot is no frame object, and its address selects nothing.
        function.slots[2].alignment = UINT32_C(1) << 31;
        uint32_t failed = BUSTER_IR_NONE;
        const Tier1SelectError error = tier1_select_plan(&function, 0, output, scratch, &plans[0], &failed);
        tier1_select_test_expect(test, error == TIER1_SELECT_ERROR_UNSUPPORTED && failed == 2 && scratch->length == 0, "a slot aligned past the frame's bound selects nothing");
        function.slots[2].alignment = 8192;
    }
    uint32_t planned = 0;
    if (created)
    {
        char where[128];
        snprintf(where, sizeof(where), "stack fixture selects (shape=%u variant=%u width=%u)", shape, variant, width);
        planned = tier1_select_test_walk_plans(test, &function, dominance, output, scratch, plans, where);
    }
    if (planned == 1)
    {
        char where[160];
        snprintf(where, sizeof(where), "a walk to a frame object is its users' memory operand, or the shared lea past its edges (shape=%u variant=%u width=%u)", shape, variant, width);
        const Tier1SelectPattern* pattern = &plans[0].patterns[root];
        const int32_t walked = variant == 1 || variant == 7 ? 16 : variant == 2 ? -8 : variant == 3 ? INT32_MAX : 0;
        const uint8_t rule = shape == 0 ? TIER1_RULE_LOAD_ADDRESS : shape == 1 ? TIER1_RULE_STORE_ADDRESS : (variant == 4 || variant == 5 ? TIER1_RULE_COPY : TIER1_RULE_ADDRESS);
        const uint32_t folded = variant == 4 || (variant == 5 && shape == 2) ? 0 : 1;
        const uint32_t read = variant == 5 ? 2 : variant == 4 ? chain - 1 : chain;
        bool covered = true;
        for (uint32_t node = 2; node < root; node += 1)
        {
            // Past 32 bits the access keeps the address's lea, folding only its conversions; address-valued consumers
            // still share one lea; the entry block's branch is a terminator either way.
            covered &= plans[0].covered[node] == (variant == 4 ? (node == 2 || node == chain ? 1 : 0) : variant == 5 && shape == 2 ? 0 : variant == 7 && node == 3 ? 0 : 1);
        }
        const uint32_t first = plans[0].effective_use_offsets[root];
        const uint32_t uses = plans[0].effective_use_offsets[root + 1] - first;
        const uint32_t wanted = folded ? (shape == 1 ? 1u : 0u) : shape == 1 ? 2u : 1u;
        tier1_select_test_expect(test, pattern->rule == rule && pattern->values[0] == (folded ? BUSTER_IR_NONE : read) && pattern->values[1] == BUSTER_IR_NONE &&
                                           pattern->stack_object == (folded ? object : BUSTER_IR_NONE) && pattern->displacement == (folded ? walked : 0) && covered && uses == wanted &&
                                           (uses == 0 || plans[0].effective_use_values[first] == (folded && shape == 1 ? 1u : read)),
                                 where);
        if (variant == 4)
        {
            const Tier1SelectPattern* address = &plans[0].patterns[3];
            tier1_select_test_expect(test, address->rule == TIER1_RULE_ADDRESS && address->values[0] == BUSTER_IR_NONE && address->stack_object == object && address->displacement == 0,
                                     "past 32 bits the address itself is still the object's lea");
        }
    }
    arena_pop_to(output, 0);
    arena_pop_to(input, 0);
}
static void tier1_select_test_division_walk(Tier1SelectTest* test, uint8_t op, uint32_t width, uint32_t shift, bool negative, Arena* input, Arena* output, Arena* scratch, uint64_t* random)
{
    const uint8_t type = width == 4 ? IR_I32 : IR_I64;
    const uint32_t bits = width * 8;
    const uint64_t bits_mask = bits < 64 ? (UINT64_C(1) << bits) - 1 : UINT64_MAX;
    const bool is_signed = op == IR_SDIV || op == IR_SREM;
    const bool remainder = op == IR_UREM || op == IR_SREM;
    const bool mask = width == 4 || shift <= 31;
    uint8_t rule = TIER1_RULE_DIVIDE;
    if (shift == 0 && !negative)
    {
        rule = remainder ? TIER1_RULE_IMMEDIATE : TIER1_RULE_COPY;
    }
    else if (!is_signed && (!remainder || mask))
    {
        rule = TIER1_RULE_IMMEDIATE;
    }
    else if (is_signed && shift != 0)
    {
        rule = TIER1_RULE_DIVIDE_POWER;
    }
    const IrSizes sizes =
    {
        .instruction_count = 4,
        .block_count = 1,
        .constant_count = 1,
        .parameter_count = 1,
    };
    IrFunction function;
    const bool created = ir_create(input, &sizes, &function) == IR_OK;
    tier1_select_test_expect(test, created, "create division fixture");
    Tier1SelectPlan plans[2];
    if (created)
    {
        function.result_type = type;
        function.parameter_types[0] = type;
        function.block_offsets[1] = 4;
        const uint64_t magnitude = UINT64_C(1) << shift;
        function.constants[0].low = (negative ? 0 - magnitude : magnitude) & bits_mask;
        tier1_select_test_node(&function, 0, IR_PARAM, type, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_select_test_node(&function, 1, IR_CONST, type, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_select_test_node(&function, 2, op, type, 0, 1, BUSTER_IR_NONE);
        tier1_select_test_node(&function, 3, IR_RET, IR_VOID, 2, BUSTER_IR_NONE, BUSTER_IR_NONE);
    }
    if (created && tier1_select_test_walk_plans(test, &function, 0, output, scratch, plans, "division fixture selects") == 1)
    {
        const Tier1SelectPattern* pattern = &plans[0].patterns[2];
        tier1_select_test_expect(test, pattern->rule == rule && (rule == TIER1_RULE_DIVIDE || (plans[0].covered[1] && pattern->values[1] == BUSTER_IR_NONE)),
                                 "a division by a power of two is its shift, mask or signed sequence, its divisor folded");
        const uint8_t destinations[] = { X86_REGISTER_RAX, X86_REGISTER_RDI, X86_REGISTER_R10 };
        const uint64_t edges[] = { 0, 1, UINT64_MAX, UINT64_C(1) << shift, (UINT64_C(1) << shift) - 1, (UINT64_C(1) << shift) + 1, 0 - (UINT64_C(1) << shift), 1 - (UINT64_C(1) << shift),
                                   UINT64_C(1) << (bits - 1), (UINT64_C(1) << (bits - 1)) - 1 };
        if (rule != TIER1_RULE_DIVIDE)
        {
            for (uint32_t destination = 0; destination < BUSTER_ARRAY_LENGTH(destinations); destination += 1)
            {
                const uint8_t registers[4] = { X86_REGISTER_RDI, X86_REGISTER_RCX, destinations[destination], X86_REGISTER_RAX };
                const uint64_t mark = output->length;
                if (tier1_select_test_walk_load(test, &plans[0], registers, output))
                {
                    for (uint32_t sample = 0; sample < 24; sample += 1)
                    {
                        const uint64_t a = (sample < BUSTER_ARRAY_LENGTH(edges) ? edges[sample] : tier1_select_test_random(random)) & bits_mask;
                        tier1_select_test_expect(test, tier1_select_test_call(test, a, 0, 0) == tier1_select_test_interpret(&function, a, 0, 0), "a division by a power of two divides as C does");
                    }
                }
                arena_pop_to(output, mark);
            }
        }
    }
    arena_pop_to(output, 0);
    arena_pop_to(input, 0);
}

// A division of a by the constant `divisor` at `width` (#141): its reciprocal (TIER1_RULE_DIVIDE_RECIPROCAL) exactly where
// tier1_select_reciprocal_divisor takes the divisor's bits, with them and the division's in the pattern and the divisor
// folded into the division. The reciprocal's fixed-register records (tier1_select_fixed), which the uniform emitter
// refuses, run natively from each dividend register (rdi, rsi and rdx, where the arguments arrive, and rax, through a
// move before them) to each destination (rax, rdx, rcx, r10 and the dividend's own), on the dividend's edges: 0, ±1, the
// sign bit and its neighbours, the divisor's magnitude and its neighbours, their negations, the largest multiples of it
// and their neighbours and negations, and random ones, each with random bits past a 32-bit width, against the
// interpreter. Returns the longest of its sequences.
static uint32_t tier1_select_test_reciprocal_walk(Tier1SelectTest* test, uint8_t op, uint32_t width, uint64_t divisor, Arena* input, Arena* output, Arena* scratch, uint64_t* random)
{
    const uint8_t type = width == 4 ? IR_I32 : IR_I64;
    const uint32_t bits = width * 8;
    const uint64_t mask = bits < 64 ? (UINT64_C(1) << bits) - 1 : UINT64_MAX;
    const uint64_t sign = UINT64_C(1) << (bits - 1);
    const bool is_signed = op == IR_SDIV || op == IR_SREM;
    const bool remainder = op == IR_UREM || op == IR_SREM;
    const uint64_t pattern_divisor = divisor & mask;
    const bool reciprocal = tier1_select_reciprocal_divisor(pattern_divisor, width, is_signed);
    const IrSizes sizes =
    {
        .instruction_count = 4,
        .block_count = 1,
        .constant_count = 1,
        .parameter_count = 1,
    };
    IrFunction function;
    const bool created = ir_create(input, &sizes, &function) == IR_OK;
    tier1_select_test_expect(test, created, "create reciprocal fixture");
    Tier1SelectPlan plans[2];
    uint32_t longest = 0;
    if (created)
    {
        function.result_type = type;
        function.parameter_types[0] = type;
        function.block_offsets[1] = 4;
        function.constants[0].low = pattern_divisor;
        tier1_select_test_node(&function, 0, IR_PARAM, type, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_select_test_node(&function, 1, IR_CONST, type, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_select_test_node(&function, 2, op, type, 0, 1, BUSTER_IR_NONE);
        tier1_select_test_node(&function, 3, IR_RET, IR_VOID, 2, BUSTER_IR_NONE, BUSTER_IR_NONE);
    }
    if (created && tier1_select_test_walk_plans(test, &function, 0, output, scratch, plans, "reciprocal fixture selects") == 1)
    {
        const Tier1SelectPattern* pattern = &plans[0].patterns[2];
        const uint8_t flags = (uint8_t)((is_signed ? 1u : 0u) | (remainder ? 2u : 0u));
        tier1_select_test_expect(test, (pattern->rule == TIER1_RULE_DIVIDE_RECIPROCAL) == reciprocal, "a constant divisor takes its reciprocal but where div, idiv or a power of two's rules keep it");
        tier1_select_test_expect(test, !reciprocal || (pattern->immediate == pattern_divisor && pattern->scale == flags && pattern->values[0] == 0 && pattern->values[1] == BUSTER_IR_NONE && plans[0].covered[1]),
                                 "a reciprocal's pattern holds the divisor's bits and the division's, its divisor folded");
        const uint64_t magnitude = is_signed ? tier1_select_magnitude(pattern_divisor, width) : pattern_divisor;
        const uint64_t largest = (is_signed ? sign - 1 : mask) / (magnitude != 0 ? magnitude : 1) * magnitude;
        const uint64_t edges[] = { 0, 1, mask, mask - 1, sign, sign - 1, sign + 1, magnitude, magnitude - 1, magnitude + 1, 0 - magnitude, 1 - magnitude, 0 - magnitude - 1,
                                   largest, largest - 1, largest + 1, 0 - largest, 1 - largest, 0 - largest - 1, largest - magnitude, largest - magnitude - 1, 0 - largest + magnitude + 1 };
        const uint8_t dividends[] = { X86_REGISTER_RDI, X86_REGISTER_RSI, X86_REGISTER_RDX, X86_REGISTER_RAX };
        const uint8_t destinations[] = { X86_REGISTER_RAX, X86_REGISTER_RDX, X86_REGISTER_RCX, X86_REGISTER_R10, BUSTER_TIER1_SELECT_NO_REGISTER };
        for (uint32_t x = 0; reciprocal && x < BUSTER_ARRAY_LENGTH(dividends); x += 1)
        {
            for (uint32_t d = 0; d < BUSTER_ARRAY_LENGTH(destinations); d += 1)
            {
                const uint8_t destination = destinations[d] != BUSTER_TIER1_SELECT_NO_REGISTER ? destinations[d] : dividends[x];
                const uint8_t registers[4] = { dividends[x], 0, destination, 0 };
                const Tier1SelectHoles holes = tier1_select_holes(&plans[0], registers, 2);
                X86Instruction records[BUSTER_TIER1_SELECT_FIXED_RECORDS + 3];
                const uint32_t first = dividends[x] == X86_REGISTER_RAX ? 1 : 0;
                records[0] = tier1_select_move(8, X86_REGISTER_RAX, X86_REGISTER_RDI);
                const uint32_t sequence = tier1_select_fixed(&holes, records + first);
                longest = sequence > longest ? sequence : longest;
                tier1_select_test_expect(test, sequence != 0 && sequence <= BUSTER_TIER1_SELECT_FIXED_RECORDS, "a reciprocal's records fit a fixed-register rule's room");
                uint32_t count = first + sequence;
                records[count++] = tier1_select_move(8, X86_REGISTER_RAX, destination);
                records[count++] = (X86Instruction){ .form = X86_FORM_RET };
                const uint64_t mark = output->length;
                if (tier1_select_test_load_records(test, records, count, first, first + sequence, false))
                {
                    for (uint32_t sample = 0; sample < BUSTER_ARRAY_LENGTH(edges) + 10; sample += 1)
                    {
                        const uint64_t junk = tier1_select_test_random(random);
                        const uint64_t dividend = (sample < BUSTER_ARRAY_LENGTH(edges) ? edges[sample] & mask : tier1_select_test_random(random) & mask) | (width == 4 ? junk << 32 : 0);
                        const uint64_t a = dividends[x] == X86_REGISTER_RSI || dividends[x] == X86_REGISTER_RDX ? junk : dividend;
                        const uint64_t b = dividends[x] == X86_REGISTER_RSI ? dividend : junk;
                        const uint64_t c = dividends[x] == X86_REGISTER_RDX ? dividend : junk;
                        const uint64_t expected = tier1_select_test_interpret(&function, dividend, 0, 0);
                        const uint64_t actual = tier1_select_test_call(test, a, b, c);
                        if (actual != expected && test->failures < 20)
                        {
                            fprintf(stderr, "reciprocal op=%u width=%u divisor=%016" PRIx64 " dividend=%u destination=%u n=%016" PRIx64 " actual=%016" PRIx64 " expected=%016" PRIx64 "\n", op, width, pattern_divisor,
                                    dividends[x], destination, dividend, actual, expected);
                        }
                        tier1_select_test_expect(test, actual == expected, "a division by a constant's reciprocal divides as C does");
                    }
                }
                arena_pop_to(output, mark);
            }
        }
    }
    arena_pop_to(output, 0);
    arena_pop_to(input, 0);
    return longest;
}

// A shift by a register's records (tier1_select_fixed, TIER1_RULE_SHIFT) run natively at both widths, from each value
// register and count register to each destination: rcx, which the count takes, and the value's or the count's own among
// them, against C's shifts (#2592). The value shifts in the destination itself, and in the scratch register only where
// the destination is rcx, or holds the count while the value is in rcx. The arguments arrive in rdi and rsi, and moves
// before the records put them in the registers under test.
static void tier1_select_test_shift_records(Tier1SelectTest* test, uint64_t* random)
{
    const uint8_t operations[] = { X86_OPERATION_SHL, X86_OPERATION_SHR, X86_OPERATION_SAR };
    const uint8_t sources[] = { X86_REGISTER_RDI, X86_REGISTER_RCX, X86_REGISTER_RAX };
    const uint8_t counts[] = { X86_REGISTER_RSI, X86_REGISTER_RCX, X86_REGISTER_RDX };
    const uint8_t destinations[] = { X86_REGISTER_RAX, X86_REGISTER_RCX, X86_REGISTER_RDX, X86_REGISTER_R10, X86_REGISTER_RDI, X86_REGISTER_RSI };
    for (uint32_t o = 0; o < BUSTER_ARRAY_LENGTH(operations); o += 1)
    {
        for (uint32_t width = 4; width <= 8; width += 4)
        {
            for (uint32_t v = 0; v < BUSTER_ARRAY_LENGTH(sources); v += 1)
            {
                for (uint32_t c = 0; c < BUSTER_ARRAY_LENGTH(counts); c += 1)
                {
                    for (uint32_t d = 0; sources[v] != counts[c] && d < BUSTER_ARRAY_LENGTH(destinations); d += 1)
                    {
                        const Tier1SelectHoles holes = {
                            .rule = TIER1_RULE_SHIFT,
                            .operation = (X86Operation)operations[o],
                            .width = (uint8_t)width,
                            .destination = destinations[d],
                            .left = sources[v],
                            .right = counts[c],
                        };
                        X86Instruction records[BUSTER_TIER1_SELECT_FIXED_RECORDS + 6];
                        uint32_t count = 0;
                        records[count++] = tier1_select_move(8, X86_REGISTER_RAX, X86_REGISTER_RDI);
                        records[count++] = tier1_select_move(8, X86_REGISTER_RDX, X86_REGISTER_RSI);
                        if (sources[v] != X86_REGISTER_RAX)
                        {
                            records[count++] = tier1_select_move(8, sources[v], X86_REGISTER_RAX);
                        }
                        if (counts[c] != X86_REGISTER_RDX)
                        {
                            records[count++] = tier1_select_move(8, counts[c], X86_REGISTER_RDX);
                        }
                        const uint32_t first = count;
                        const uint32_t sequence = tier1_select_fixed(&holes, records + first);
                        tier1_select_test_expect(test, sequence != 0 && sequence <= BUSTER_TIER1_SELECT_FIXED_RECORDS, "a shift's records fit a fixed-register rule's room");
                        bool through = false;
                        for (uint32_t i = first; i < first + sequence; i += 1)
                        {
                            through = through || records[i].reg == BUSTER_TIER1_SELECT_SCRATCH || records[i].rm == BUSTER_TIER1_SELECT_SCRATCH;
                        }
                        const bool needed = destinations[d] == X86_REGISTER_RCX || (sources[v] == X86_REGISTER_RCX && destinations[d] == counts[c]);
                        tier1_select_test_expect(test, through == needed, "a shift goes through the scratch register only where the destination is rcx or holds the count while the value is in rcx");
                        count = first + sequence;
                        records[count++] = tier1_select_move(8, X86_REGISTER_RAX, destinations[d]);
                        records[count++] = (X86Instruction){ .form = X86_FORM_RET };
                        if (tier1_select_test_load_records(test, records, count, first, first + sequence, false))
                        {
                            const uint32_t bits = width * 8;
                            for (uint32_t sample = 0; sample < 16; sample += 1)
                            {
                                const uint64_t a = tier1_select_test_random(random);
                                const uint64_t b = sample < 3 ? (sample == 0 ? 0 : sample == 1 ? 1 : bits - 1) : tier1_select_test_random(random) % bits;
                                const uint64_t narrow = width == 4 ? (uint64_t)(uint32_t)a : a;
                                const uint64_t shl = width == 4 ? (uint64_t)(uint32_t)(narrow << b) : narrow << b;
                                const uint64_t shr = narrow >> b;
                                const uint64_t sar = width == 4 ? (uint64_t)(uint32_t)((int32_t)(uint32_t)a >> b) : (uint64_t)((int64_t)a >> b);
                                const uint64_t expected = operations[o] == X86_OPERATION_SHL ? shl : operations[o] == X86_OPERATION_SHR ? shr : sar;
                                const uint64_t actual = tier1_select_test_call(test, a, b, 0);
                                if (actual != expected && test->failures < 20)
                                {
                                    fprintf(stderr, "shift operation=%u width=%u value=%u count=%u destination=%u a=%016" PRIx64 " b=%" PRIu64 " actual=%016" PRIx64 " expected=%016" PRIx64 "\n", operations[o], width,
                                            sources[v], counts[c], destinations[d], a, b, actual, expected);
                                }
                                tier1_select_test_expect(test, actual == expected, "a shift by a register shifts as C does from every register");
                            }
                        }
                    }
                }
            }
        }
    }
}

// A division or remainder by a register's records (tier1_select_fixed, TIER1_RULE_DIVIDE) run natively, signed and
// unsigned at both widths, from each dividend register and divisor register to each destination, against C's (#2592).
// The divisor divides from its own register, and through the scratch register only where it is in rax or rdx, which the
// dividend's move and the extension write. The arguments arrive in rdi and rsi, and moves before the records put them in
// the registers under test.
static void tier1_select_test_divide_records(Tier1SelectTest* test, uint64_t* random)
{
    const uint8_t dividends[] = { X86_REGISTER_RDI, X86_REGISTER_RAX, X86_REGISTER_RCX };
    const uint8_t divisors[] = { X86_REGISTER_RSI, X86_REGISTER_RCX, X86_REGISTER_RDX, X86_REGISTER_RAX };
    const uint8_t destinations[] = { X86_REGISTER_RAX, X86_REGISTER_RDX, X86_REGISTER_RCX, X86_REGISTER_R10, X86_REGISTER_RDI, X86_REGISTER_RSI };
    for (uint32_t flags = 0; flags < 4; flags += 1)
    {
        for (uint32_t width = 4; width <= 8; width += 4)
        {
            for (uint32_t x = 0; x < BUSTER_ARRAY_LENGTH(dividends); x += 1)
            {
                for (uint32_t y = 0; y < BUSTER_ARRAY_LENGTH(divisors); y += 1)
                {
                    for (uint32_t d = 0; dividends[x] != divisors[y] && d < BUSTER_ARRAY_LENGTH(destinations); d += 1)
                    {
                        const Tier1SelectHoles holes = {
                            .rule = TIER1_RULE_DIVIDE,
                            .immediate = flags,
                            .width = (uint8_t)width,
                            .destination = destinations[d],
                            .left = dividends[x],
                            .right = divisors[y],
                        };
                        // a to r8 and b to r9 first, then each to its register, so that neither move overwrites the other.
                        X86Instruction records[BUSTER_TIER1_SELECT_FIXED_RECORDS + 6];
                        uint32_t count = 0;
                        records[count++] = tier1_select_move(8, X86_REGISTER_R8, X86_REGISTER_RDI);
                        records[count++] = tier1_select_move(8, X86_REGISTER_R9, X86_REGISTER_RSI);
                        records[count++] = tier1_select_move(8, dividends[x], X86_REGISTER_R8);
                        records[count++] = tier1_select_move(8, divisors[y], X86_REGISTER_R9);
                        const uint32_t first = count;
                        const uint32_t sequence = tier1_select_fixed(&holes, records + first);
                        tier1_select_test_expect(test, sequence != 0 && sequence <= BUSTER_TIER1_SELECT_FIXED_RECORDS, "a division's records fit a fixed-register rule's room");
                        bool through = false;
                        for (uint32_t i = first; i < first + sequence; i += 1)
                        {
                            through = through || records[i].reg == BUSTER_TIER1_SELECT_SCRATCH || records[i].rm == BUSTER_TIER1_SELECT_SCRATCH;
                        }
                        const bool needed = divisors[y] == X86_REGISTER_RAX || divisors[y] == X86_REGISTER_RDX;
                        tier1_select_test_expect(test, through == needed, "a division goes through the scratch register only where its divisor is in rax or rdx");
                        count = first + sequence;
                        records[count++] = tier1_select_move(8, X86_REGISTER_RAX, destinations[d]);
                        records[count++] = (X86Instruction){ .form = X86_FORM_RET };
                        if (tier1_select_test_load_records(test, records, count, first, first + sequence, false))
                        {
                            const bool is_signed = (flags & 1) != 0;
                            const bool remainder = (flags & 2) != 0;
                            for (uint32_t sample = 0; sample < 16; sample += 1)
                            {
                                const uint64_t a = tier1_select_test_random(random);
                                uint64_t b = tier1_select_test_random(random) >> (tier1_select_test_random(random) % 64);
                                b = (width == 4 ? (uint64_t)(uint32_t)b : b) == 0 ? 7 : b;
                                // INT_MIN / -1 traps: a divisor of -1 divides 5 instead.
                                const bool negative_one = width == 4 ? (uint32_t)b == UINT32_MAX : b == UINT64_MAX;
                                const uint64_t n = is_signed && negative_one ? 5 : a;
                                uint64_t expected = 0;
                                if (width == 4)
                                {
                                    const uint32_t u = (uint32_t)n;
                                    const uint32_t v = (uint32_t)b;
                                    expected = is_signed ? (uint64_t)(uint32_t)(remainder ? (int32_t)u % (int32_t)v : (int32_t)u / (int32_t)v) : (uint64_t)(remainder ? u % v : u / v);
                                }
                                else
                                {
                                    expected = is_signed ? (uint64_t)(remainder ? (int64_t)n % (int64_t)b : (int64_t)n / (int64_t)b) : remainder ? n % b : n / b;
                                }
                                const uint64_t actual = tier1_select_test_call(test, n, b, 0);
                                if (actual != expected && test->failures < 20)
                                {
                                    fprintf(stderr, "divide flags=%u width=%u dividend=%u divisor=%u destination=%u a=%016" PRIx64 " b=%016" PRIx64 " actual=%016" PRIx64 " expected=%016" PRIx64 "\n", flags, width,
                                            dividends[x], divisors[y], destinations[d], n, b, actual, expected);
                                }
                                tier1_select_test_expect(test, actual == expected, "a division by a register divides as C does from every register");
                            }
                        }
                    }
                }
            }
        }
    }
}

// Two divisions of a and b by one constant `divisor` at `width`, whose constant, used twice, folds into neither as a tree
// child. Both divisions must still choose the constant divisor's rule
// over div and idiv, for a power of two's rules and a reciprocal alike.
static void tier1_select_test_shared_divisor(Tier1SelectTest* test, uint8_t op, uint32_t width, uint64_t divisor, uint8_t rule, Arena* input, Arena* output, Arena* scratch)
{
    const uint8_t type = width == 4 ? IR_I32 : IR_I64;
    const IrSizes sizes =
    {
        .instruction_count = 7,
        .block_count = 1,
        .constant_count = 1,
        .parameter_count = 2,
    };
    IrFunction function;
    const bool created = ir_create(input, &sizes, &function) == IR_OK;
    tier1_select_test_expect(test, created, "create shared divisor fixture");
    if (created)
    {
        function.result_type = type;
        function.parameter_types[0] = type;
        function.parameter_types[1] = type;
        function.block_offsets[1] = 7;
        function.constants[0].low = width == 4 ? (uint32_t)divisor : divisor;
        tier1_select_test_node(&function, 0, IR_PARAM, type, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_select_test_node(&function, 1, IR_PARAM, type, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_select_test_node(&function, 2, IR_CONST, type, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_select_test_node(&function, 3, op, type, 0, 2, BUSTER_IR_NONE);
        tier1_select_test_node(&function, 4, op, type, 1, 2, BUSTER_IR_NONE);
        tier1_select_test_node(&function, 5, IR_ADD, type, 3, 4, BUSTER_IR_NONE);
        tier1_select_test_node(&function, 6, IR_RET, IR_VOID, 5, BUSTER_IR_NONE, BUSTER_IR_NONE);
        Tier1SelectPlan plan;
        uint32_t failed = 0;
        const bool planned = tier1_select_plan(&function, 0, output, scratch, &plan, &failed) == TIER1_SELECT_OK;
        tier1_select_test_expect(test, planned, "shared divisor fixture selects");
        for (uint32_t node = 3; planned && node <= 4; node += 1)
        {
            tier1_select_test_expect(test, plan.patterns[node].rule == rule && plan.patterns[node].values[1] == BUSTER_IR_NONE,
                                     "both uses of the shared constant divisor select its constant rule");
        }
    }
    arena_pop_to(output, 0);
    arena_pop_to(input, 0);
}

// #977's review: a node's room. Records appended past it write nothing there and mark the node's records overflowed,
// leaving the fields after the array as they were; the longest sequences, the signed power-of-two remainder's, fit
// the room at both widths and every shift that takes the immediate's forms.
static void tier1_select_test_room(Tier1SelectTest* test)
{
    Tier1SelectRecords records = { .value = 0x5a5a5a5a5a5a5a5a, .row = 0x1234, .context = 0x4321, .request = 3, .destination = 7, .requested = true };
    bool kept = true;
    for (uint32_t r = 0; r < BUSTER_TIER1_SELECT_RECORDS_PER_NODE + 3; r += 1)
    {
        tier1_select_append(&records, (X86Instruction){ .form = X86_FORM_RET, .immediate = (int32_t)r });
        kept &= records.count == (r < BUSTER_TIER1_SELECT_RECORDS_PER_NODE ? r + 1 : BUSTER_TIER1_SELECT_RECORDS_PER_NODE) && records.overflowed == (r >= BUSTER_TIER1_SELECT_RECORDS_PER_NODE);
    }
    for (uint32_t r = 0; r < BUSTER_TIER1_SELECT_RECORDS_PER_NODE; r += 1)
    {
        kept &= records.records[r].immediate == (int32_t)r;
    }
    tier1_select_test_expect(test, kept && records.value == 0x5a5a5a5a5a5a5a5a && records.row == 0x1234 && records.context == 0x4321 && records.request == 3 && records.destination == 7 && records.requested,
                             "records past a node's room write nothing there and mark it overflowed");
    // #989's review: a request takes the room's last record, and one past it writes nothing, its request's fields kept.
    Tier1SelectRecords full = {0};
    for (uint32_t r = 0; r + 1 < BUSTER_TIER1_SELECT_RECORDS_PER_NODE; r += 1)
    {
        tier1_select_append(&full, (X86Instruction){ .form = X86_FORM_RET, .immediate = (int32_t)r });
    }
    tier1_select_request(&full, X86_OPERATION_ADD, 8, X86_REGISTER_RCX, 5, 0);
    const Tier1SelectRecords last = full;
    tier1_select_request(&full, X86_OPERATION_SUB, 4, X86_REGISTER_RAX, 77, 0);
    tier1_select_test_expect(test, last.requested && last.request == BUSTER_TIER1_SELECT_RECORDS_PER_NODE - 1 && last.count == BUSTER_TIER1_SELECT_RECORDS_PER_NODE && !last.overflowed && full.overflowed &&
                                       full.requested && full.request == last.request && full.destination == last.destination && full.row == last.row && full.value == last.value &&
                                       full.context == last.context && full.count == last.count && memcmp(full.records, last.records, sizeof(full.records)) == 0,
                             "a request takes a node's last record, and one past its room changes no record or request");
    for (uint32_t width = 4; width <= 8; width += 4)
    {
        for (uint32_t shift = 1; shift <= 31; shift += 1)
        {
            for (uint32_t remainder = 0; remainder < 2; remainder += 1)
            {
                const Tier1SelectHoles holes =
                {
                    .rule = TIER1_RULE_DIVIDE_POWER,
                    .width = (uint8_t)width,
                    .destination = X86_REGISTER_RAX,
                    .left = X86_REGISTER_RDI,
                    .scale = (uint8_t)shift,
                    .immediate = 1 | (remainder != 0 ? 2 : 0),
                };
                const Tier1SelectRecords selected = tier1_select_test_expand(test, &holes);
                const uint32_t expected = (shift > 1 ? 1u : 0u) + 3 + (remainder != 0 ? 2u : 1u);
                tier1_select_test_expect(test, selected.count == expected && !selected.overflowed, "the signed power-of-two sequence fits a node's room");
            }
        }
    }
}

// Labels and an indirect jump (#789), for this test and tier1_labels_test.c: f(x, y) takes s = x & 3, and with s == 0
// goes to label 0 directly with r = y; otherwise it takes label s - 1's address (a select of three labels' symbols, 1 to
// 3) to its dispatch block, last in the layout, which defines d = x + y and jumps there. Label 0 is r = phi(y, x), whose
// x and y stay live, 2r + (x ^ y); label 1 is d - x and label 2 d ^ y, reading d before its definition in the layout.
static bool tier1_select_test_indirect_function(Arena* input, IrFunction* function)
{
    const IrSizes sizes = {
        .instruction_count = 28,
        .block_count = 6,
        .constant_count = 4,
        .parameter_count = 2,
        .extra_count = 4,
        .label_count = 3,
    };
    const bool created = ir_create(input, &sizes, function) == IR_OK;
    if (created)
    {
        static const uint32_t offsets[] = { 0, 7, 17, 22, 24, 26, 28 };
        static const uint32_t extra[] = { 0, 1, 5, 0 };
        static const uint32_t labels[] = { 2, 3, 4 };
        memcpy(function->block_offsets, offsets, sizeof(offsets));
        memcpy(function->extra, extra, sizeof(extra));
        memcpy(function->labels, labels, sizeof(labels));
        function->result_type = IR_I64;
        function->parameter_types[0] = IR_I64;
        function->parameter_types[1] = IR_I64;
        function->symbol_count = 4;
        function->constants[0].low = 3;
        function->constants[1].low = 0;
        function->constants[2].low = 1;
        function->constants[3].low = 2;
        tier1_select_test_node(function, 0, IR_PARAM, IR_I64, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_select_test_node(function, 1, IR_PARAM, IR_I64, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_select_test_node(function, 2, IR_CONST, IR_I64, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_select_test_node(function, 3, IR_AND, IR_I64, 0, 2, BUSTER_IR_NONE);
        tier1_select_test_node(function, 4, IR_CONST, IR_I64, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_select_test_node(function, 5, IR_ICMP, IR_I1, 3, 4, IR_EQ);
        tier1_select_test_node(function, 6, IR_CBR, IR_VOID, 5, 2, 1);
        tier1_select_test_node(function, 7, IR_CONST, IR_I64, 2, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_select_test_node(function, 8, IR_ICMP, IR_I1, 3, 7, IR_EQ);
        tier1_select_test_node(function, 9, IR_SYMBOL_ADDR, IR_PTR, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_select_test_node(function, 10, IR_SYMBOL_ADDR, IR_PTR, 2, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_select_test_node(function, 11, IR_SYMBOL_ADDR, IR_PTR, 3, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_select_test_node(function, 12, IR_CONST, IR_I64, 3, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_select_test_node(function, 13, IR_ICMP, IR_I1, 3, 12, IR_EQ);
        tier1_select_test_node(function, 14, IR_SELECT, IR_PTR, 13, 10, 11);
        tier1_select_test_node(function, 15, IR_SELECT, IR_PTR, 8, 9, 14);
        tier1_select_test_node(function, 16, IR_BR, IR_VOID, 5, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_select_test_node(function, 17, IR_PHI, IR_I64, 0, 2, BUSTER_IR_NONE);
        tier1_select_test_node(function, 18, IR_ADD, IR_I64, 17, 17, BUSTER_IR_NONE);
        tier1_select_test_node(function, 19, IR_XOR, IR_I64, 0, 1, BUSTER_IR_NONE);
        tier1_select_test_node(function, 20, IR_ADD, IR_I64, 18, 19, BUSTER_IR_NONE);
        tier1_select_test_node(function, 21, IR_RET, IR_VOID, 20, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_select_test_node(function, 22, IR_SUB, IR_I64, 26, 0, BUSTER_IR_NONE);
        tier1_select_test_node(function, 23, IR_RET, IR_VOID, 22, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_select_test_node(function, 24, IR_XOR, IR_I64, 26, 1, BUSTER_IR_NONE);
        tier1_select_test_node(function, 25, IR_RET, IR_VOID, 24, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_select_test_node(function, 26, IR_ADD, IR_I64, 0, 1, BUSTER_IR_NONE);
        tier1_select_test_node(function, 27, IR_BR_INDIRECT, IR_VOID, 15, BUSTER_IR_NONE, BUSTER_IR_NONE);
    }
    return created;
}

// tier1_select_test_indirect_function's result, from the inputs alone.
static uint64_t tier1_select_test_indirect_oracle(uint64_t x, uint64_t y)
{
    const uint64_t s = x & 3;
    const uint64_t d = x + y;
    return s == 0 ? 2 * y + (x ^ y) : s == 1 ? 2 * x + (x ^ y) : s == 2 ? d - x : d ^ y;
}

// The indirect jump's plan (#789): refused without dominance, its labels' blocks reading the dispatch block's value
// before its definition in the layout; with it, the jump through the select's register, the same plan
// without the verification, and the uniform-register consumer, which has no labels' symbols, refusing it.
static void tier1_select_test_indirect(Tier1SelectTest* test)
{
    Arena input = arena_reserve(1u << 20);
    Arena output = arena_reserve(8u << 20);
    Arena scratch = arena_reserve(8u << 20);
    IrFunction function;
    const bool created = tier1_select_test_indirect_function(&input, &function);
    tier1_select_test_expect(test, created && ir_verify(&function, &scratch, 0).error == IR_OK, "the indirect jump's fixture is valid IR");
    Tier1SelectPlan plan;
    uint32_t failed = 0;
    tier1_select_test_expect(test, created && tier1_select_plan(&function, 0, &output, &scratch, &plan, &failed) == TIER1_SELECT_ERROR_INVALID && output.length == 0 && scratch.length == 0,
                             "values of other blocks need their dominance");
    IrCfg cfg = { 0 };
    Dominators dominators = { 0 };
    bool planned = created && ir_build_cfg(&function, &output, &scratch, &cfg) == IR_OK;
    if (planned)
    {
        const DominatorCfg graph =
        {
            .block_count = cfg.block_count,
            .edge_count = cfg.edge_count,
            .entry = 0,
            .successor_offsets = cfg.successor_offsets,
            .successors = cfg.successors,
            .predecessor_offsets = cfg.predecessor_offsets,
            .predecessors = cfg.predecessors,
        };
        DominatorOptions options = dominators_options();
        options.outputs = 0;
        planned = dominators_analyze(&output, &scratch, &graph, options, &dominators) == DOMINATOR_OK;
    }
    const IrDominance dominance = planned ? (IrDominance){ .enter = dominators.preorder, .leave = dominators.subtree_end, .block_count = dominators.block_count } : (IrDominance){ 0 };
    const uint64_t scratch_mark = scratch.length;
    planned = planned && tier1_select_plan(&function, &dominance, &output, &scratch, &plan, &failed) == TIER1_SELECT_OK && scratch.length == scratch_mark;
    tier1_select_test_expect(test, planned, "a function of labels and an indirect jump selects");
    if (planned)
    {
        const Tier1SelectPattern* jump = &plan.patterns[27];
        tier1_select_test_expect(test, jump->rule == TIER1_RULE_JUMP_INDIRECT && jump->values[0] == 15 && jump->values[1] == BUSTER_IR_NONE && !plan.covered[15],
                                 "the indirect jump goes through its target's register");
        tier1_select_test_expect(test, tier1_select_test_plan_again(&function, &dominance, &plan, false, &output, &scratch), "the indirect jump's plan without verification is the same");
        Tier1SelectCode code;
        const uint64_t mark = output.length;
        tier1_select_test_expect(test, tier1_select_emit(&plan, (const uint8_t[28]){ 0 }, test->allowed, &output, &code, &failed) == TIER1_SELECT_ERROR_UNSUPPORTED && output.length == mark,
                                 "the uniform-register consumer refuses a function with labels");
    }
    arena_release(&input);
    arena_release(&output);
    arena_release(&scratch);
}

// #1016's review: a dispatch block, last, whose value the labels' blocks read is a chain each of whose values only the
// next reads: w = 5y, t = x ^ w, u = t + y. The labels' blocks return u - x (label 0) and u ^ y (label 1); the entry
// picks label 0 where x is even. The selector's walk back passes w, t and u before their uses mark them needed.
static bool tier1_select_test_indirect_chain_function(Arena* input, IrFunction* function)
{
    const IrSizes sizes = {
        .instruction_count = 19,
        .block_count = 4,
        .constant_count = 3,
        .parameter_count = 2,
        .label_count = 2,
    };
    const bool created = ir_create(input, &sizes, function) == IR_OK;
    if (created)
    {
        static const uint32_t offsets[] = { 0, 10, 12, 14, 19 };
        static const uint32_t labels[] = { 1, 2 };
        memcpy(function->block_offsets, offsets, sizeof(offsets));
        memcpy(function->labels, labels, sizeof(labels));
        function->result_type = IR_I64;
        function->parameter_types[0] = IR_I64;
        function->parameter_types[1] = IR_I64;
        function->symbol_count = 3;
        function->constants[0].low = 1;
        function->constants[1].low = 0;
        function->constants[2].low = 5;
        tier1_select_test_node(function, 0, IR_PARAM, IR_I64, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_select_test_node(function, 1, IR_PARAM, IR_I64, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_select_test_node(function, 2, IR_CONST, IR_I64, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_select_test_node(function, 3, IR_AND, IR_I64, 0, 2, BUSTER_IR_NONE);
        tier1_select_test_node(function, 4, IR_CONST, IR_I64, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_select_test_node(function, 5, IR_ICMP, IR_I1, 3, 4, IR_EQ);
        tier1_select_test_node(function, 6, IR_SYMBOL_ADDR, IR_PTR, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_select_test_node(function, 7, IR_SYMBOL_ADDR, IR_PTR, 2, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_select_test_node(function, 8, IR_SELECT, IR_PTR, 5, 6, 7);
        tier1_select_test_node(function, 9, IR_BR, IR_VOID, 3, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_select_test_node(function, 10, IR_SUB, IR_I64, 17, 0, BUSTER_IR_NONE);
        tier1_select_test_node(function, 11, IR_RET, IR_VOID, 10, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_select_test_node(function, 12, IR_XOR, IR_I64, 17, 1, BUSTER_IR_NONE);
        tier1_select_test_node(function, 13, IR_RET, IR_VOID, 12, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_select_test_node(function, 14, IR_CONST, IR_I64, 2, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_select_test_node(function, 15, IR_MUL, IR_I64, 1, 14, BUSTER_IR_NONE);
        tier1_select_test_node(function, 16, IR_XOR, IR_I64, 0, 15, BUSTER_IR_NONE);
        tier1_select_test_node(function, 17, IR_ADD, IR_I64, 16, 1, BUSTER_IR_NONE);
        tier1_select_test_node(function, 18, IR_BR_INDIRECT, IR_VOID, 8, BUSTER_IR_NONE, BUSTER_IR_NONE);
    }
    return created;
}

// tier1_select_test_indirect_chain_function's result, from the inputs alone.
static uint64_t tier1_select_test_indirect_chain_oracle(uint64_t x, uint64_t y)
{
    const uint64_t u = (x ^ (y * 5)) + y;
    return (x & 1) == 0 ? u - x : u ^ y;
}

// #1016's review: two indirect jumps that may both go to both labels, a block's each, the entry picking the block by x's
// low bit and each jump the label by its second bit. With `phis`, each label's block takes a phi of x from one jump and of
// y from the other and reads x and y after it, so that neither edge leaves the phi's value where it was: label 0 returns
// (v0 - x) ^ y with v0 = x from the first jump and y from the second, label 1 (v1 + x) * y with v1 = y and x. Without,
// label 0 returns 10 and label 1 returns 20, and no edge has moves.
static bool tier1_select_test_shared_labels_function(Arena* input, bool phis, IrFunction* function)
{
    const IrSizes sizes = {
        .instruction_count = phis ? 29 : 25,
        .block_count = 5,
        .constant_count = phis ? 4 : 6,
        .parameter_count = 2,
        .extra_count = phis ? 12 : 4,
        .label_count = 2,
    };
    const bool created = ir_create(input, &sizes, function) == IR_OK;
    if (created)
    {
        static const uint32_t phi_offsets[] = { 0, 7, 14, 21, 25, 29 };
        static const uint32_t plain_offsets[] = { 0, 7, 14, 21, 23, 25 };
        static const uint32_t extra[] = { 0, 1, 0, 1, 1, 0, 2, 1, 1, 1, 2, 0 };
        static const uint32_t labels[] = { 3, 4 };
        memcpy(function->block_offsets, phis ? phi_offsets : plain_offsets, sizeof(phi_offsets));
        memcpy(function->extra, extra, sizes.extra_count * sizeof(uint32_t));
        memcpy(function->labels, labels, sizeof(labels));
        function->result_type = IR_I64;
        function->parameter_types[0] = IR_I64;
        function->parameter_types[1] = IR_I64;
        function->symbol_count = 3;
        function->constants[0].low = 1;
        function->constants[1].low = 0;
        function->constants[2].low = 2;
        function->constants[3].low = 2;
        tier1_select_test_node(function, 0, IR_PARAM, IR_I64, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_select_test_node(function, 1, IR_PARAM, IR_I64, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_select_test_node(function, 2, IR_CONST, IR_I64, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_select_test_node(function, 3, IR_AND, IR_I64, 0, 2, BUSTER_IR_NONE);
        tier1_select_test_node(function, 4, IR_CONST, IR_I64, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_select_test_node(function, 5, IR_ICMP, IR_I1, 3, 4, IR_EQ);
        tier1_select_test_node(function, 6, IR_CBR, IR_VOID, 5, 1, 2);
        tier1_select_test_node(function, 7, IR_SYMBOL_ADDR, IR_PTR, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_select_test_node(function, 8, IR_SYMBOL_ADDR, IR_PTR, 2, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_select_test_node(function, 9, IR_CONST, IR_I64, 2, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_select_test_node(function, 10, IR_AND, IR_I64, 0, 9, BUSTER_IR_NONE);
        tier1_select_test_node(function, 11, IR_ICMP, IR_I1, 10, 4, IR_EQ);
        tier1_select_test_node(function, 12, IR_SELECT, IR_PTR, 11, 7, 8);
        tier1_select_test_node(function, 13, IR_BR_INDIRECT, IR_VOID, 12, 0, 2);
        tier1_select_test_node(function, 14, IR_SYMBOL_ADDR, IR_PTR, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_select_test_node(function, 15, IR_SYMBOL_ADDR, IR_PTR, 2, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_select_test_node(function, 16, IR_CONST, IR_I64, 3, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_select_test_node(function, 17, IR_AND, IR_I64, 0, 16, BUSTER_IR_NONE);
        tier1_select_test_node(function, 18, IR_ICMP, IR_I1, 17, 4, IR_NE);
        tier1_select_test_node(function, 19, IR_SELECT, IR_PTR, 18, 14, 15);
        tier1_select_test_node(function, 20, IR_BR_INDIRECT, IR_VOID, 19, 2, 2);
        if (phis)
        {
            tier1_select_test_node(function, 21, IR_PHI, IR_I64, 4, 2, BUSTER_IR_NONE);
            tier1_select_test_node(function, 22, IR_SUB, IR_I64, 21, 0, BUSTER_IR_NONE);
            tier1_select_test_node(function, 23, IR_XOR, IR_I64, 22, 1, BUSTER_IR_NONE);
            tier1_select_test_node(function, 24, IR_RET, IR_VOID, 23, BUSTER_IR_NONE, BUSTER_IR_NONE);
            tier1_select_test_node(function, 25, IR_PHI, IR_I64, 8, 2, BUSTER_IR_NONE);
            tier1_select_test_node(function, 26, IR_ADD, IR_I64, 25, 0, BUSTER_IR_NONE);
            tier1_select_test_node(function, 27, IR_MUL, IR_I64, 26, 1, BUSTER_IR_NONE);
            tier1_select_test_node(function, 28, IR_RET, IR_VOID, 27, BUSTER_IR_NONE, BUSTER_IR_NONE);
        }
        else
        {
            function->constants[4].low = 10;
            function->constants[5].low = 20;
            tier1_select_test_node(function, 21, IR_CONST, IR_I64, 4, BUSTER_IR_NONE, BUSTER_IR_NONE);
            tier1_select_test_node(function, 22, IR_RET, IR_VOID, 21, BUSTER_IR_NONE, BUSTER_IR_NONE);
            tier1_select_test_node(function, 23, IR_CONST, IR_I64, 5, BUSTER_IR_NONE, BUSTER_IR_NONE);
            tier1_select_test_node(function, 24, IR_RET, IR_VOID, 23, BUSTER_IR_NONE, BUSTER_IR_NONE);
        }
    }
    return created;
}

// tier1_select_test_shared_labels_function's result without phis, from the inputs alone.
static uint64_t tier1_select_test_shared_labels_oracle(uint64_t x)
{
    const bool first = (x & 2) == 0;
    return (x & 1) == 0 ? (first ? 10 : 20) : (first ? 20 : 10);
}

// The function's dominance, into *dominance (its columns in `output`): whether the CFG and the analysis succeeded.
static bool tier1_select_test_dominance(const IrFunction* function, Arena* output, Arena* scratch, IrDominance* dominance)
{
    IrCfg cfg = { 0 };
    Dominators dominators = { 0 };
    bool built = ir_build_cfg(function, output, scratch, &cfg) == IR_OK;
    if (built)
    {
        const DominatorCfg graph =
        {
            .block_count = cfg.block_count,
            .edge_count = cfg.edge_count,
            .entry = 0,
            .successor_offsets = cfg.successor_offsets,
            .successors = cfg.successors,
            .predecessor_offsets = cfg.predecessor_offsets,
            .predecessors = cfg.predecessors,
        };
        DominatorOptions options = dominators_options();
        options.outputs = 0;
        built = dominators_analyze(output, scratch, &graph, options, &dominators) == DOMINATOR_OK;
    }
    *dominance = built ? (IrDominance){ .enter = dominators.preorder, .leave = dominators.subtree_end, .block_count = dominators.block_count } : (IrDominance){ 0 };
    return built;
}

// A plan's covered flags and its effective uses agree: no computed node reads a covered one.
static bool tier1_select_test_plan_consistent(const Tier1SelectPlan* plan)
{
    bool consistent = true;
    for (uint32_t node = 0; node < plan->function->instruction_count; node += 1)
    {
        for (uint32_t u = plan->effective_use_offsets[node]; plan->covered[node] == 0 && u < plan->effective_use_offsets[node + 1]; u += 1)
        {
            consistent &= plan->covered[plan->effective_use_values[u]] == 0;
        }
    }
    return consistent;
}

// #1016's review: the chain the labels' blocks read from the dispatch block, each value computed, with
// every computed node's values computed too; and the functions with shared labels select successfully.
static void tier1_select_test_indirect_review(Tier1SelectTest* test)
{
    Arena input = arena_reserve(1u << 20);
    Arena output = arena_reserve(8u << 20);
    Arena scratch = arena_reserve(8u << 20);
    for (uint32_t fixture = 0; fixture < 3; fixture += 1)
    {
        IrFunction function;
        const bool created = fixture == 0 ? tier1_select_test_indirect_chain_function(&input, &function) : tier1_select_test_shared_labels_function(&input, fixture == 1, &function);
        tier1_select_test_expect(test, created && ir_verify(&function, &scratch, 0).error == IR_OK, "the review's indirect jumps' fixtures are valid IR");
        IrDominance dominance;
        bool planned = created && tier1_select_test_dominance(&function, &output, &scratch, &dominance);
        if (planned)
        {
            Tier1SelectPlan plan;
            uint32_t failed = 0;
            const uint64_t scratch_mark = scratch.length;
            planned = tier1_select_plan(&function, &dominance, &output, &scratch, &plan, &failed) == TIER1_SELECT_OK && scratch.length == scratch_mark;
            tier1_select_test_expect(test, planned, "the review's indirect jumps' fixtures select");
            tier1_select_test_expect(test, planned && tier1_select_test_plan_consistent(&plan), "no computed node reads a covered one");
            tier1_select_test_expect(test, !planned || fixture != 0 || (plan.covered[15] == 0 && plan.covered[16] == 0 && plan.covered[17] == 0),
                                     "a later block's chain that only earlier blocks read is computed, each value of it");
        }
        arena_pop_to(&output, 0);
        arena_pop_to(&input, 0);
    }
    arena_release(&input);
    arena_release(&output);
    arena_release(&scratch);
}

// The value of node `*next`, which the next call defines: the variadic fixture's builder numbers its nodes as it goes.
static uint32_t tier1_select_test_append(IrFunction* function, uint32_t* next, uint8_t op, uint8_t type, uint32_t a, uint32_t b, uint32_t c)
{
    const uint32_t node = *next;
    tier1_select_test_node(function, node, op, type, a, b, c);
    *next = node + 1;
    return node;
}

#define BUSTER_TIER1_SELECT_TEST_VARIADIC_SHAPES 4

// A variadic definition (#789), f(n, ...), which reads its incoming frame through its anchors as va_start's lowering
// reaches them: its register save area (slot 0) and its overflow area (slot 1). It folds, as h = h * 31 + v from the
// first value, the save area's six general slots (rdi's, n, first), the overflow area's first two slots (the first
// unnamed arguments on the stack) and, for shapes 1 and 2, the low eightbyte of the save area's first vector slot,
// xmm0's, which the prologue saves where al isn't zero. Shape 2 also stores h into a 64-byte object aligned to 64
// (slot 2) and returns it from there: its frame is realigned, with a frame pointer, from which the overflow area's
// address comes. Shape 3 folds, in the second general slot's place, the result of a call through the pointer that slot
// holds (rsi's, the first unnamed argument) of the first slot's value, the others live across the call: in callee-saved
// registers, which the prologue pushes before its subtraction, past which the overflow area's address comes where the
// frame keeps no pointer. With `records`, it has its own ABI records too (n's location), which selection doesn't take.
static bool tier1_select_test_variadic_function(Arena* input, uint32_t shape, bool records, IrFunction* function)
{
    const bool vector = shape == 1 || shape == 2;
    const bool calls = shape == 3;
    const IrSizes sizes = {
        .instruction_count = shape == 0 ? 33 : shape == 1 ? 37 : shape == 2 ? 40 : 35,
        .block_count = 1,
        .extra_count = calls ? 1 : 0,
        .constant_count = 1,
        .slot_count = shape == 2 ? 3 : 2,
        .address_count = 7,
        .call_count = calls ? 1 : 0,
        .call_type_count = calls ? 1 : 0,
        .parameter_count = 1,
        .passed_count = records ? 1 : 0,
    };
    const bool created = ir_create(input, &sizes, function) == IR_OK;
    if (created)
    {
        if (records)
        {
            function->parameter_passed = 1;
            function->passed[0] = (IrPassed){ .location = { .kind = BUSTER_ABI_LOCATION_REGISTERS, .registers = { BUSTER_ABI_RDI, BUSTER_ABI_REGISTER_NONE } } };
        }
        function->block_offsets[1] = (uint32_t)sizes.instruction_count;
        function->result_type = IR_I64;
        function->parameter_types[0] = IR_I64;
        function->variadic = true;
        function->incoming = (AbiCall){ .stack_alignment_log2 = BUSTER_ABI_STACK_ALIGNMENT_LOG2, .integer_registers = 1 };
        function->slots[0] = (IrSlot){ .size = BUSTER_ABI_SAVE_AREA_BYTES, .alignment = 16, .type = IR_VOID, .flags = BUSTER_IR_SLOT_ADDRESS_TAKEN | BUSTER_IR_SLOT_REGISTER_SAVE_AREA };
        function->slots[1] = (IrSlot){ .size = 0, .alignment = 16, .type = IR_VOID, .flags = BUSTER_IR_SLOT_ADDRESS_TAKEN | BUSTER_IR_SLOT_OVERFLOW_AREA };
        if (shape == 2)
        {
            function->slots[2] = (IrSlot){ .size = 64, .alignment = 64, .type = IR_I64, .flags = BUSTER_IR_SLOT_ADDRESS_TAKEN };
        }
        function->constants[0].low = 31;
        for (uint32_t k = 0; k < 5; k += 1)
        {
            function->addresses[k] = (IrAddress){ .offset = 8 * (k + 1), .scale = 1 };
        }
        function->addresses[5] = (IrAddress){ .offset = 8, .scale = 1 };
        function->addresses[6] = (IrAddress){ .offset = BUSTER_ABI_SAVE_AREA_VECTOR_OFFSET, .scale = 1 };
        uint32_t next = 0;
        uint32_t values[9];
        uint32_t value_count = 0;
        tier1_select_test_append(function, &next, IR_PARAM, IR_I64, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        const uint32_t save = tier1_select_test_append(function, &next, IR_STACK_ADDR, IR_PTR, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        const uint32_t overflow = tier1_select_test_append(function, &next, IR_STACK_ADDR, IR_PTR, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
        values[value_count++] = tier1_select_test_append(function, &next, IR_LOAD, IR_I64, save, BUSTER_IR_NONE, BUSTER_IR_NONE);
        for (uint32_t k = 0; k < 5; k += 1)
        {
            const uint32_t address = tier1_select_test_append(function, &next, IR_ADDRESS, IR_PTR, save, BUSTER_IR_NONE, k);
            values[value_count++] = tier1_select_test_append(function, &next, IR_LOAD, IR_I64, address, BUSTER_IR_NONE, BUSTER_IR_NONE);
        }
        if (calls)
        {
            const uint32_t callee = tier1_select_test_append(function, &next, IR_INTTOPTR, IR_PTR, values[1], BUSTER_IR_NONE, BUSTER_IR_NONE);
            function->extra[0] = values[0];
            function->call_types[0] = IR_I64;
            function->calls[0] = (IrCall){ .argument_first = 0, .argument_count = 1, .type_first = 0, .parameter_count = 1, .result_type = IR_I64 };
            values[1] = tier1_select_test_append(function, &next, IR_CALL_INDIRECT, IR_I64, callee, 0, BUSTER_IR_NONE);
        }
        values[value_count++] = tier1_select_test_append(function, &next, IR_LOAD, IR_I64, overflow, BUSTER_IR_NONE, BUSTER_IR_NONE);
        const uint32_t second = tier1_select_test_append(function, &next, IR_ADDRESS, IR_PTR, overflow, BUSTER_IR_NONE, 5);
        values[value_count++] = tier1_select_test_append(function, &next, IR_LOAD, IR_I64, second, BUSTER_IR_NONE, BUSTER_IR_NONE);
        if (vector)
        {
            const uint32_t slot = tier1_select_test_append(function, &next, IR_ADDRESS, IR_PTR, save, BUSTER_IR_NONE, 6);
            values[value_count++] = tier1_select_test_append(function, &next, IR_LOAD, IR_I64, slot, BUSTER_IR_NONE, BUSTER_IR_NONE);
        }
        const uint32_t multiplier = tier1_select_test_append(function, &next, IR_CONST, IR_I64, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        uint32_t h = values[0];
        for (uint32_t v = 1; v < value_count; v += 1)
        {
            const uint32_t product = tier1_select_test_append(function, &next, IR_MUL, IR_I64, h, multiplier, BUSTER_IR_NONE);
            h = tier1_select_test_append(function, &next, IR_ADD, IR_I64, product, values[v], BUSTER_IR_NONE);
        }
        if (shape == 2)
        {
            const uint32_t object = tier1_select_test_append(function, &next, IR_STACK_ADDR, IR_PTR, 2, BUSTER_IR_NONE, BUSTER_IR_NONE);
            tier1_select_test_append(function, &next, IR_STORE, IR_VOID, object, h, BUSTER_IR_NONE);
            h = tier1_select_test_append(function, &next, IR_LOAD, IR_I64, object, BUSTER_IR_NONE, BUSTER_IR_NONE);
        }
        tier1_select_test_append(function, &next, IR_RET, IR_VOID, h, BUSTER_IR_NONE, BUSTER_IR_NONE);
        assert(next == sizes.instruction_count);
    }
    return created;
}

// Shape 3's callee, whose address the native samples pass as the first unnamed argument (tier1_variadic_test.c).
static __attribute__((noinline)) uint64_t tier1_select_test_variadic_callee(uint64_t x)
{
    return x * 3 + 7;
}

// tier1_select_test_variadic_function's result for its incoming frame: the six general argument registers (`integers`,
// n's rdi first; for shape 3 the second's place takes its callee's result of the first), the first two stack arguments
// past them (`stacked`) and, for shapes 1 and 2, xmm0's low eightbyte.
static uint64_t tier1_select_test_variadic_oracle(uint32_t shape, const uint64_t* integers, const uint64_t* stacked, uint64_t vector)
{
    uint64_t h = integers[0];
    for (uint32_t k = 1; k < 6; k += 1)
    {
        h = h * 31 + (shape == 3 && k == 1 ? tier1_select_test_variadic_callee(integers[0]) : integers[k]);
    }
    h = h * 31 + stacked[0];
    h = h * 31 + stacked[1];
    return shape == 1 || shape == 2 ? h * 31 + vector : h;
}

// The variadic definition's plan (#789): the overflow area's address a value of its own, its lea
// (TIER1_RULE_STACK_ADDRESS), never folded into a memory operand, whose base is the frame's; the same plan without the
// verification; and the uniform-register consumer, which has no frame to save the argument registers in, refusing it.
// With its own ABI records (#789), its parameter's in rdi, it selects; with a record of a shape selection doesn't take, it
// is refused whole.
// A chained indirect call (#148) built as IR directly (#1411's review): its callee and its chain parameters, the call's
// ABI record of the chain in r10. Selection takes it, through rax, but refuses it variadic, whose al would overwrite rax
// before the call (tier1_select_call_supported), as the typed stream's adapter does.
static void tier1_select_test_chained_variadic(Tier1SelectTest* test)
{
    Arena input = arena_reserve(1u << 20);
    Arena output = arena_reserve(8u << 20);
    Arena scratch = arena_reserve(8u << 20);
    const IrSizes sizes = {
        .instruction_count = 4,
        .block_count = 1,
        .call_count = 1,
        .call_type_count = 1,
        .extra_count = 1,
        .parameter_count = 2,
        .abi_call_count = 1,
        .passed_count = 1,
    };
    for (uint32_t variadic = 0; variadic < 2; variadic += 1)
    {
        IrFunction function;
        const bool created = ir_create(&input, &sizes, &function) == IR_OK;
        if (created)
        {
            function.result_type = IR_I64;
            function.block_offsets[1] = 4;
            function.parameter_types[0] = IR_PTR;
            function.parameter_types[1] = IR_I64;
            function.extra[0] = 1;
            function.call_types[0] = IR_I64;
            function.passed[0] = (IrPassed){ .location = { .registers = { BUSTER_ABI_R10, BUSTER_ABI_REGISTER_NONE }, .kind = BUSTER_ABI_LOCATION_REGISTERS } };
            function.abi_calls[0] = (IrAbiCall){ .call = { .stack_alignment_log2 = BUSTER_ABI_STACK_ALIGNMENT_LOG2,
                                                           .result = { .kind = BUSTER_ABI_RESULT_REGISTERS, .registers = { BUSTER_ABI_RAX, BUSTER_ABI_REGISTER_NONE } } } };
            function.calls[0] = (IrCall){ .argument_count = 1, .parameter_count = 1, .result_type = IR_I64, .variadic = variadic != 0, .abi = 1 };
            uint32_t next = 0;
            const uint32_t callee = tier1_select_test_append(&function, &next, IR_PARAM, IR_PTR, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
            tier1_select_test_append(&function, &next, IR_PARAM, IR_I64, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
            const uint32_t called = tier1_select_test_append(&function, &next, IR_CALL_INDIRECT, IR_I64, callee, 0, BUSTER_IR_NONE);
            tier1_select_test_append(&function, &next, IR_RET, IR_VOID, called, BUSTER_IR_NONE, BUSTER_IR_NONE);
        }
        tier1_select_test_expect(test, created && ir_verify(&function, &scratch, 0).error == IR_OK, "the chained indirect call's fixture is valid IR");
        const bool supported = created && tier1_select_call_supported(&function, 2);
        tier1_select_test_expect(test, supported == (variadic == 0),
                                 variadic == 0 ? "a chained indirect call selects, through rax" : "a chained indirect variadic call is refused, its al rax's");
        Tier1SelectPlan plan;
        uint32_t failed = 0;
        const Tier1SelectError planned = created ? tier1_select_plan(&function, 0, &output, &scratch, &plan, &failed) : TIER1_SELECT_ERROR_UNSUPPORTED;
        tier1_select_test_expect(test, (planned == TIER1_SELECT_OK) == (variadic == 0),
                                 variadic == 0 ? "a chained indirect call's function plans" : "a chained indirect variadic call's function is refused whole");
        arena_pop_to(&input, 0);
        arena_pop_to(&output, 0);
        arena_pop_to(&scratch, 0);
    }
    arena_release(&input);
    arena_release(&output);
    arena_release(&scratch);
}

static void tier1_select_test_variadic(Tier1SelectTest* test)
{
    Arena input = arena_reserve(1u << 20);
    Arena output = arena_reserve(8u << 20);
    Arena scratch = arena_reserve(8u << 20);
    for (uint32_t shape = 0; shape < BUSTER_TIER1_SELECT_TEST_VARIADIC_SHAPES; shape += 1)
    {
        IrFunction function;
        const bool created = tier1_select_test_variadic_function(&input, shape, false, &function);
        tier1_select_test_expect(test, created && ir_verify(&function, &scratch, 0).error == IR_OK, "the variadic definition's fixture is valid IR");
        const uint64_t scratch_mark = scratch.length;
        if (created)
        {
            Tier1SelectPlan plan;
            uint32_t failed = 0;
            const bool planned = tier1_select_plan(&function, 0, &output, &scratch, &plan, &failed) == TIER1_SELECT_OK && scratch.length == scratch_mark;
            tier1_select_test_expect(test, planned, "a variadic definition selects");
            bool folded = false;
            for (uint32_t node = 0; planned && node < function.instruction_count; node += 1)
            {
                folded |= !plan.covered[node] && plan.patterns[node].stack_object == 1;
            }
            tier1_select_test_expect(test, planned && plan.patterns[2].rule == TIER1_RULE_STACK_ADDRESS && plan.patterns[2].immediate == 1 && !plan.covered[2] && !folded,
                                     "the overflow area's address is a lea of its own, in no memory operand");
            tier1_select_test_expect(test, planned && tier1_select_test_plan_again(&function, 0, &plan, false, &output, &scratch), "the variadic definition's plan without verification is the same");
            Tier1SelectCode code;
            const uint64_t mark = output.length;
            tier1_select_test_expect(test, planned && tier1_select_emit(&plan, (const uint8_t[40]){ 0 }, test->allowed, &output, &code, &failed) == TIER1_SELECT_ERROR_UNSUPPORTED && output.length == mark,
                                     "the uniform-register consumer refuses a variadic definition");
        }
        IrFunction recorded;
        if (shape == 0 && tier1_select_test_variadic_function(&input, shape, true, &recorded))
        {
            // Its own ABI records (#789): its parameter's, in rdi as the convention puts it, which selection takes; then a
            // record of each shape it doesn't take, each refusing the function whole: a part in a stack slot (SPLIT), a high
            // eightbyte alone, a register no argument takes, and a result LLVM returns through a hidden pointer that clang
            // doesn't count (DEMOTED).
            Tier1SelectPlan plan;
            uint32_t failed = 0;
            tier1_select_test_expect(test, ir_verify(&recorded, &scratch, 0).error == IR_OK && tier1_select_plan(&recorded, 0, &output, &scratch, &plan, &failed) == TIER1_SELECT_OK,
                                     "a function with its own ABI records of shapes selection takes selects");
            arena_pop_to(&output, 0);
            const IrPassed taken = recorded.passed[0];
            for (uint32_t refused = 0; refused < 4; refused += 1)
            {
                recorded.passed[0] = taken;
                recorded.result_abi = (AbiReturn){ 0 };
                recorded.passed[0].location.kind = refused == 0 ? BUSTER_ABI_LOCATION_SPLIT : taken.location.kind;
                recorded.passed[0].location.flags = refused == 1 ? BUSTER_ABI_FLAG_HIGH : taken.location.flags;
                recorded.passed[0].location.registers[0] = refused == 2 ? BUSTER_ABI_R10 : taken.location.registers[0];
                recorded.result_abi.flags = refused == 3 ? BUSTER_ABI_FLAG_DEMOTED : 0;
                const uint64_t mark = output.length;
                tier1_select_test_expect(test, tier1_select_plan(&recorded, 0, &output, &scratch, &plan, &failed) == TIER1_SELECT_ERROR_UNSUPPORTED && output.length == mark,
                                         "a function with an ABI record of a shape selection doesn't take is refused whole");
            }
            recorded.passed[0] = taken;
        }
        arena_pop_to(&output, 0);
        arena_pop_to(&input, 0);
    }
    arena_release(&input);
    arena_release(&output);
    arena_release(&scratch);
}

// #989's review: a node's sequence at its room and past it, in the selector's emitter. Each node of s = a + b, then
// s < b (unsigned) ? s ^ a : s - b, its branch's comparison folded, takes no-ops before its records
// (Tier1SelectPattern.nops) up to its room: the function emits, with that many more records, and runs as before. One
// more fails the function at the node, as an invalid one, with its output released and its result left as it was.
static void tier1_select_test_overlong(Tier1SelectTest* test)
{
    Arena input = arena_reserve(1u << 20);
    Arena output = arena_reserve(8u << 20);
    Arena scratch = arena_reserve(8u << 20);
    uint64_t random = UINT64_C(0x2f6b1d0c9e8a7354);
    const IrSizes sizes =
    {
        .instruction_count = 9,
        .block_count = 3,
        .parameter_count = 2,
    };
    IrFunction function;
    const bool created = ir_create(&input, &sizes, &function) == IR_OK;
    tier1_select_test_expect(test, created, "create overlong fixture");
    Tier1SelectPlan plans[2];
    if (created)
    {
        function.result_type = IR_I64;
        function.parameter_types[0] = IR_I64;
        function.parameter_types[1] = IR_I64;
        function.block_offsets[1] = 5;
        function.block_offsets[2] = 7;
        function.block_offsets[3] = 9;
        tier1_select_test_node(&function, 0, IR_PARAM, IR_I64, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_select_test_node(&function, 1, IR_PARAM, IR_I64, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_select_test_node(&function, 2, IR_ADD, IR_I64, 0, 1, BUSTER_IR_NONE);
        tier1_select_test_node(&function, 3, IR_ICMP, IR_I1, 2, 1, IR_ULT);
        tier1_select_test_node(&function, 4, IR_CBR, IR_VOID, 3, 1, 2);
        tier1_select_test_node(&function, 5, IR_XOR, IR_I64, 2, 0, BUSTER_IR_NONE);
        tier1_select_test_node(&function, 6, IR_RET, IR_VOID, 5, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_select_test_node(&function, 7, IR_SUB, IR_I64, 2, 1, BUSTER_IR_NONE);
        tier1_select_test_node(&function, 8, IR_RET, IR_VOID, 7, BUSTER_IR_NONE, BUSTER_IR_NONE);
    }
    // The blocks' uses of block 0's values need its dominance.
    IrCfg cfg = { 0 };
    Dominators dominators = { 0 };
    bool planned = created && ir_build_cfg(&function, &output, &scratch, &cfg) == IR_OK;
    if (planned)
    {
        const DominatorCfg graph =
        {
            .block_count = cfg.block_count,
            .edge_count = cfg.edge_count,
            .entry = 0,
            .successor_offsets = cfg.successor_offsets,
            .successors = cfg.successors,
            .predecessor_offsets = cfg.predecessor_offsets,
            .predecessors = cfg.predecessors,
        };
        DominatorOptions options = dominators_options();
        options.outputs = 0;
        planned = dominators_analyze(&output, &scratch, &graph, options, &dominators) == DOMINATOR_OK;
    }
    const IrDominance dominance = planned ? (IrDominance){ .enter = dominators.preorder, .leave = dominators.subtree_end, .block_count = dominators.block_count } : (IrDominance){ 0 };
    uint32_t failed_node = 0;
    planned = planned && tier1_select_plan(&function, &dominance, &output, &scratch, &plans[0], &failed_node) == TIER1_SELECT_OK;
    tier1_select_test_expect(test, planned, "overlong fixture selects");
    if (planned)
    {
        tier1_select_test_expect(test, plans[0].patterns[4].rule == TIER1_RULE_BRANCH_COMPARE && plans[0].covered[3], "the overlong fixture's branch takes its comparison");
        uint8_t registers[16];
        memset(registers, X86_REGISTER_RAX, sizeof(registers));
        registers[0] = X86_REGISTER_RDI;
        registers[1] = X86_REGISTER_RSI;
        registers[2] = X86_REGISTER_R8;
        registers[5] = X86_REGISTER_RCX;
        registers[7] = X86_REGISTER_RDX;
        Tier1SelectPlan* plan = &plans[0];
        Tier1SelectCode base = { 0 };
        uint32_t failed = 0;
        const bool based = tier1_select_emit(plan, registers, test->allowed, &output, &base, &failed) == TIER1_SELECT_OK;
        tier1_select_test_expect(test, based, "the overlong fixture emits");
        for (uint32_t node = 0; based && node < function.instruction_count; node += 1)
        {
            const Tier1SelectHoles holes = tier1_select_holes(plan, registers, node);
            const uint32_t own = plan->covered[node] ? BUSTER_TIER1_SELECT_RECORDS_PER_NODE : tier1_select_expand(&holes).count;
            for (uint32_t past = 0; own < BUSTER_TIER1_SELECT_RECORDS_PER_NODE && past < 2; past += 1)
            {
                plan->patterns[node].nops = (uint8_t)(BUSTER_TIER1_SELECT_RECORDS_PER_NODE - own + past);
                const uint64_t mark = output.length;
                Tier1SelectCode code;
                memset(&code, 0xa5, sizeof(code));
                Tier1SelectCode before;
                memcpy(&before, &code, sizeof(code));
                failed = 0;
                const Tier1SelectError error = tier1_select_emit(plan, registers, test->allowed, &output, &code, &failed);
                if (past == 0)
                {
                    tier1_select_test_expect(test, error == TIER1_SELECT_OK && code.count == base.count + plan->patterns[node].nops, "a node's no-ops up to its room are its records");
                    arena_pop_to(&output, mark);
                    if (tier1_select_test_walk_load(test, plan, registers, &output))
                    {
                        for (uint32_t sample = 0; sample < 16; sample += 1)
                        {
                            const uint64_t a = sample < 4 ? UINT64_MAX >> sample : tier1_select_test_random(&random);
                            const uint64_t b = sample < 2 ? sample : tier1_select_test_random(&random);
                            const uint64_t s = a + b;
                            tier1_select_test_expect(test, tier1_select_test_call(test, a, b, 0) == (s < b ? s ^ a : s - b), "a node's sequence at its room runs");
                        }
                    }
                }
                else
                {
                    tier1_select_test_expect(test, error == TIER1_SELECT_ERROR_INVALID && failed == node && output.length == mark && memcmp(&code, &before, sizeof(code)) == 0,
                                             "a node's sequence past its room fails the function at the node, its output released and its result kept");
                }
                arena_pop_to(&output, mark);
            }
            plan->patterns[node].nops = 0;
        }
    }
    arena_release(&scratch);
    arena_release(&output);
    arena_release(&input);
}

// An index fixture's index: i op c of a 64-bit i and a constant c, with `left` c op i, or with `narrow` a 32-bit i
// plus c before its sign extension.
typedef struct Tier1SelectTestIndex Tier1SelectTestIndex;
struct Tier1SelectTestIndex
{
    int64_t constant;
    uint8_t op;
    bool left;
    bool narrow;
};

// c on either side of an addition, and subtracted; a 32-bit addition before its extension; a scaled constant past 32
// bits; and #989's review's: negative constants in each place, the displacement's lower bound (8 + c, or 8 - c, exactly
// INT32_MIN at scale 1, and one past it) and a constant on the left of a subtraction, which the walk doesn't peel.
static const Tier1SelectTestIndex tier1_select_test_indices[] =
{
    { .constant = 3, .op = IR_ADD },
    { .constant = 3, .op = IR_ADD, .left = true },
    { .constant = 3, .op = IR_SUB },
    { .constant = 3, .op = IR_ADD, .narrow = true },
    { .constant = INT64_C(1) << 31, .op = IR_ADD },
    { .constant = -3, .op = IR_ADD },
    { .constant = -3, .op = IR_ADD, .left = true },
    { .constant = -3, .op = IR_SUB },
    { .constant = (int64_t)INT32_MIN - 8, .op = IR_ADD },
    { .constant = (int64_t)INT32_MIN - 9, .op = IR_ADD },
    { .constant = (INT64_C(1) << 31) + 8, .op = IR_SUB },
    { .constant = (INT64_C(1) << 31) + 9, .op = IR_SUB },
    { .constant = 3, .op = IR_SUB, .left = true },
};

// #977's review: constants added to an index. `p + (i + c) * s + k` of a 64-bit i is one memory operand,
// p + i * s + (k + c * s), for loads, stores and pointers, while k + c * s fits 32 bits: c on either side of an
// addition, or subtracted. A 32-bit index added before its sign extension keeps its addition, as does a subtraction
// from c. Each runs as the IR says on indices 0 to 3, which stay in the memory (with a constant past 8, the indices it
// takes the index from: 2^31 below them for 2^31), and the pointer, which nothing accesses, also on indices whose
// additions wrap: at 32 bits before the extension (INT32_MAX + 3), and at 64 (#989's review).
static void tier1_select_test_index_walk(Tier1SelectTest* test, const Tier1SelectTestIndex* form, uint32_t shape, uint32_t scale, Arena* input, Arena* output, Arena* scratch, uint64_t* random)
{
    const bool narrow = form->narrow;
    const uint32_t index = narrow ? 6 : 4;
    const uint32_t address = index + 1;
    const uint32_t count = shape == 1 ? address + 4 : address + 3;
    const int64_t constant = form->constant;
    const int64_t offset = 8;
    const IrSizes sizes =
    {
        .instruction_count = count,
        .block_count = 1,
        .constant_count = 1,
        .address_count = 1,
        .parameter_count = 2,
    };
    IrFunction function;
    const bool created = ir_create(input, &sizes, &function) == IR_OK;
    tier1_select_test_expect(test, created, "create index fixture");
    Tier1SelectPlan plans[2];
    if (created)
    {
        function.result_type = IR_I64;
        function.block_offsets[1] = count;
        function.parameter_types[0] = IR_I64;
        function.parameter_types[1] = IR_I64;
        function.constants[0].low = narrow ? (uint32_t)constant : (uint64_t)constant;
        function.addresses[0] = (IrAddress){ .offset = offset, .scale = (uint8_t)scale };
        tier1_select_test_node(&function, 0, IR_PARAM, IR_I64, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_select_test_node(&function, 1, IR_PARAM, IR_I64, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_select_test_node(&function, 2, IR_INTTOPTR, IR_PTR, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        if (narrow)
        {
            tier1_select_test_node(&function, 3, IR_CONST, IR_I32, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
            tier1_select_test_node(&function, 4, IR_TRUNC, IR_I32, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
            tier1_select_test_node(&function, 5, form->op, IR_I32, 4, 3, BUSTER_IR_NONE);
            tier1_select_test_node(&function, 6, IR_SEXT, IR_I64, 5, BUSTER_IR_NONE, BUSTER_IR_NONE);
        }
        else
        {
            tier1_select_test_node(&function, 3, IR_CONST, IR_I64, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
            tier1_select_test_node(&function, 4, form->op, IR_I64, form->left ? 3 : 1, form->left ? 1 : 3, BUSTER_IR_NONE);
        }
        tier1_select_test_node(&function, address, IR_ADDRESS, IR_PTR, 2, index, 0);
        if (shape == 0)
        {
            tier1_select_test_node(&function, address + 1, IR_LOAD, IR_I64, address, BUSTER_IR_NONE, BUSTER_IR_NONE);
            tier1_select_test_node(&function, address + 2, IR_RET, IR_VOID, address + 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
        }
        else if (shape == 1)
        {
            tier1_select_test_node(&function, address + 1, IR_COPY, IR_I64, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
            tier1_select_test_node(&function, address + 2, IR_STORE, IR_VOID, address, address + 1, BUSTER_IR_NONE);
            tier1_select_test_node(&function, address + 3, IR_RET, IR_VOID, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        }
        else
        {
            tier1_select_test_node(&function, address + 1, IR_PTRTOINT, IR_I64, address, BUSTER_IR_NONE, BUSTER_IR_NONE);
            tier1_select_test_node(&function, address + 2, IR_RET, IR_VOID, address + 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
        }
    }
    const uint32_t root = shape == 1 ? address + 2 : address + 1;
    if (created && tier1_select_test_walk_plans(test, &function, 0, output, scratch, plans, "index fixture selects") == 1)
    {
        const Tier1SelectPattern* pattern = &plans[0].patterns[root];
        // What c adds to the index, unless it is subtracted from: its displacement fits 32 bits or the walk stops.
        const bool additive = !narrow && !(form->op == IR_SUB && form->left);
        const int64_t addition = form->op == IR_SUB ? -constant : constant;
        const int64_t sum = offset + addition * (int64_t)scale;
        const bool folded = additive && sum >= INT32_MIN && sum <= INT32_MAX;
        const int64_t displacement = folded ? sum : offset;
        const uint8_t rule = shape == 0 ? TIER1_RULE_LOAD_ADDRESS : shape == 1 ? TIER1_RULE_STORE_ADDRESS : TIER1_RULE_ADDRESS;
        tier1_select_test_expect(test, pattern->rule == rule && pattern->values[0] == 0 && pattern->values[1] == (folded ? 1u : index) && pattern->displacement == displacement &&
                                           pattern->scale == tier1_select_log2(scale) && plans[0].covered[2] && plans[0].covered[address] && plans[0].covered[4] == folded,
                                 "a 64-bit index's added or subtracted constants join the displacement, scaled, while it fits 32 bits; a 32-bit addition before its extension and a subtraction from a constant stay");
        // A constant past 8 takes the inputs from the indices 0 to 3 that stay in the memory.
        const uint64_t far = additive && (addition < -8 || addition > 8) ? (uint64_t)addition : 0;
        uint8_t registers[16];
        memset(registers, X86_REGISTER_RAX, sizeof(registers));
        registers[0] = X86_REGISTER_RDI;
        registers[1] = X86_REGISTER_RSI;
        registers[index] = X86_REGISTER_R8;
        registers[5] = narrow ? X86_REGISTER_R9 : registers[5];
        registers[4] = narrow ? X86_REGISTER_R10 : registers[4];
        registers[address + 1] = shape == 1 ? X86_REGISTER_RCX : X86_REGISTER_RAX;
        const uint64_t wraps[] = { INT32_MAX, INT32_MAX - 2, UINT32_MAX, UINT64_C(0xffffffff7fffffff), UINT64_MAX, INT64_MAX, UINT64_C(1) << 63 };
        const uint32_t inputs = shape == 2 ? 4 + BUSTER_ARRAY_LENGTH(wraps) : 4;
        const uint64_t mark = output->length;
        if (tier1_select_test_walk_load(test, &plans[0], registers, output))
        {
            for (uint32_t input = 0; input < inputs; input += 1)
            {
                const uint64_t i = input < 4 ? input - far : wraps[input - 4];
                uint64_t memory[64];
                uint64_t expected_memory[64];
                for (uint32_t word = 0; word < BUSTER_ARRAY_LENGTH(memory); word += 1)
                {
                    memory[word] = tier1_select_test_random(random);
                }
                memcpy(expected_memory, memory, sizeof(memory));
                // p in the middle of the memory, so that a subtracted constant stays inside it.
                const uint64_t p = (uintptr_t)(memory + 32);
                const uint64_t expected_p = (uintptr_t)(expected_memory + 32);
                const uint64_t expected = tier1_select_test_interpret(&function, expected_p, i, 0);
                const uint64_t actual = tier1_select_test_call(test, p, i, 0);
                const bool same = shape == 0 ? actual == expected : actual - p == expected - expected_p;
                tier1_select_test_expect(test, same && (shape != 1 || memcmp(memory, expected_memory, sizeof(memory)) == 0), "an index's folded constants access the original address");
            }
        }
        arena_pop_to(output, mark);
    }
    arena_pop_to(output, 0);
    arena_pop_to(input, 0);
}

// A constant index (#141): `p + c * s + k` with c a constant node. Where c * s + k fits 32 bits, the address is one
// displacement, folded into its user; where it doesn't (`p[1ull << 30]`), the address is its own lea, the constant in a
// register as its index and k its displacement, which no user folds. An offset k past 32 bits
// is refused. Each runs natively as the IR says, as a load, a store and a pointer, with p placed so that the
// address lands in the memory.
static const int64_t tier1_select_test_constant_indices[] = {
    3, -3, INT32_MAX - 8, INT32_MAX - 7, INT64_C(1) << 31, (int64_t)INT32_MIN - 8, (int64_t)INT32_MIN - 9, INT64_C(1) << 40, -(INT64_C(1) << 40), (INT64_C(1) << 60) + 5,
};

static void tier1_select_test_constant_index(Tier1SelectTest* test, int64_t constant, int64_t offset, uint32_t shape, uint32_t scale, Arena* input, Arena* output, Arena* scratch, uint64_t* random)
{
    const uint32_t address = 4;
    const uint32_t count = shape == 1 ? 8 : 7;
    const IrSizes sizes =
    {
        .instruction_count = count,
        .block_count = 1,
        .constant_count = 1,
        .address_count = 1,
        .parameter_count = 2,
    };
    IrFunction function;
    const bool created = ir_create(input, &sizes, &function) == IR_OK;
    tier1_select_test_expect(test, created, "create constant index fixture");
    if (created)
    {
        function.result_type = IR_I64;
        function.block_offsets[1] = count;
        function.parameter_types[0] = IR_I64;
        function.parameter_types[1] = IR_I64;
        function.constants[0].low = (uint64_t)constant;
        function.addresses[0] = (IrAddress){ .offset = offset, .scale = (uint8_t)scale };
        tier1_select_test_node(&function, 0, IR_PARAM, IR_I64, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_select_test_node(&function, 1, IR_PARAM, IR_I64, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_select_test_node(&function, 2, IR_INTTOPTR, IR_PTR, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_select_test_node(&function, 3, IR_CONST, IR_I64, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_select_test_node(&function, address, IR_ADDRESS, IR_PTR, 2, 3, 0);
        if (shape == 0)
        {
            tier1_select_test_node(&function, 5, IR_LOAD, IR_I64, address, BUSTER_IR_NONE, BUSTER_IR_NONE);
            tier1_select_test_node(&function, 6, IR_RET, IR_VOID, 5, BUSTER_IR_NONE, BUSTER_IR_NONE);
        }
        else if (shape == 1)
        {
            tier1_select_test_node(&function, 5, IR_COPY, IR_I64, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
            tier1_select_test_node(&function, 6, IR_STORE, IR_VOID, address, 5, BUSTER_IR_NONE);
            tier1_select_test_node(&function, 7, IR_RET, IR_VOID, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        }
        else
        {
            tier1_select_test_node(&function, 5, IR_PTRTOINT, IR_I64, address, BUSTER_IR_NONE, BUSTER_IR_NONE);
            tier1_select_test_node(&function, 6, IR_RET, IR_VOID, 5, BUSTER_IR_NONE, BUSTER_IR_NONE);
        }
    }
    // The address's constant part, wrapping as the IR's 64-bit arithmetic does, and whether it fits a displacement.
    const uint64_t term = (uint64_t)constant * scale + (uint64_t)offset;
    int64_t product = 0;
    int64_t sum = 0;
    const bool fits = !__builtin_mul_overflow(constant, (int64_t)scale, &product) && !__builtin_add_overflow(product, offset, &sum) && sum == (int64_t)(int32_t)sum;
    const bool offset_fits = offset == (int64_t)(int32_t)offset;
    Tier1SelectPlan plans[2];
    if (created && !fits && !offset_fits)
    {
        uint32_t failed = 0;
        const Tier1SelectError error = tier1_select_plan(&function, 0, output, scratch, &plans[0], &failed);
        arena_pop_to(output, 0);
        tier1_select_test_expect(test, error != TIER1_SELECT_OK, "an address whose offset doesn't fit 32 bits beside a constant index is refused");
    }
    else if (created && tier1_select_test_walk_plans(test, &function, 0, output, scratch, plans, "constant index fixture selects") == 1)
    {
        const Tier1SelectPattern* own = &plans[0].patterns[address];
        tier1_select_test_expect(test, fits || (!plans[0].covered[address] && own->rule == TIER1_RULE_ADDRESS && own->values[0] == 2 && own->values[1] == 3 && own->displacement == (int32_t)offset &&
                                                own->scale == tier1_select_log2(scale) && !plans[0].covered[3]),
                                 "a constant index past a displacement's 32 bits is its own lea's register index");
        uint8_t registers[16];
        memset(registers, X86_REGISTER_RAX, sizeof(registers));
        registers[0] = X86_REGISTER_RDI;
        registers[1] = X86_REGISTER_RSI;
        registers[2] = X86_REGISTER_R9;
        registers[3] = X86_REGISTER_R8;
        registers[address] = X86_REGISTER_R10;
        registers[5] = shape == 1 ? X86_REGISTER_RCX : X86_REGISTER_RAX;
        const uint64_t mark = output->length;
        if (tier1_select_test_walk_load(test, &plans[0], registers, output))
        {
            uint64_t memory[64];
            uint64_t expected_memory[64];
            for (uint32_t word = 0; word < BUSTER_ARRAY_LENGTH(memory); word += 1)
            {
                memory[word] = tier1_select_test_random(random);
            }
            memcpy(expected_memory, memory, sizeof(memory));
            // p so far below or above the memory that the address lands at its word 32.
            const uint64_t p = (uintptr_t)(memory + 32) - term;
            const uint64_t expected_p = (uintptr_t)(expected_memory + 32) - term;
            const uint64_t value = tier1_select_test_random(random);
            const uint64_t expected = tier1_select_test_interpret(&function, expected_p, value, 0);
            const uint64_t actual = tier1_select_test_call(test, p, value, 0);
            const bool same = shape == 0 ? actual == expected : shape == 2 ? actual - p == expected - expected_p : memcmp(memory, expected_memory, sizeof(memory)) == 0;
            tier1_select_test_expect(test, same, "a constant index accesses the address the IR computes");
        }
        arena_pop_to(output, mark);
    }
    arena_pop_to(output, 0);
    arena_pop_to(input, 0);
}

// Exercise the selector through the extended truth result, including register aliases and an
// intervening store. Only equality with zero may use TEST's ZF; a shared AND still needs its value.
static void tier1_select_test_bitmasks(Tier1SelectTest* test, Arena* input, Arena* output, Arena* scratch)
{
    const uint64_t masks[] = { 0x80, 0x1234, UINT32_C(0x80000000), UINT64_C(0xffffffff80000000), UINT64_C(1) << 50 };
    uint64_t random = UINT64_C(0x5cae78f405fd1209);
    for (uint32_t width = 4; width <= 8; width += 4)
    {
        const uint8_t type = width == 4 ? IR_I32 : IR_I64;
        for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(masks); i += 1)
        {
            const uint64_t mask = width == 4 ? (uint32_t)masks[i] : masks[i];
            for (uint32_t shape = 0; shape < 7; shape += 1)
            {
                const bool memory = shape >= 3;
                const bool shared = shape == 1;
                const bool store = shape == 4;
                const uint8_t predicate = shape == 2 ? IR_LT : (shape & 1) != 0 ? IR_EQ : IR_NE;
                const IrSizes sizes = { .instruction_count = 10, .block_count = 1, .constant_count = 2, .parameter_count = 1 };
                IrFunction f;
                const bool created = ir_create(input, &sizes, &f) == IR_OK;
                tier1_select_test_expect(test, created, "create bitmask comparison");
                if (created)
                {
                    f.parameter_types[0] = memory ? IR_PTR : type;
                    f.result_type = type;
                    f.constants[0].low = mask;
                    f.constants[1].low = 0;
                    f.block_offsets[1] = 10;
                    tier1_select_test_node(&f, 0, IR_PARAM, f.parameter_types[0], 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
                    tier1_select_test_node(&f, 1, IR_CONST, type, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
                    tier1_select_test_node(&f, 2, memory ? IR_LOAD : IR_COPY, type, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
                    f.flags[2] = shape == 5 ? BUSTER_IR_VOLATILE : shape == 6 ? BUSTER_IR_ATOMIC : 0;
                    f.alignment_log2[2] = memory ? (width == 4 ? 2 : 3) : 0;
                    tier1_select_test_node(&f, 3, IR_AND, type, (i & 1) ? 1 : 2, (i & 1) ? 2 : 1, BUSTER_IR_NONE);
                    tier1_select_test_node(&f, 4, store ? IR_STORE : IR_CONST, store ? IR_VOID : type, store ? 0 : 1, store ? 1 : BUSTER_IR_NONE, BUSTER_IR_NONE);
                    tier1_select_test_node(&f, 5, IR_CONST, type, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
                    tier1_select_test_node(&f, 6, IR_ICMP, IR_I1, 3, 5, predicate);
                    tier1_select_test_node(&f, 7, IR_ZEXT, type, 6, BUSTER_IR_NONE, BUSTER_IR_NONE);
                    tier1_select_test_node(&f, 8, shared ? IR_XOR : IR_COPY, type, 7, shared ? 3 : BUSTER_IR_NONE, BUSTER_IR_NONE);
                    tier1_select_test_node(&f, 9, IR_RET, IR_VOID, 8, BUSTER_IR_NONE, BUSTER_IR_NONE);
                    Tier1SelectPlan plan;
                    uint32_t failed = 0;
                    const bool planned = tier1_select_plan(&f, 0, output, scratch, &plan, &failed) == TIER1_SELECT_OK;
                    tier1_select_test_expect(test, planned, "plan bitmask comparison");
                    if (planned)
                    {
                        const Tier1SelectPattern* pattern = &plan.patterns[plan.covered[6] ? 7 : 6];
                        const bool testable = !shared && predicate <= IR_NE && (mask <= UINT32_MAX || mask == (uint64_t)(int64_t)(int32_t)mask);
                        const bool folded_load = testable && shape == 3 && (width == 4 || mask == (uint64_t)(int64_t)(int32_t)mask);
                        tier1_select_test_expect(test, (pattern->operation == X86_OPERATION_TEST) == testable && pattern->compare_memory == folded_load,
                                                 "bitmask comparison keeps the required value and exact-width memory access");
                        const uint8_t registers[] = { X86_REGISTER_RDI, X86_REGISTER_RCX, X86_REGISTER_RAX, X86_REGISTER_R8, X86_REGISTER_R10,
                                                      X86_REGISTER_R9, X86_REGISTER_RAX, X86_REGISTER_RAX, X86_REGISTER_RAX, X86_REGISTER_RAX };
                        if (tier1_select_test_walk_load(test, &plan, registers, output))
                        {
                            for (uint32_t n = 0; n < 12; n += 1)
                            {
                                uint64_t value = n == 0 ? 0 : n == 1 ? mask : n == 2 ? ~mask : tier1_select_test_random(&random);
                                value = width == 4 ? (uint32_t)value : value;
                                const uint64_t masked = value & mask;
                                const bool truth = predicate == IR_EQ ? masked == 0 : predicate == IR_NE ? masked != 0 : (masked >> (width * 8 - 1)) != 0;
                                const uint64_t expected = shared ? masked ^ truth : truth;
                                const uint64_t actual = tier1_select_test_call(test, memory ? (uintptr_t)&value : value, 0, 0);
                                tier1_select_test_expect(test, actual == expected && (!store || value == mask), "native bitmask predicate and store match C");
                            }
                        }
                    }
                }
                arena_pop_to(output, 0);
                arena_pop_to(input, 0);
            }
        }
    }
}

// #140's selection (#141's items): C's truth values through their zero extensions and `icmp ne/eq ..., 0` links back to
// the comparison they test, as the extension's setcc and the branch's jcc; loads, stores and pointers through the typed
// stream's conversions, nested addresses, constant indices and additions of constants, in one memory operand or lea; a
// frame object's address in its users' memory operands, at the object's offset plus the walked displacement (#982);
// divisions by powers of two as shifts, masks and the signed sequence; and divisions by other constants as
// multiplications by their reciprocals. The selected plan's emitted code runs natively
// against the independent interpreter (or, for a branch, the comparison itself).
// SQLite's ROTL reads an array element twice through independently formed addresses. Compare offsets,
// access flags and the intervening memory barrier before replacing the second load.
static void tier1_select_test_rotate_loads(Tier1SelectTest* test, Arena* input, Arena* output, Arena* scratch)
{
    for (uint32_t shape = 0; shape < 7; shape += 1)
    {
        const IrSizes sizes = { .instruction_count = 12, .block_count = 1, .constant_count = 2, .address_count = 2, .parameter_count = 1 };
        IrFunction f;
        const bool created = ir_create(input, &sizes, &f) == IR_OK;
        tier1_select_test_expect(test, created, "create rotate load fixture");
        if (created)
        {
            f.parameter_types[0] = IR_PTR;
            f.result_type = IR_I32;
            f.block_offsets[1] = 12;
            f.constants[0].low = 7;
            f.constants[1].low = 25;
            f.addresses[0].scale = f.addresses[1].scale = 1;
            f.addresses[0].offset = 4;
            f.addresses[1].offset = shape == 1 ? 8 : 4;
            tier1_select_test_node(&f, 0, IR_PARAM, IR_PTR, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
            tier1_select_test_node(&f, 1, IR_CONST, IR_I32, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
            tier1_select_test_node(&f, 2, IR_CONST, IR_I32, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
            tier1_select_test_node(&f, 3, IR_ADDRESS, IR_PTR, 0, BUSTER_IR_NONE, 0);
            tier1_select_test_node(&f, 4, IR_LOAD, IR_I32, 3, BUSTER_IR_NONE, BUSTER_IR_NONE);
            tier1_select_test_node(&f, 5, IR_SHL, IR_I32, 4, 1, BUSTER_IR_NONE);
            if (shape == 3)
            {
                tier1_select_test_node(&f, 6, IR_FENCE, IR_VOID, BUSTER_IR_FENCE_SEQ_CST, BUSTER_IR_NONE, BUSTER_IR_NONE);
            }
            else if (shape == 4)
            {
                tier1_select_test_node(&f, 6, IR_STORE, IR_VOID, 3, 1, BUSTER_IR_NONE);
            }
            else
            {
                tier1_select_test_node(&f, 6, IR_COPY, IR_I32, 2, BUSTER_IR_NONE, BUSTER_IR_NONE);
            }
            tier1_select_test_node(&f, 7, IR_ADDRESS, IR_PTR, 0, BUSTER_IR_NONE, 1);
            tier1_select_test_node(&f, 8, IR_LOAD, IR_I32, 7, BUSTER_IR_NONE, BUSTER_IR_NONE);
            tier1_select_test_node(&f, 9, IR_LSHR, IR_I32, 8, 2, BUSTER_IR_NONE);
            tier1_select_test_node(&f, 10, IR_OR, IR_I32, 9, 5, BUSTER_IR_NONE);
            tier1_select_test_node(&f, 11, IR_RET, IR_VOID, 10, BUSTER_IR_NONE, BUSTER_IR_NONE);
            f.flags[4] = shape == 2 ? BUSTER_IR_VOLATILE : 0;
            f.flags[8] = shape == 5 ? BUSTER_IR_VOLATILE : shape == 6 ? BUSTER_IR_ATOMIC : 0;
            f.alignment_log2[8] = 2;
            Tier1SelectPlan plan;
            uint32_t failed = 0;
            const bool planned = tier1_select_plan(&f, 0, output, scratch, &plan, &failed) == TIER1_SELECT_OK;
            tier1_select_test_expect(test, planned, "rotate load fixture selects");
            if (planned)
            {
                tier1_select_test_expect(test, shape == 0 ? plan.patterns[10].operation == X86_OPERATION_ROL && plan.patterns[10].values[0] == 4 && plan.covered[8] :
                                                            plan.patterns[10].operation == X86_OPERATION_OR && !plan.covered[8],
                                         "only identical ordinary loads with no intervening barrier fold");
            }
        }
        arena_pop_to(output, 0);
        arena_pop_to(input, 0);
    }
}

// Check both orders, all nonzero counts, and near matches where folding would change a live value.
static void tier1_select_test_rotates(Tier1SelectTest* test, uint32_t width, Arena* input, Arena* output, Arena* scratch)
{
    const uint8_t type = width == 4 ? IR_I32 : IR_I64;
    const uint32_t bits = width * 8;
    const uint64_t mask = width == 4 ? UINT32_MAX : UINT64_MAX;
    uint64_t random = UINT64_C(0xb645bb553ac4298d);
    for (uint32_t count = 1; count < bits; count += 1)
    {
        for (uint32_t shape = 0; shape < 8; shape += 1)
        {
            const bool separate = shape == 4;
            const bool shared = shape == 5;
            const bool commuted = (shape & 1) != 0;
            const bool exclusive = (shape & 2) != 0;
            const uint32_t right_count = shape == 6 ? bits - count - 1 : bits - count;
            const uint32_t left_count = shape == 7 ? 0 : count;
            const IrSizes sizes = { .instruction_count = 9, .block_count = 1, .constant_count = 2, .parameter_count = 2 };
            IrFunction f;
            const bool created = ir_create(input, &sizes, &f) == IR_OK;
            tier1_select_test_expect(test, created, "create rotate fixture");
            if (created)
            {
                f.parameter_types[0] = type;
                f.parameter_types[1] = type;
                f.result_type = type;
                f.block_offsets[1] = 9;
                f.constants[0].low = left_count;
                f.constants[1].low = right_count;
                tier1_select_test_node(&f, 0, IR_PARAM, type, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
                tier1_select_test_node(&f, 1, IR_PARAM, type, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
                tier1_select_test_node(&f, 2, IR_CONST, type, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
                tier1_select_test_node(&f, 3, IR_CONST, type, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
                tier1_select_test_node(&f, 4, IR_SHL, type, 0, 2, BUSTER_IR_NONE);
                tier1_select_test_node(&f, 5, IR_LSHR, type, separate ? 1 : 0, 3, BUSTER_IR_NONE);
                tier1_select_test_node(&f, 6, exclusive ? IR_XOR : IR_OR, type, commuted ? 5 : 4, commuted ? 4 : 5, BUSTER_IR_NONE);
                tier1_select_test_node(&f, 7, shared ? IR_XOR : IR_COPY, type, 6, shared ? 4 : BUSTER_IR_NONE, BUSTER_IR_NONE);
                tier1_select_test_node(&f, 8, IR_RET, IR_VOID, 7, BUSTER_IR_NONE, BUSTER_IR_NONE);
                Tier1SelectPlan plan;
                uint32_t failed = 0;
                const bool planned = tier1_select_plan(&f, 0, output, scratch, &plan, &failed) == TIER1_SELECT_OK;
                tier1_select_test_expect(test, planned, "rotate fixture selects");
                if (planned)
                {
                    const Tier1SelectPattern* root = &plan.patterns[6];
                    const bool rotates = shape < 4;
                    const uint8_t operation = count <= bits - count ? X86_OPERATION_ROL : X86_OPERATION_ROR;
                    tier1_select_test_expect(test, rotates ? root->rule == TIER1_RULE_IMMEDIATE && root->operation == operation &&
                                                  root->values[0] == 0 && root->immediate == (count <= bits - count ? count : bits - count) &&
                                                  plan.covered[4] && plan.covered[5] : root->rule == TIER1_RULE_REGISTER,
                                             "only complementary, single-use shifts of one input select a rotate");
                    const uint8_t registers[] = { X86_REGISTER_RDI, X86_REGISTER_RSI, X86_REGISTER_R8, X86_REGISTER_R9, X86_REGISTER_R8,
                                                  X86_REGISTER_R9, X86_REGISTER_RAX, X86_REGISTER_RAX, X86_REGISTER_RAX };
                    if (tier1_select_test_walk_load(test, &plan, registers, output))
                    {
                        for (uint32_t sample = 0; sample < 8; sample += 1)
                        {
                            const uint64_t a = (sample == 0 ? 1 : sample == 1 ? UINT64_C(1) << (bits - 1) : tier1_select_test_random(&random)) & mask;
                            const uint64_t b = tier1_select_test_random(&random) & mask;
                            const uint64_t left = (a << left_count) & mask;
                            const uint64_t right = (separate ? b : a) >> right_count;
                            const uint64_t expected = (exclusive ? left ^ right : left | right) ^ (shared ? left : 0);
                            tier1_select_test_expect(test, tier1_select_test_call(test, a, b, 0) == expected, "native shift merge matches the two unsigned shifts");
                        }
                    }
                }
            }
            arena_pop_to(output, 0);
            arena_pop_to(input, 0);
        }
    }
}

static void tier1_select_test_walks(Tier1SelectTest* test)
{
    Arena input = arena_reserve(1u << 20);
    Arena output = arena_reserve(8u << 20);
    Arena scratch = arena_reserve(8u << 20);
    uint64_t random = UINT64_C(0x5b0a1e2d3c4f6071);
    tier1_select_test_bitmasks(test, &input, &output, &scratch);
    tier1_select_test_rotate_loads(test, &input, &output, &scratch);
    for (uint32_t width = 4; width <= 8; width += 4)
    {
        tier1_select_test_rotates(test, width, &input, &output, &scratch);
        for (uint32_t links = 0; links <= 3; links += 1)
        {
            for (uint32_t negations = 0; negations < (1u << links); negations += 1)
            {
                for (uint32_t predicate = 0; predicate < IR_PREDICATE_COUNT; predicate += 1)
                {
                    for (uint32_t form = 0; form < 12; form += 1)
                    {
                        tier1_select_test_truth_walk(test, width, (form & 1) != 0, links, negations, predicate, form >> 1, &input, &output, &scratch, &random);
                    }
                }
            }
        }
    }
    for (uint32_t variant = 0; variant < 4; variant += 1)
    {
        for (uint32_t shape = 0; shape < 6; shape += 1)
        {
            for (uint32_t width = 4; width <= 8; width += 4)
            {
                tier1_select_test_address_walk(test, variant, shape >= 3, shape % 3, width, &input, &output, &scratch, &random);
            }
        }
    }
    for (uint32_t shape = 0; shape < 3; shape += 1)
    {
        for (uint32_t variant = 0; variant < 8; variant += 1)
        {
            for (uint32_t width = 4; width <= 8; width += 4)
            {
                tier1_select_test_stack_walk(test, shape, variant, width, &input, &output, &scratch);
            }
        }
    }
    for (uint32_t form = 0; form < BUSTER_ARRAY_LENGTH(tier1_select_test_indices); form += 1)
    {
        for (uint32_t shape = 0; shape < 3; shape += 1)
        {
            for (uint32_t scale = 1; scale <= 8; scale *= 2)
            {
                tier1_select_test_index_walk(test, &tier1_select_test_indices[form], shape, scale, &input, &output, &scratch, &random);
            }
        }
    }
    for (uint32_t form = 0; form < BUSTER_ARRAY_LENGTH(tier1_select_test_constant_indices); form += 1)
    {
        for (uint32_t shape = 0; shape < 3; shape += 1)
        {
            for (uint32_t scale = 1; scale <= 8; scale *= 2)
            {
                tier1_select_test_constant_index(test, tier1_select_test_constant_indices[form], 8, shape, scale, &input, &output, &scratch, &random);
                tier1_select_test_constant_index(test, tier1_select_test_constant_indices[form], INT64_C(1) << 33, shape, scale, &input, &output, &scratch, &random);
            }
        }
    }
    tier1_select_test_shift_records(test, &random);
    tier1_select_test_divide_records(test, &random);
    const uint8_t divisions[] = { IR_UDIV, IR_UREM, IR_SDIV, IR_SREM };
    for (uint32_t operation = 0; operation < BUSTER_ARRAY_LENGTH(divisions); operation += 1)
    {
        for (uint32_t width = 4; width <= 8; width += 4)
        {
            for (uint32_t shift = 0; shift < width * 8; shift += 1)
            {
                tier1_select_test_division_walk(test, divisions[operation], width, shift, false, &input, &output, &scratch, &random);
                if ((divisions[operation] == IR_SDIV || divisions[operation] == IR_SREM) && shift < width * 8 - 1)
                {
                    tier1_select_test_division_walk(test, divisions[operation], width, shift, true, &input, &output, &scratch, &random);
                }
            }
        }
    }
    // Divisors by their reciprocals (#141): small ones (a multiplier of N bits, of N + 1, with a pre-shift for an even
    // divisor), C programs' usual ones, the ends of 32 and 64 bits (whose sequences take the room's 13 records, a remainder
    // whose divisor is past an imm32), negative ones, and those div, idiv and the powers of two's rules keep: 0, ±1, ±2,
    // ±4 and the sign bits, which at 32 bits some of the others become too.
    static const uint64_t divisors[] = { 3, 5, 6, 7, 9, 10, 11, 12, 13, 14, 15, 24, 25, 60, 100, 125, 641, 1000, 3600, 10000, 86400, 65537, 1000000007, 0x55555555, 0x7fffffff, 0x80000001,
                                         0xc0000001, 0xfffffffd, 0xfffffffe, 0xffffffff, UINT64_C(0x100000001), UINT64_C(0x3333333333333333), UINT64_C(0x5555555555555555),
                                         UINT64_C(1000000000000000003), UINT64_C(0x7fffffffffffffff), UINT64_C(0x8000000000000001), UINT64_MAX - 2, UINT64_MAX - 1, UINT64_MAX,
                                         0 - UINT64_C(3), 0 - UINT64_C(7), 0 - UINT64_C(10), 0 - UINT64_C(641), 0 - UINT64_C(1000000007), 0, 1, 2, 4, UINT64_C(1) << 31, UINT64_C(1) << 63,
                                         0 - UINT64_C(2), 0 - UINT64_C(4) };
    uint32_t longest = 0;
    for (uint32_t operation = 0; operation < BUSTER_ARRAY_LENGTH(divisions); operation += 1)
    {
        for (uint32_t width = 4; width <= 8; width += 4)
        {
            for (uint32_t d = 0; d < BUSTER_ARRAY_LENGTH(divisors); d += 1)
            {
                const uint32_t records = tier1_select_test_reciprocal_walk(test, divisions[operation], width, divisors[d], &input, &output, &scratch, &random);
                longest = records > longest ? records : longest;
            }
        }
    }
    tier1_select_test_expect(test, longest == BUSTER_TIER1_SELECT_FIXED_RECORDS, "the longest reciprocal's records fill a fixed-register rule's room");
    tier1_select_test_shared_divisor(test, IR_UDIV, 4, 10, TIER1_RULE_DIVIDE_RECIPROCAL, &input, &output, &scratch);
    tier1_select_test_shared_divisor(test, IR_SREM, 8, 0 - UINT64_C(7), TIER1_RULE_DIVIDE_RECIPROCAL, &input, &output, &scratch);
    tier1_select_test_shared_divisor(test, IR_SDIV, 4, 8, TIER1_RULE_DIVIDE_POWER, &input, &output, &scratch);
    tier1_select_test_shared_divisor(test, IR_UDIV, 8, 1, TIER1_RULE_COPY, &input, &output, &scratch);
    tier1_select_test_shared_divisor(test, IR_UREM, 8, 16, TIER1_RULE_IMMEDIATE, &input, &output, &scratch);
    arena_release(&scratch);
    arena_release(&output);
    arena_release(&input);
}

#include "buster/compiler/tier1_compare_memory_test.c"
#include "buster/compiler/tier1_float_select_test.c"
#include "buster/compiler/tier1_float_blend_test.c"
#include "buster/compiler/tier1_packed_float_test.c"
#include "buster/compiler/tier1_copy_select_test.c"
#include "buster/compiler/tier1_select_upper_test.c"
#endif
#include "buster/compiler/tier1_select_burs_test.c"

#if BUSTER_IN_UNIT(BUSTER_UNIT_BACKEND)
static int run_tier1_select_tests(int argc, char** argv)
{
    int result = 1;
    const bool manifest = argc == 1 && strcmp(argv[0], "--manifest") == 0;
    if (argc != 0 && !manifest)
    {
        fprintf(stderr, "usage: test-tier1-select [--manifest]\n");
    }
    else if (!x86_encoder_initialize() || !x86_semantics_initialize() || !x86_zen5_initialize())
    {
        fprintf(stderr, "test-tier1-select: initialization failed\n");
    }
    else
    {
        fflush(0);
        const pid_t child = fork();
        if (child == 0)
        {
            Tier1SelectTest test = {0};
            test.manifest = manifest;
            test.executable = mmap(0, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
            test.allowed = malloc(X86_FORM_COUNT);
            const X86Target target = { .architecture = X86_ARCH_BASELINE };
            if (test.executable == MAP_FAILED || test.allowed == 0)
            {
                _exit(1);
            }
            x86_target_forms(&target, test.allowed);
            if (manifest)
            {
                printf("origin,record,form,mnemonic,mode,reg,rm,index,vvvv,decorations,immediate,displacement,cost_id,latency,throughput,retired_ops,flags_latency,load_extra,fp_ops,pipes\n");
            }
            tier1_select_test_patterns(&test);
            tier1_select_test_memory(&test);
            tier1_select_test_compare_memory(&test);
            tier1_select_test_branches(&test);
            tier1_select_test_plans(&test);
            tier1_select_test_fma(&test);
            tier1_select_test_packed_float(&test);
            tier1_select_test_resize_zero(&test);
            tier1_select_test_intrinsics(&test);
            tier1_select_test_lane_forms(&test);
            tier1_select_test_sse_vectors(&test);
            tier1_copy_select_tests(&test);
            tier1_select_upper_tests(&test);
            tier1_select_test_memory_plans(&test);
            tier1_select_test_barrier_scan(&test);
            tier1_select_test_load_barriers(&test);
            tier1_select_test_atomic_stores(&test);
            tier1_select_test_atomic_rmw_widths(&test);
            tier1_select_test_atomic_cas(&test);
            tier1_select_test_errors(&test);
            tier1_select_test_guarded(&test);
            tier1_select_test_calls(&test);
            tier1_select_test_call_barriers(&test);
            tier1_select_test_conversions(&test);
            tier1_select_test_known_bits(&test);
            tier1_select_test_known_arithmetic(&test);
            tier1_select_test_known_tails(&test);
            tier1_select_test_copy_elision(&test);
            tier1_select_test_narrow_memory(&test);
            tier1_select_test_narrow_values(&test);
            tier1_select_test_narrow_refusals(&test);
            tier1_select_test_unreachable(&test);
            tier1_select_test_walks(&test);
            tier1_select_test_float_selects(&test);
            tier1_select_test_float_blends(&test);
            tier1_select_test_room(&test);
            tier1_select_test_overlong(&test);
            tier1_select_test_indirect(&test);
            tier1_select_test_indirect_review(&test);
            tier1_select_test_variadic(&test);
            tier1_select_test_chained_variadic(&test);
            tier1_select_test_burs(&test);
            if (manifest)
            {
                printf("# tier1-manifest-end,version=1,plan=%" PRIu64 ",expansion=%" PRIu64 ",wrapper=%" PRIu64 "\n", test.emitted_records[0], test.emitted_records[1], test.emitted_records[2]);
            }
            // #221: every record the selections emitted has a form x86_semantics.c covers, as test-tier0 checks Tier 0's.
            const uint64_t uncovered = test.uncovered[0] + test.uncovered[1] + test.uncovered[2];
            char coverage[192];
            snprintf(coverage, sizeof(coverage), "every emitted record has a covered form: %" PRIu64 " uncovered, the first %s", uncovered,
                     uncovered != 0 ? x86_form_description(test.uncovered_form)->mnemonic : "none");
            tier1_select_test_expect(&test, uncovered == 0, coverage);
            // #181: every record the selections emitted (not the test's wrappers) has a complete Zen 5 row, as test-tier0
            // checks Tier 0's.
            const uint64_t incomplete = test.incomplete[0] + test.incomplete[1];
            char zen5[192];
            snprintf(zen5, sizeof(zen5), "every emitted record has a complete Zen 5 row: %" PRIu64 " without, the first %s", incomplete,
                     incomplete != 0 ? x86_form_description(test.incomplete_form)->mnemonic : "none");
            tier1_select_test_expect(&test, incomplete == 0, zen5);
            char digest[192];
            snprintf(digest, sizeof(digest), "the fixtures' %" PRIu64 " plans fold to %016" PRIx64 ", frozen %" PRIu64 " plans and %016" PRIx64, test.plans_digested, test.plan_digest,
                     BUSTER_TIER1_SELECT_TEST_PLANS, BUSTER_TIER1_SELECT_TEST_PLAN_DIGEST);
            tier1_select_test_expect(&test, test.plan_digest == BUSTER_TIER1_SELECT_TEST_PLAN_DIGEST && test.plans_digested == BUSTER_TIER1_SELECT_TEST_PLANS, digest);
            FILE* report = manifest ? stderr : stdout;
            fprintf(report, "tier1 selection: %" PRIu64 " checks, %" PRIu64 " failures\n", test.checks, test.failures);
            fprintf(report, "tier1 selection plans: %" PRIu64 ", digest %016" PRIx64 "\n", test.plans_digested, test.plan_digest);
            for (uint32_t origin = 0; origin < 3; origin += 1)
            {
                fprintf(report, "tier1 %s operand cases: %" PRIu64 " records, %" PRIu64 " unknown Zen 5 IDs; missing", tier1_select_test_origins[origin], test.emitted_records[origin], test.unknown_costs[origin]);
                for (uint32_t column = 0; column < X86_COST_COLUMN_COUNT; column += 1)
                {
                    fprintf(report, " %s=%" PRIu64, tier1_select_test_cost_columns[column], test.missing_columns[origin][column]);
                }
                fprintf(report, "\n");
            }
            munmap(test.executable, 4096);
            free(test.allowed);
            fflush(0);
            _exit(test.failures != 0);
        }
        int status = 0;
        if (child > 0 && waitpid(child, &status, 0) == child && WIFEXITED(status))
        {
            result = WEXITSTATUS(status);
        }
        else
        {
            fprintf(stderr, "test-tier1-select: native child failed (status %d)\n", status);
        }
    }
    return result;
}
#endif
