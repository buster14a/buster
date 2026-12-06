// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// #3767: an unsigned I64's single-use load folded into vcvtusi2ss or vcvtusi2sd. Included by tier1_float_test.c and run
// in its bounded child. A plan for a target with the EVEX forms folds the load; any other target's keeps the register
// path's software sequence. The external hardware oracle is the register form, vcvtusi2s* of a general register, under
// each MXCSR rounding mode, with DAZ and FTZ, over the low (signed) and high unsigned ranges and their rounding ties. The
// value ends at a guard page, so the conversion can't widen its read, and is reached by base, scaled index and
// displacement. A store through a pointer to the same bytes, before the conversion or after it, and a second use of the
// load check the load-motion proof (#3120): only the load nothing writes before its conversion folds.

// The IR fixture's shapes: the load and its conversion alone, the load volatile, a store to its bytes between it and
// its conversion, a store to them after the conversion, and the loaded value stored too (a second use).
#define BUSTER_TIER1_QWORD_LOAD_SHAPES 5u
#define BUSTER_TIER1_QWORD_LOAD_STORED UINT64_C(0x5a5aa5a55a5aa5a5)

static uint64_t tier1_float_unsigned_qword_oracle(uint64_t value, uint32_t width)
{
    uint64_t result = 0;
    if (width == 4)
    {
        float converted;
        uint32_t bits;
        __asm__ volatile("vxorps %0, %0, %0\n\tvcvtusi2ssq %1, %0, %0" : "=&x"(converted) : "r"(value));
        memcpy(&bits, &converted, sizeof(bits));
        result = bits;
    }
    else
    {
        double converted;
        __asm__ volatile("vxorpd %0, %0, %0\n\tvcvtusi2sdq %1, %0, %0" : "=&x"(converted) : "r"(value));
        memcpy(&result, &converted, sizeof(result));
    }
    return result;
}

static __attribute__((noinline, no_sanitize("function"))) uint64_t tier1_float_unsigned_qword_call(void* code, const void* pointer, void* stored)
{
    uint64_t (*function)(const void*, uint64_t, void*, uint64_t) = NULL;
    memcpy(&function, &code, sizeof(function));
    return function(pointer, 3, stored, BUSTER_TIER1_QWORD_LOAD_STORED);
}

// The fixture: p, i, q and v the parameters; the load of p + 8i - 13, converted to `target` and returned as its bits.
// `shape` (BUSTER_TIER1_QWORD_LOAD_SHAPES) puts a store of v or of the loaded value through q before or after the
// conversion, or makes the load volatile.
static bool tier1_float_unsigned_qword_function(Tier1EmitTest* test, uint32_t target, uint32_t shape, IrFunction* function)
{
    const IrSizes sizes = { .instruction_count = 12, .block_count = 1, .parameter_count = 4, .address_count = 1 };
    const bool created = ir_create(&test->input, &sizes, function) == IR_OK;
    if (created)
    {
        function->result_type = IR_I64;
        function->block_offsets[1] = 12;
        function->parameter_types[0] = IR_PTR;
        function->parameter_types[1] = IR_I64;
        function->parameter_types[2] = IR_PTR;
        function->parameter_types[3] = IR_I64;
        function->addresses[0] = (IrAddress){ .offset = -13, .scale = 8 };
        tier1_emit_test_node(function, 0, IR_PARAM, IR_PTR, 0, BUSTER_IR_NONE);
        tier1_emit_test_node(function, 1, IR_PARAM, IR_I64, 1, BUSTER_IR_NONE);
        tier1_emit_test_node(function, 2, IR_PARAM, IR_PTR, 2, BUSTER_IR_NONE);
        tier1_emit_test_node(function, 3, IR_PARAM, IR_I64, 3, BUSTER_IR_NONE);
        tier1_emit_test_node(function, 4, IR_ADDRESS, IR_PTR, 0, 1);
        function->c[4] = 0;
        tier1_emit_test_node(function, 5, IR_LOAD, IR_I64, 4, BUSTER_IR_NONE);
        function->flags[5] = shape == 1 ? BUSTER_IR_VOLATILE : 0;
        if (shape == 2)
        {
            tier1_emit_test_node(function, 6, IR_STORE, IR_VOID, 2, 3);
        }
        else
        {
            tier1_emit_test_node(function, 6, IR_COPY, IR_I64, 3, BUSTER_IR_NONE);
        }
        tier1_emit_test_node(function, 7, IR_UITOFP, target, 5, BUSTER_IR_NONE);
        if (shape >= 3)
        {
            tier1_emit_test_node(function, 8, IR_STORE, IR_VOID, 2, shape == 3 ? 3 : 5);
        }
        else
        {
            tier1_emit_test_node(function, 8, IR_COPY, IR_I64, 3, BUSTER_IR_NONE);
        }
        tier1_emit_test_node(function, 9, IR_BITCAST, target == IR_F32 ? IR_I32 : IR_I64, 7, BUSTER_IR_NONE);
        tier1_emit_test_node(function, 10, target == IR_F32 ? IR_ZEXT : IR_COPY, IR_I64, 9, BUSTER_IR_NONE);
        tier1_emit_test_node(function, 11, IR_RET, IR_VOID, 10, BUSTER_IR_NONE);
    }
    return created;
}

