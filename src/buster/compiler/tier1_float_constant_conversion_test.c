// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// #4232: an integer constant's conversion to F32 or F64, SITOFP or UITOFP of each source width. Included by
// tier1_float_test.c and run in its bounded child. Selection folds the conversion into its floating constant only where
// the format holds the integer exactly, so that every rounding mode gives that constant and nothing raises a flag; an
// inexact one is converted at run time, rounded by MXCSR's mode, raising inexact. The oracle is C's own conversion of
// the value, as clang compiles it under FENV_ACCESS, honoring each mode and keeping its flags: a case is exact where no
// mode raises one. Each case is a function of its own, run under each of MXCSR's four rounding modes for its result's
// bits and its flags; and every case is in one function too, each result stored through its pointer parameter, whose
// conversions fall on every lane of the bottom-up rewrite's classifier (tier1_burs_classify_vector, 16 nodes a step),
// where the exactness of the constant decides the conversion's class. Both run at x86-64 and at x86-64-v4, whose
// vcvtusi2s* converts an unsigned I64's register that x86-64's software sequence converts (TIER1_RULE_FLOAT_CONVERT_WIDE).

#define BUSTER_TIER1_CONSTANT_CONVERSION_MODES 4u

typedef struct Tier1FloatConstantCase Tier1FloatConstantCase;
struct Tier1FloatConstantCase
{
    uint8_t op;
    uint8_t source;
    uint8_t target;
    // The constant's bits at its source's width (the IR's zero-extended constant).
    uint64_t value;
};

static const Tier1FloatConstantCase tier1_float_constant_cases[] = {
    // Inexact: a magnitude whose significant bits, from the highest set one to the lowest, are past the significand's
    // 24 (F32) or 53 (F64), each width and signedness, an unsigned I64's on both sides of 2^63.
    { IR_SITOFP, IR_I32, IR_F32, UINT64_C(0x01000001) },
    { IR_SITOFP, IR_I32, IR_F32, UINT64_C(0xfeffffff) },
    { IR_SITOFP, IR_I32, IR_F32, UINT64_C(0x7fffffff) },
    { IR_SITOFP, IR_I32, IR_F32, UINT64_C(0x01ffffff) },
    { IR_SITOFP, IR_I64, IR_F32, UINT64_C(0x0000000001000001) },
    { IR_SITOFP, IR_I64, IR_F32, UINT64_C(0xfffffffffeffffff) },
    { IR_SITOFP, IR_I64, IR_F32, UINT64_C(0x7fffffffffffffff) },
    { IR_SITOFP, IR_I64, IR_F64, UINT64_C(0x0020000000000001) },
    { IR_SITOFP, IR_I64, IR_F64, UINT64_C(0xffdfffffffffffff) },
    { IR_SITOFP, IR_I64, IR_F64, UINT64_C(0x7fffffffffffffff) },
    { IR_UITOFP, IR_I32, IR_F32, UINT64_C(0xffffffff) },
    { IR_UITOFP, IR_I32, IR_F32, UINT64_C(0x01000001) },
    { IR_UITOFP, IR_I32, IR_F32, UINT64_C(0x80000001) },
    { IR_UITOFP, IR_I64, IR_F32, UINT64_C(0xffffffffffffffff) },
    { IR_UITOFP, IR_I64, IR_F32, UINT64_C(0x0000000001000001) },
    { IR_UITOFP, IR_I64, IR_F64, UINT64_C(0xffffffffffffffff) },
    { IR_UITOFP, IR_I64, IR_F64, UINT64_C(0x0020000000000001) },
    { IR_UITOFP, IR_I64, IR_F64, UINT64_C(0x8000000000000401) },
    // Exact: zero, minus one, the powers of two at the significands' edges and the minimums (an I64's is one bit), the
    // widest magnitudes each format holds (24 and 53 significant bits), and the narrow sources, which always fit.
    { IR_SITOFP, IR_I32, IR_F32, UINT64_C(0x01000000) },
    { IR_SITOFP, IR_I32, IR_F32, UINT64_C(0x00000000) },
    { IR_SITOFP, IR_I32, IR_F32, UINT64_C(0xffffffff) },
    { IR_SITOFP, IR_I32, IR_F32, UINT64_C(0x80000000) },
    { IR_SITOFP, IR_I32, IR_F32, UINT64_C(0x00ffffff) },
    { IR_SITOFP, IR_I32, IR_F32, UINT64_C(0x01fffffe) },
    { IR_SITOFP, IR_I32, IR_F64, UINT64_C(0x7fffffff) },
    { IR_SITOFP, IR_I64, IR_F32, UINT64_C(0x8000000000000000) },
    { IR_SITOFP, IR_I64, IR_F32, UINT64_C(0xffffffffff000000) },
    { IR_SITOFP, IR_I64, IR_F32, UINT64_C(0x7fffff8000000000) },
    { IR_SITOFP, IR_I64, IR_F64, UINT64_C(0x8000000000000000) },
    { IR_SITOFP, IR_I64, IR_F64, UINT64_C(0x0020000000000000) },
    { IR_SITOFP, IR_I64, IR_F64, UINT64_C(0x0000000000000000) },
    { IR_SITOFP, IR_I64, IR_F64, UINT64_C(0xffffffffffffffff) },
    { IR_SITOFP, IR_I64, IR_F64, UINT64_C(0xffdffffffffffffe) },
    { IR_UITOFP, IR_I32, IR_F64, UINT64_C(0xffffffff) },
    { IR_UITOFP, IR_I32, IR_F32, UINT64_C(0xffffff00) },
    { IR_UITOFP, IR_I64, IR_F32, UINT64_C(0x8000000000000000) },
    { IR_UITOFP, IR_I64, IR_F32, UINT64_C(0xffffff0000000000) },
    { IR_UITOFP, IR_I64, IR_F64, UINT64_C(0xfffffffffffff800) },
    { IR_UITOFP, IR_I64, IR_F64, UINT64_C(0x0020000000000000) },
    { IR_SITOFP, IR_I8, IR_F32, UINT64_C(0x80) },
    { IR_UITOFP, IR_I8, IR_F64, UINT64_C(0xff) },
    { IR_SITOFP, IR_I16, IR_F64, UINT64_C(0x8000) },
    { IR_UITOFP, IR_I16, IR_F32, UINT64_C(0xffff) },
    { IR_UITOFP, IR_I1, IR_F64, UINT64_C(0x1) },
};

#define BUSTER_TIER1_CONSTANT_CONVERSIONS (sizeof(tier1_float_constant_cases) / sizeof(tier1_float_constant_cases[0]))

// C's conversion of case `c`'s value under the rounding mode MXCSR holds, as clang compiles it under FENV_ACCESS: its
// result's bits, and in *flags the MXCSR flags it raised. The value at its source's width, sign-extended for an SITOFP.
static __attribute__((noinline)) uint64_t tier1_float_constant_oracle(const Tier1FloatConstantCase* c, uint32_t* flags)
{
#pragma STDC FENV_ACCESS ON
    const uint32_t shift = 64 - ir_type_bits[c->source];
    volatile int64_t signed_in = (int64_t)(c->value << shift) >> shift;
    volatile uint64_t unsigned_in = c->value;
    _mm_setcsr(_mm_getcsr() & ~(uint32_t)_MM_EXCEPT_MASK);
    uint64_t result = 0;
    if (c->target == IR_F64)
    {
        volatile double out = c->op == IR_SITOFP ? (double)signed_in : (double)unsigned_in;
        const double value = out;
        memcpy(&result, &value, sizeof(value));
    }
    else
    {
        volatile float out = c->op == IR_SITOFP ? (float)signed_in : (float)unsigned_in;
        const float value = out;
        uint32_t low = 0;
        memcpy(&low, &value, sizeof(value));
        result = low;
    }
    *flags = _mm_getcsr() & _MM_EXCEPT_MASK;
    return result;
}

// A case's own function at `code`: its result's bits. No floating operation but the call's own, so the flags after it
// are the code's.
static __attribute__((noinline, no_sanitize("function"))) uint64_t tier1_float_constant_call(const void* code, uint32_t target)
{
    uint64_t bits = 0;
    if (target == IR_F64)
    {
        double (*function)(void) = NULL;
        memcpy(&function, &code, sizeof(function));
        const double d = function();
        memcpy(&bits, &d, sizeof(d));
    }
    else
    {
        float (*function)(void) = NULL;
        memcpy(&function, &code, sizeof(function));
        const float f = function();
        uint32_t low = 0;
        memcpy(&low, &f, sizeof(f));
        bits = low;
    }
    return bits;
}