// The expansion of a folded qword, whatever the dword and register bits say: the zero, then the EVEX form of the
// precision from the selected address.
static void tier1_float_unsigned_qword_expansion(Tier1EmitTest* test)
{
    for (uint32_t width = 4; width <= 8; width += 4)
    {
        for (uint32_t bits = 0; bits < 256; bits += 1)
        {
            const Tier1SelectHoles holes =
            {
                .rule = TIER1_RULE_FLOAT_CONVERT_LOAD,
                .condition = BUSTER_TIER1_FLOAT_FROM_UNSIGNED,
                .width = (uint8_t)width,
                .source_width = 8,
                .destination = BUSTER_TIER1_EMIT_VECTOR_LOCATION + 7,
                .unsigned_dword_memory_forms = (uint8_t)(bits & 3),
                .unsigned_i64_float_forms = (uint8_t)(bits >> 2),
                .memory = { .rm = X86_REGISTER_RDI, .index = X86_REGISTER_RSI, .mode = BUSTER_X86_MEMORY_BASE_INDEX(3), .displacement = -13 },
            };
            const Tier1SelectRecords code = tier1_select_expand(&holes);
            const X86Instruction conversion = code.records[1];
            const uint16_t form = width == 4 ? X86_FORM_VCVTUSI2SS_X_X_RM64 : X86_FORM_VCVTUSI2SD_X_X_RM64;
            tier1_emit_test_expect(test, code.count == 2 && code.records[0].form == X86_FORM_XORPS_X_XM128 && code.records[0].reg == 7 && code.records[0].rm == 7 &&
                                         conversion.form == form && conversion.reg == 7 && conversion.vvvv == 7,
                                   "a folded unsigned qword is the zeroed merge source and the precision's EVEX memory form");
            tier1_emit_test_expect(test, conversion.mode == holes.memory.mode && conversion.rm == X86_REGISTER_RDI && conversion.index == X86_REGISTER_RSI &&
                                         conversion.displacement == -13,
                                   "the folded qword reads the original base, scaled index and displacement");
            tier1_emit_test_expect(test, x86_zen5_missing(code.records, code.count, BUSTER_X86_COST_ALL_COLUMNS) == 0, "the folded unsigned qword conversion has measured Zen 5 costs");
        }
    }
}