static __attribute__((noinline, no_sanitize("function"))) void tier1_float_constant_call_lanes(const void* code, uint64_t* slots)
{
    void (*function)(uint64_t*) = NULL;
    memcpy(&function, &code, sizeof(function));
    function(slots);
}

// Case `c` alone: its constant, the conversion and its return.
static bool tier1_float_constant_function(Tier1EmitTest* test, const Tier1FloatConstantCase* c, IrFunction* function)
{
    const IrSizes sizes = { .instruction_count = 3, .block_count = 1, .constant_count = 1 };
    const bool created = ir_create(&test->input, &sizes, function) == IR_OK;
    if (created)
    {
        function->result_type = c->target;
        function->block_offsets[1] = 3;
        function->constants[0].low = c->value;
        tier1_emit_test_node(function, 0, IR_CONST, c->source, 0, BUSTER_IR_NONE);
        tier1_emit_test_node(function, 1, c->op, c->target, 0, BUSTER_IR_NONE);
        tier1_emit_test_node(function, 2, IR_RET, IR_VOID, 1, BUSTER_IR_NONE);
    }
    return created;
}

// Every case in one function: its pointer parameter, an address of each case's 8-byte slot, then each case's constant,
// conversion and store, three nodes, so that case k's conversion, node 2 + count + 3k, falls on every lane of 16.
static bool tier1_float_constant_lanes_function(Tier1EmitTest* test, IrFunction* function)
{
    const uint32_t count = BUSTER_TIER1_CONSTANT_CONVERSIONS;
    const uint32_t instructions = 2 + 4 * count;
    const IrSizes sizes = { .instruction_count = instructions, .block_count = 1, .parameter_count = 1, .constant_count = count, .address_count = count };
    const bool created = ir_create(&test->input, &sizes, function) == IR_OK;
    if (created)
    {
        function->result_type = IR_VOID;
        function->block_offsets[1] = instructions;
        function->parameter_types[0] = IR_PTR;
        tier1_emit_test_node(function, 0, IR_PARAM, IR_PTR, 0, BUSTER_IR_NONE);
        for (uint32_t k = 0; k < count; k += 1)
        {
            const Tier1FloatConstantCase* c = tier1_float_constant_cases + k;
            const uint32_t node = 1 + count + 3 * k;
            function->addresses[k] = (IrAddress){ .offset = 8 * (int64_t)k, .scale = 1 };
            tier1_emit_test_node(function, 1 + k, IR_ADDRESS, IR_PTR, 0, BUSTER_IR_NONE);
            function->c[1 + k] = k;
            function->constants[k].low = c->value;
            tier1_emit_test_node(function, node, IR_CONST, c->source, k, BUSTER_IR_NONE);
            tier1_emit_test_node(function, node + 1, c->op, c->target, node, BUSTER_IR_NONE);
            tier1_emit_test_node(function, node + 2, IR_STORE, IR_VOID, 1 + k, node + 1);
        }
        tier1_emit_test_node(function, instructions - 1, IR_RET, IR_VOID, BUSTER_IR_NONE, BUSTER_IR_NONE);
    }
    return created;
}

// The conversion `node`'s pattern in `plan`, of case `c`, whose oracle gave `expected` under the rounding modes, `exact`
// where none raised a flag: the floating constant where exact, its bits the oracle's, and the constant folded into it;
// otherwise the run-time conversion of the constant's register (an unsigned I64's software sequence or vcvtusi2s*).
static bool tier1_float_constant_selected(const Tier1SelectPlan* plan, uint32_t node, const Tier1FloatConstantCase* c, const uint64_t* expected, bool exact)
{
    const Tier1SelectPattern pattern = plan->patterns[node];
    const uint32_t conversion = c->op == IR_UITOFP && c->source == IR_I64 ? TIER1_RULE_FLOAT_CONVERT_WIDE : TIER1_RULE_FLOAT_CONVERT;
    bool same = true;
    for (uint32_t mode = 1; mode < BUSTER_TIER1_CONSTANT_CONVERSION_MODES; mode += 1)
    {
        same &= expected[mode] == expected[0];
    }
    return exact ? pattern.rule == TIER1_RULE_FLOAT_CONSTANT && pattern.immediate == expected[0] && same && plan->covered[node - 1] != 0 :
                   pattern.rule == conversion && pattern.values[0] == node - 1 && plan->covered[node - 1] == 0;
}

static void tier1_float_constant_conversion_tests(Tier1EmitTest* test)
{
    static const char* const targets[] = { "x86-64", "x86-64-v4" };
    static const char* const modes[BUSTER_TIER1_CONSTANT_CONVERSION_MODES] = { "to nearest", "down", "up", "toward zero" };
    const uint32_t count = BUSTER_TIER1_CONSTANT_CONVERSIONS;
    const uint32_t saved_mxcsr = _mm_getcsr();
    // The oracle's bits and flags of each case under each mode, and whether the case is exact: no mode raised a flag.
    uint64_t expected[BUSTER_TIER1_CONSTANT_CONVERSIONS][BUSTER_TIER1_CONSTANT_CONVERSION_MODES];
    uint32_t expected_flags[BUSTER_TIER1_CONSTANT_CONVERSIONS][BUSTER_TIER1_CONSTANT_CONVERSION_MODES];
    bool exact[BUSTER_TIER1_CONSTANT_CONVERSIONS];
    uint32_t exact_count = 0;
    for (uint32_t k = 0; k < count; k += 1)
    {
        uint32_t raised = 0;
        for (uint32_t mode = 0; mode < BUSTER_TIER1_CONSTANT_CONVERSION_MODES; mode += 1)
        {
            _mm_setcsr(UINT32_C(0x1f80) | mode << 13);
            expected[k][mode] = tier1_float_constant_oracle(tier1_float_constant_cases + k, &expected_flags[k][mode]);
            _mm_setcsr(saved_mxcsr);
            raised |= expected_flags[k][mode];
        }
        exact[k] = raised == 0;
        exact_count += exact[k];
    }
    // The table's own split, by the oracle: 18 inexact cases, then the exact ones.
    tier1_emit_test_expect(test, exact_count == count - 18 && !exact[0] && !exact[17] && exact[18], "C's conversion finds the constants' table's exact and inexact cases");
    uint8_t* allowed = malloc(X86_FORM_COUNT);
    uint8_t* original_allowed = test->allowed;
    tier1_emit_test_expect(test, allowed != NULL, "constant conversions' target forms");
    for (uint32_t arch = 0; allowed != NULL && arch < BUSTER_ARRAY_LENGTH(targets); arch += 1)
    {
        X86Target policy = { 0 };
        const bool parsed = x86_target_parse(targets[arch], strlen(targets[arch]), &policy);
        tier1_emit_test_expect(test, parsed, "constant conversions' output target parses");
        if (parsed)
        {
            x86_target_forms(&policy, allowed);
            test->allowed = allowed;
        }
        const Tier1EmitOptions options = {
            .register_mask = tier1_liveness_register_mask(),
            .rematerialize = true,
            .certify = true,
        };
        for (uint32_t k = 0; parsed && k < count; k += 1)
        {
            const Tier1FloatConstantCase* c = tier1_float_constant_cases + k;
            IrFunction function;
            const bool created = tier1_float_constant_function(test, c, &function);
            tier1_emit_test_expect(test, created, "create a constant's conversion");
            Tier1SelectPlan plan;
            uint32_t node = BUSTER_IR_NONE;
            const bool planned = created && tier1_select_plan(&function, NULL, &test->output, &test->scratch, &plan, &node) == TIER1_SELECT_OK;
            tier1_emit_test_expect(test, planned, "select a constant's conversion");
            const bool selected = planned && tier1_float_constant_selected(&plan, 1, c, expected[k], exact[k]);
            if (planned && !selected && test->failures < 20)
            {
                fprintf(stderr, "  constant conversion %s case %u: rule %u immediate %#" PRIx64 ", C's %#" PRIx64 " exact %u\n", targets[arch], k, plan.patterns[1].rule,
                        plan.patterns[1].immediate, expected[k][0], exact[k]);
            }
            tier1_emit_test_expect(test, !planned || selected, "only a constant the format holds exactly folds into its conversion's floating constant");
            Tier1EmitResult emitted;
            const Tier1EmitError error = planned ? tier1_emit_function(&plan, &options, allowed, &test->output, &test->scratch, &emitted, &node) : TIER1_EMIT_INVALID;
            const bool certified = error == TIER1_EMIT_OK && emitted.code_checked && emitted.code_reason == TIER1_CERT_EMITTED_OK;
            tier1_emit_test_expect(test, certified, "a constant's conversion emits and certifies");
            void* executable = MAP_FAILED;
            uint64_t bytes = 0;
            if (certified && tier1_emit_test_load(test, &emitted.code, &executable, &bytes))
            {
                for (uint32_t mode = 0; mode < BUSTER_TIER1_CONSTANT_CONVERSION_MODES; mode += 1)
                {
                    _mm_setcsr(UINT32_C(0x1f80) | mode << 13);
                    const uint64_t actual = tier1_float_constant_call(executable, c->target);
                    const uint32_t flags = _mm_getcsr() & _MM_EXCEPT_MASK;
                    _mm_setcsr(saved_mxcsr);
                    const bool same = actual == expected[k][mode] && flags == expected_flags[k][mode];
                    if (!same && test->failures < 20)
                    {
                        fprintf(stderr, "  constant conversion %s case %u rounding %s: %#" PRIx64 " flags %#x, C's %#" PRIx64 " flags %#x\n", targets[arch], k, modes[mode], actual,
                                flags, expected[k][mode], expected_flags[k][mode]);
                    }
                    tier1_emit_test_expect(test, same, "a constant's conversion gives C's result and flags under the rounding mode");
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
        // Every case in one function, at every lane of the classifier.
        IrFunction function;
        const bool created = parsed && tier1_float_constant_lanes_function(test, &function);
        tier1_emit_test_expect(test, !parsed || created, "create the constants' conversions at every lane");
        Tier1SelectPlan plan;
        uint32_t node = BUSTER_IR_NONE;
        const bool planned = created && tier1_select_plan(&function, NULL, &test->output, &test->scratch, &plan, &node) == TIER1_SELECT_OK;
        tier1_emit_test_expect(test, !parsed || planned, "select the constants' conversions at every lane");
        uint32_t lanes = 0;
        for (uint32_t k = 0; planned && k < count; k += 1)
        {
            const uint32_t conversion = 2 + count + 3 * k;
            const bool selected = tier1_float_constant_selected(&plan, conversion, tier1_float_constant_cases + k, expected[k], exact[k]);
            if (!selected && test->failures < 20)
            {
                fprintf(stderr, "  constant conversion %s case %u at lane %u: rule %u, exact %u\n", targets[arch], k, conversion % 16, plan.patterns[conversion].rule, exact[k]);
            }
            tier1_emit_test_expect(test, selected, "a constant's conversion at each lane folds where the format holds it exactly");
            lanes |= 1u << (conversion % 16);
        }
        tier1_emit_test_expect(test, !planned || lanes == 0xffffu, "the constants' conversions fall on every lane of 16");
        Tier1EmitResult emitted;
        const Tier1EmitError error = planned ? tier1_emit_function(&plan, &options, allowed, &test->output, &test->scratch, &emitted, &node) : TIER1_EMIT_INVALID;
        const bool certified = error == TIER1_EMIT_OK && emitted.code_checked && emitted.code_reason == TIER1_CERT_EMITTED_OK;
        tier1_emit_test_expect(test, !parsed || certified, "the constants' conversions at every lane emit and certify");
        void* executable = MAP_FAILED;
        uint64_t bytes = 0;
        if (certified && tier1_emit_test_load(test, &emitted.code, &executable, &bytes))
        {
            for (uint32_t mode = 0; mode < BUSTER_TIER1_CONSTANT_CONVERSION_MODES; mode += 1)
            {
                uint64_t slots[BUSTER_TIER1_CONSTANT_CONVERSIONS];
                memset(slots, 0, sizeof(slots));
                _mm_setcsr(UINT32_C(0x1f80) | mode << 13);
                tier1_float_constant_call_lanes(executable, slots);
                const uint32_t flags = _mm_getcsr() & _MM_EXCEPT_MASK;
                _mm_setcsr(saved_mxcsr);
                uint32_t raised = 0;
                bool same = true;
                for (uint32_t k = 0; k < count; k += 1)
                {
                    const bool stored = slots[k] == expected[k][mode];
                    if (!stored && test->failures < 20)
                    {
                        fprintf(stderr, "  constant conversions %s case %u rounding %s: %#" PRIx64 ", C's %#" PRIx64 "\n", targets[arch], k, modes[mode], slots[k], expected[k][mode]);
                    }
                    same &= stored;
                    raised |= expected_flags[k][mode];
                }
                tier1_emit_test_expect(test, same && flags == raised, "every constant's conversion at every lane stores C's result, raising the inexact ones' flags");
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
    _mm_setcsr(saved_mxcsr);
    test->allowed = original_allowed;
    free(allowed);
}