static void tier1_float_unsigned_qword_load_tests(Tier1EmitTest* test)
{
    // Below 2^63 the signed range, then the high range: each precision's rounding ties and their neighbours at 2^63 and
    // at 2^64's edge, where nearest rounds up to 2^64, and inexact values past the precision.
    static const uint64_t samples[] =
    {
        UINT64_C(0x0000000000000000),
        UINT64_C(0x0000000000000001),
        UINT64_C(0x0000000001000001),
        UINT64_C(0x0020000000000001),
        UINT64_C(0x00000000ffffffff),
        UINT64_C(0x7ffffffffffffdff),
        UINT64_C(0x7ffffffffffffe00),
        UINT64_C(0x7fffffffffffffff),
        UINT64_C(0x8000000000000000),
        UINT64_C(0x8000000000000001),
        UINT64_C(0x8000000000000400),
        UINT64_C(0x8000000000000401),
        UINT64_C(0x8000000000000c00),
        UINT64_C(0x8000008000000000),
        UINT64_C(0x8000018000000000),
        UINT64_C(0x8000008000000001),
        UINT64_C(0xdeadbeefcafef00d),
        UINT64_C(0xfffffffffffff7ff),
        UINT64_C(0xfffffffffffffbff),
        UINT64_C(0xfffffffffffffc00),
        UINT64_C(0xffffff7fffffffff),
        UINT64_C(0xffffff8000000000),
        UINT64_C(0xffffffffffffffff),
    };
    static const char* targets[] = { "x86-64", "x86-64-v3", "x86-64-v4", "znver5" };
    tier1_float_unsigned_qword_expansion(test);
    const long queried_page = sysconf(_SC_PAGESIZE);
    const uint64_t page = queried_page > 0 ? (uint64_t)queried_page : 4096;
    uint8_t* memory = mmap(NULL, page * 2, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    uint8_t* allowed = malloc(X86_FORM_COUNT);
    uint8_t* original_allowed = test->allowed;
    const bool ready = memory != MAP_FAILED && allowed != NULL && mprotect(memory, page, PROT_READ | PROT_WRITE) == 0;
    tier1_emit_test_expect(test, ready, "unsigned qword conversion inputs have an inaccessible following page");
    const uint32_t saved_mxcsr = _mm_getcsr();
    for (uint32_t arch = 0; ready && arch < BUSTER_ARRAY_LENGTH(targets); arch += 1)
    {
        X86Target policy = {0};
        const bool parsed = x86_target_parse(targets[arch], strlen(targets[arch]), &policy);
        tier1_emit_test_expect(test, parsed, "unsigned qword conversion output target parses");
        if (parsed)
        {
            x86_target_forms(&policy, allowed);
            test->allowed = allowed;
        }
        const uint8_t bits = parsed ? tier1_select_unsigned_qword_forms(allowed) : 0;
        // The EVEX forms are AVX512F's: x86-64-v4's and znver5's, including both truncation widths, and none below them.
        tier1_emit_test_expect(test, !parsed || bits == (arch >= 2 ? 63u : 0u), "a target allows every native unsigned conversion form or none");
        for (uint32_t precision = 0; parsed && precision < 2; precision += 1)
        {
            const uint32_t width = precision == 0 ? 4 : 8;
            const uint32_t target = precision == 0 ? IR_F32 : IR_F64;
            const uint16_t folded_form = width == 4 ? X86_FORM_VCVTUSI2SS_X_X_RM64 : X86_FORM_VCVTUSI2SD_X_X_RM64;
            for (uint32_t shape = 0; shape < BUSTER_TIER1_QWORD_LOAD_SHAPES; shape += 1)
            {
                IrFunction function;
                const bool created = tier1_float_unsigned_qword_function(test, target, shape, &function);
                tier1_emit_test_expect(test, created, "create an indexed unsigned qword conversion");
                Tier1SelectPlan plan;
                uint32_t node = BUSTER_IR_NONE;
                const bool planned = created && tier1_select_plan_access(&function, NULL, NULL, 0, bits, &test->output, &test->scratch, &plan, &node) == TIER1_SELECT_OK;
                tier1_emit_test_expect(test, planned, "select an indexed unsigned qword conversion");
                // Only the ordinary load nothing writes before its conversion, the conversion's alone, folds, and only
                // at a target with the precision's form.
                const bool fold = bits != 0 && (shape == 0 || shape == 3);
                if (planned)
                {
                    tier1_emit_test_expect(test, (plan.covered[5] != 0) == fold && plan.patterns[7].rule == (fold ? TIER1_RULE_FLOAT_CONVERT_LOAD : TIER1_RULE_FLOAT_CONVERT_WIDE),
                                           "an unsigned qword conversion folds only its target's ordinary single-use load");
                    // A plan without the target's bits is today's (tier1_select_plan's), which every target takes.
                    Tier1SelectPlan baseline;
                    const bool replanned = tier1_select_plan(&function, NULL, &test->output, &test->scratch, &baseline, &node) == TIER1_SELECT_OK;
                    tier1_emit_test_expect(test, replanned && baseline.covered[5] == 0 && baseline.patterns[7].rule == TIER1_RULE_FLOAT_CONVERT_WIDE,
                                           "a plan for no target keeps the unsigned qword conversion's register path");
                }
                const Tier1EmitOptions options =
                {
                    .register_mask = tier1_liveness_register_mask(),
                    .vector_register_mask = 3,
                    .rematerialize = true,
                    .certify = true,
                };
                Tier1EmitResult emitted;
                const Tier1EmitError error = planned ? tier1_emit_function(&plan, &options, allowed, &test->output, &test->scratch, &emitted, &node) : TIER1_EMIT_INVALID;
                const bool certified = error == TIER1_EMIT_OK && emitted.code_checked && emitted.code_reason == TIER1_CERT_EMITTED_OK;
                tier1_emit_test_expect(test, certified, "unsigned qword conversion allocation and emitted code certify at each target");
                if (certified)
                {
                    // The folded form reads the qword once, where an unfolded conversion's load is its own record.
                    uint32_t folded = 0;
                    uint32_t loads = 0;
                    for (uint32_t r = 0; r < emitted.code.count; r += 1)
                    {
                        const X86Instruction record = emitted.code.records[r];
                        const bool memory_operand = (record.mode & BUSTER_X86_MODE_MEMORY) != 0;
                        folded += memory_operand && record.form == folded_form;
                        loads += memory_operand && record.form == X86_FORM_MOV_R64_RM64;
                    }
                    tier1_emit_test_expect(test, folded == (fold ? 1u : 0u) && loads == (fold ? 0u : 1u), "emission reads the qword exactly where the plan put it");
                }
                void* executable = MAP_FAILED;
                uint64_t bytes = 0;
                if (certified && tier1_emit_test_load_unmeasured(test, &emitted.code, &executable, &bytes))
                {
                    uint8_t* input = memory + page - 8;
                    for (uint32_t mode = 0; mode < 16; mode += 1)
                    {
                        const uint32_t control = UINT32_C(0x1f80) | ((mode & 3) << 13) | ((mode & 4) << 4) | ((mode & 8) << 12);
                        for (uint32_t sample = 0; sample < BUSTER_ARRAY_LENGTH(samples); sample += 1)
                        {
                            const uint64_t value = samples[sample];
                            memcpy(input, &value, sizeof(value));
                            _mm_setcsr(control);
                            const uint64_t expected = tier1_float_unsigned_qword_oracle(value, width);
                            const uint32_t expected_flags = _mm_getcsr() & 63;
                            _mm_setcsr(control);
                            const uint64_t actual = tier1_float_unsigned_qword_call(executable, input - 11, input);
                            const uint32_t actual_flags = _mm_getcsr() & 63;
                            _mm_setcsr(saved_mxcsr);
                            uint64_t left = 0;
                            memcpy(&left, input, sizeof(left));
                            const uint64_t kept = shape == 2 || shape == 3 ? BUSTER_TIER1_QWORD_LOAD_STORED : value;
                            const bool same = actual == expected && actual_flags == expected_flags && left == kept;
                            if (!same && test->failures < 20)
                            {
                                fprintf(stderr, "  unsigned qword load %s width=%u shape=%u mxcsr=%#x value=%#" PRIx64 ": %#" PRIx64 " flags %#x vs %#" PRIx64 " flags %#x\n",
                                        targets[arch], width, shape, control, value, actual, actual_flags, expected, expected_flags);
                            }
                            tier1_emit_test_expect(test, same, "a loaded unsigned qword's conversion gives the register form's bits and MXCSR flags");
                        }
                    }
                }
                if (executable != MAP_FAILED)
                {
                    munmap(executable, bytes);
                }
                arena_pop_to(&test->output, 0);
                arena_pop_to(&test->scratch, 0);
                arena_pop_to(&test->input, 0);
            }
        }
    }
    _mm_setcsr(saved_mxcsr);
    test->allowed = original_allowed;
    if (memory != MAP_FAILED)
    {
        munmap(memory, page * 2);
    }
    free(allowed);
}
