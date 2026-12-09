// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// #1450's lane optimization fixtures. The semantic oracle is ir_simd_model.c, independently of the optimizer's
// batched transfers. Complete functions also execute through the shared interpreter before and after each path.
// Included by ir_optimize_test.c; the GVN/LICM fixtures reuse the interpreter comparison helper below.

static InterpreterResult ir_optimize_test_simd_run(const IrFunction* f, const InterpreterValue* arguments, uint32_t count, Arena* scratch)
{
    const IrInterpreterFunction binding = {
        .symbol = 1,
        .function = f,
    };
    const IrInterpreterProgram program = {
        .functions = &binding,
        .function_count = 1,
    };
    const InterpreterResult result = ir_interpret(&program, 1, arguments, count, NULL, scratch);
    return result;
}

static void ir_optimize_test_simd_semantics(IrOptimizeTest* test, const IrFunction* before, const IrFunction* after, Arena* scratch)
{
    const uint64_t mark = scratch->length;
    for (uint32_t trial = 0; trial < (before->parameter_count != 0 ? 2u : 1u); trial += 1)
    {
        const InterpreterValue argument = { .low = trial };
        const InterpreterResult a = ir_optimize_test_simd_run(before, &argument, before->parameter_count, scratch);
        const InterpreterResult b = ir_optimize_test_simd_run(after, &argument, before->parameter_count, scratch);
        ir_optimize_test_expect(test, a.status == INTERPRETER_OK && b.status == INTERPRETER_OK &&
                                a.value.low == b.value.low && a.value.high == b.value.high && scratch->length == mark,
                                "SIMD optimization preserves all interpreted result bits and scratch");
    }
}

static void ir_optimize_test_simd_rewrite(IrOptimizeTest* test, const IrFunction* f, Arena* output, Arena* scratch, uint32_t passes)
{
    const uint64_t om = output->length;
    IrOptimizeOptions options = ir_optimize_options();
    options.passes = passes;
    IrOptimizeResult a = { 0 };
    const IrCheck ac = ir_optimize(f, output, scratch, options, &a);
    ir_optimize_test_expect(test, ac.error == IR_OK, "SCCP accepts SIMD fixture");
    if (ac.error == IR_OK)
    {
        ir_optimize_test_simd_semantics(test, f, &a.function, scratch);
        uint32_t before_effects = 0;
        uint32_t after_effects = 0;
        for (uint32_t i = 0; i < f->instruction_count; i += 1)
        {
            before_effects += ir_optimize_simd_effect(f, i);
        }
        for (uint32_t i = 0; i < a.function.instruction_count; i += 1)
        {
            after_effects += ir_optimize_simd_effect(&a.function, i);
        }
        ir_optimize_test_expect(test, after_effects == before_effects, "SIMD floating operations retain their environment effects");
    }
    arena_pop_to(output, om);
}

static bool ir_optimize_test_simd_function(Arena* input, uint32_t type, uint32_t lane, uint32_t op, uint32_t predicate,
                                         const IrSimdValue operands[3], const IrSimdValue* expected, IrFunction* f)
{
    const uint32_t lane_mask = ir_lane_mask(type, lane);
    const uint32_t result_mask = op == IR_VCMP ? lane_mask : ir_lane_mask(type, IR_SIMD_LANE_I8);
    const uint32_t count = op == IR_VCMP ? 5 : 7;
    const IrSizes sizes = {
        .instruction_count = count,
        .block_count = 1,
        .constant_count = 1,
        .vector_constant_count = 3,
    };
    const bool created = ir_create(input, &sizes, f) == IR_OK;
    if (created)
    {
        f->result_type = result_mask;
        f->block_offsets[1] = count;
        f->constants[0].low = op == IR_VSELECT ? operands[0].words[0] : 0;
        f->vector_constants[0] = operands[op == IR_VSELECT ? 1 : 0];
        f->vector_constants[1] = operands[op == IR_VSELECT ? 2 : 1];
        f->vector_constants[2] = op == IR_VCMP ? (IrSimdValue){ 0 } : *expected;
        ir_optimize_test_instruction(f, 0, IR_VCONST, type, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_optimize_test_instruction(f, 1, IR_VCONST, type, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_optimize_test_instruction(f, 2, IR_CONST, lane_mask, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_optimize_test_instruction(f, 3, op, op == IR_VCMP ? lane_mask : type, op == IR_VSELECT ? 2 : 0,
                                     op == IR_VSELECT ? 0 : op == IR_NOT ? BUSTER_IR_NONE : 1,
                                     op == IR_VCMP ? predicate : op == IR_VSELECT ? 1 : BUSTER_IR_NONE);
        f->flags[3] = lane;
        if (op == IR_VCMP)
        {
            ir_optimize_test_instruction(f, 4, IR_RET, IR_VOID, 3, BUSTER_IR_NONE, BUSTER_IR_NONE);
        }
        else
        {
            ir_optimize_test_instruction(f, 4, IR_VCONST, type, 2, BUSTER_IR_NONE, BUSTER_IR_NONE);
            ir_optimize_test_instruction(f, 5, IR_VCMP, result_mask, 3, 4, IR_EQ);
            f->flags[5] = IR_SIMD_LANE_I8;
            ir_optimize_test_instruction(f, 6, IR_RET, IR_VOID, 5, BUSTER_IR_NONE, BUSTER_IR_NONE);
        }
    }
    return created;
}

// The model's lanes under one MXCSR. Strict floating semantics keep its arithmetic between the two writes.
static __attribute__((noinline)) bool ir_optimize_test_simd_model_under(uint32_t mxcsr, const IrSimdAction* action, const IrSimdValue* const arguments[3], IrSimdValue* value)
{
#pragma STDC FENV_ACCESS ON
    const uint32_t saved = _mm_getcsr();
    _mm_setcsr(mxcsr);
    const bool result = ir_simd_evaluate(action, arguments, NULL, NULL, 0, value);
    _mm_setcsr(saved);
    return result;
}

static uint32_t ir_optimize_test_simd_mxcsr(uint32_t environment)
{
    return UINT32_C(0x1f80) | ((environment & 3) << 13) | ((environment & 4) << 13) | ((environment & 8) << 3);
}

// The folding rule from the model alone: a floating operation's lanes fold where they give the default
// environment's bits under every combination of rounding, FTZ and DAZ, and no lane without a NaN operand has
// a subnormal one (whose DAZ reading may agree by chance, as a subnormal times zero's does).
static bool ir_optimize_test_simd_environment_free(const IrSimdAction* action, const IrSimdValue* const arguments[3], const IrSimdValue* expected, uint32_t lanes, uint32_t width)
{
    const uint64_t exponent = width == 32 ? UINT64_C(0x7f800000) : UINT64_C(0x7ff0000000000000);
    const uint64_t fraction = width == 32 ? UINT64_C(0x007fffff) : UINT64_C(0x000fffffffffffff);
    bool result = true;
    for (uint32_t environment = 1; environment < 16; environment += 1)
    {
        IrSimdValue value = { 0 };
        result = result && ir_optimize_test_simd_model_under(ir_optimize_test_simd_mxcsr(environment), action, arguments, &value) &&
                 memcmp(&value, expected, sizeof(value)) == 0;
    }
    for (uint32_t lane = 0; lane < lanes; lane += 1)
    {
        const uint64_t a = ir_simd_lane_read(arguments[0], width, lane);
        const uint64_t b = ir_simd_lane_read(arguments[1], width, lane);
        const bool nan = ((a & exponent) == exponent && (a & fraction) != 0) || ((b & exponent) == exponent && (b & fraction) != 0);
        const bool subnormal = ((a & exponent) == 0 && (a & fraction) != 0) || ((b & exponent) == 0 && (b & fraction) != 0);
        result = result && (nan || !subnormal);
    }
    return result;
}

static void ir_optimize_test_simd_lanes(IrOptimizeTest* test, Arena* input, Arena* vector, Arena* scalar, Arena* scratch)
{
    static const uint8_t operations[] = {
        IR_ADD, IR_SUB, IR_MUL, IR_AND, IR_OR, IR_XOR, IR_NOT, IR_SHL, IR_LSHR, IR_ASHR,
        IR_FADD, IR_FSUB, IR_FMUL, IR_FDIV, IR_VCMP, IR_VSELECT,
    };
    static const uint8_t model[] = {
        IR_SIMD_ADD, IR_SIMD_SUB, IR_SIMD_MUL, IR_SIMD_AND, IR_SIMD_OR, IR_SIMD_XOR, IR_SIMD_NOT,
        IR_SIMD_SHL, IR_SIMD_LSHR, IR_SIMD_ASHR, IR_SIMD_FADD, IR_SIMD_FSUB, IR_SIMD_FMUL, IR_SIMD_FDIV,
        IR_SIMD_COMPARE, IR_SIMD_SELECT,
    };
    static const uint32_t singles[] = {
        0, UINT32_C(0x80000000), UINT32_C(0x3f800000), UINT32_C(0xbf800000), UINT32_C(0x7f800000), UINT32_C(0xff800000),
        UINT32_C(0x7fc00123), UINT32_C(0xffc00456), UINT32_C(0x7f800789), 1, UINT32_C(0x007fffff), UINT32_C(0x00800000),
        UINT32_C(0x7f7fffff), UINT32_C(0x3eaaaaab), UINT32_C(0x3f000000), UINT32_C(0x40400000),
    };
    static const uint64_t doubles[] = {
        0, UINT64_C(0x8000000000000000), UINT64_C(0x3ff0000000000000), UINT64_C(0xbff0000000000000),
        UINT64_C(0x7ff0000000000000), UINT64_C(0xfff0000000000000), UINT64_C(0x7ff8000000000123), UINT64_C(0xfff8000000000456),
        UINT64_C(0x7ff0000000000789), 1, UINT64_C(0x000fffffffffffff), UINT64_C(0x0010000000000000),
        UINT64_C(0x7fefffffffffffff), UINT64_C(0x3fd5555555555555), UINT64_C(0x3fe0000000000000), UINT64_C(0x4008000000000000),
    };
    // Odd trials: distinct powers of two, an infinity and NaNs, whose sums, differences, products and quotients are
    // exact and never cancel, so that whole vectors fold; odd lanes negate the second operand.
    static const uint32_t exact_singles[] = {
        UINT32_C(0x3f800000), UINT32_C(0x40000000), UINT32_C(0x3f000000), UINT32_C(0x3e800000), UINT32_C(0x40800000), UINT32_C(0x41000000),
        UINT32_C(0x41800000), UINT32_C(0x3e000000), UINT32_C(0x42000000), UINT32_C(0x42800000), UINT32_C(0x3d800000), UINT32_C(0x7f800000),
        UINT32_C(0x7fc00123), UINT32_C(0x7f800789), UINT32_C(0x43000000), UINT32_C(0x43800000),
    };
    static const uint64_t exact_doubles[] = {
        UINT64_C(0x3ff0000000000000), UINT64_C(0x4000000000000000), UINT64_C(0x3fe0000000000000), UINT64_C(0x3fd0000000000000),
        UINT64_C(0x4010000000000000), UINT64_C(0x4020000000000000), UINT64_C(0x4030000000000000), UINT64_C(0x3fc0000000000000),
        UINT64_C(0x4040000000000000), UINT64_C(0x4050000000000000), UINT64_C(0x3fb0000000000000), UINT64_C(0x7ff0000000000000),
        UINT64_C(0x7ff8000000000123), UINT64_C(0x7ff0000000000789), UINT64_C(0x4060000000000000), UINT64_C(0x4070000000000000),
    };
    uint32_t floating_folds[5] = { 0 };
    uint32_t floating_refusals[5] = { 0 };
    const uint32_t saved_mxcsr = _mm_getcsr();
    for (uint32_t type = IR_V4I32; type <= IR_V16I32; type += 1)
    {
        const uint32_t bits = ir_type_bits[type];
        for (uint32_t lane = 0; lane < IR_SIMD_LANE_COUNT; lane += 1)
        {
            const uint32_t width = ir_simd_lane_bits((IrSimdLane)lane);
            const uint32_t mask_type = ir_lane_mask(type, lane);
            for (uint32_t operation = 0; operation < sizeof(operations); operation += 1)
            {
                const uint32_t op = operations[operation];
                IrSimdAction action = {
                    .operation = (IrSimdOperation)model[operation],
                    .result = ir_simd_shape(op == IR_VCMP ? mask_type : type),
                    .operands = {
                        ir_simd_shape(op == IR_VSELECT ? mask_type : type),
                        op == IR_NOT ? IR_SIMD_NONE : ir_simd_shape(type),
                        op == IR_VSELECT ? ir_simd_shape(type) : IR_SIMD_NONE,
                    },
                    .lane = (IrSimdLane)lane,
                };
                if (ir_simd_action_valid(&action))
                {
                    for (uint32_t trial = 0; trial < 16; trial += 1)
                    {
                        const uint64_t mark = input->length;
                        IrSimdValue operands[3] = { 0 };
                        for (uint32_t element = 0; element < bits / width; element += 1)
                        {
                            const uint32_t at = (trial + element) & 15;
                            uint64_t a = ir_optimize_test_random(test);
                            uint64_t b = ir_optimize_test_random(test);
                            if (lane >= IR_SIMD_LANE_F32 && (trial & 1) != 0)
                            {
                                const uint64_t negative = (element & 1) != 0 ? UINT64_C(1) << (width - 1) : 0;
                                a = width == 32 ? exact_singles[at] : exact_doubles[at];
                                b = (width == 32 ? exact_singles[(at + trial) & 15] : exact_doubles[(at + trial) & 15]) ^ negative;
                            }
                            else if (lane >= IR_SIMD_LANE_F32)
                            {
                                a = width == 32 ? singles[at] : doubles[at];
                                b = width == 32 ? singles[(at + trial) & 15] : doubles[(at + trial) & 15];
                            }
                            else if (op == IR_SHL || op == IR_LSHR || op == IR_ASHR)
                            {
                                const uint64_t counts[] = { 0, width - 1, width, width + 1, UINT64_MAX, 1 };
                                b = counts[at % 6];
                            }
                            ir_simd_lane_write(operands + (op == IR_VSELECT ? 1 : 0), width, element, a);
                            ir_simd_lane_write(operands + (op == IR_VSELECT ? 2 : 1), width, element, b);
                        }
                        if (op == IR_VSELECT)
                        {
                            operands[0].words[0] = ir_optimize_test_random(test) & (UINT64_MAX >> (64 - ir_type_bits[mask_type]));
                        }
                        action.predicate = op == IR_VCMP ? (IrSimdPredicate)(trial % (lane >= IR_SIMD_LANE_F32 ? 6 : IR_PREDICATE_COUNT)) : IR_SIMD_EQ;
                        const IrSimdValue* arguments[3] = { operands, operands + 1, operands + 2 };
                        IrSimdValue expected = { 0 };
                        _mm_setcsr(UINT32_C(0x1f80));
                        const bool modeled = ir_simd_evaluate(&action, arguments, NULL, NULL, 0, &expected);
                        IrFunction f = { 0 };
                        const bool created = modeled && ir_optimize_test_simd_function(input, type, lane, op, action.predicate, operands, &expected, &f);
                        ir_optimize_test_expect(test, created, "SIMD fold fixture and independent model accept lane operation");
                        if (created)
                        {
                            const bool floating = lane >= IR_SIMD_LANE_F32 && (op == IR_VCMP || (op >= IR_FADD && op <= IR_FDIV));
                            const uint32_t kind = op == IR_VCMP ? 4 : op - IR_FADD;
                            const bool foldable = !floating || ir_optimize_test_simd_environment_free(&action, arguments, &expected, bits / width, width);
                            if (floating)
                            {
                                floating_folds[kind] += foldable;
                                floating_refusals[kind] += !foldable;
                            }
                            {
                                // A compiler embedded in another program must neither use nor leak its caller's FP state.
                                const uint32_t unusual_mxcsr = UINT32_C(0xffc0) | trial;
                                _mm_setcsr(unusual_mxcsr);
                                IrSimdValue folded = { 0 };
                                const bool ok = ir_optimize_simd_fold(&f, 3, operands, &folded);
                                const uint32_t restored_mxcsr = _mm_getcsr();
                                _mm_setcsr(UINT32_C(0x1f80));
                                ir_optimize_test_expect(test, ok == foldable && (!ok || memcmp(&folded, &expected, sizeof(folded)) == 0) && restored_mxcsr == unusual_mxcsr,
                                                        "SIMD fold folds what every environment agrees on, matching model, NaN payloads and caller MXCSR");
                            }
                            if (trial == 0 || trial == 7 || trial == 8)
                            {
                                ir_optimize_test_simd_rewrite(test, &f, vector, scratch, 7);
                                IrOptimizeResult result = { 0 };
                                IrOptimizeOptions options = ir_optimize_options();
                                const IrCheck check = ir_optimize(&f, vector, scratch, options, &result);
                                const IrFunction* out = &result.function;
                                const uint32_t ret = check.error == IR_OK ? out->instruction_count - 1 : 0;
                                const bool constant = check.error == IR_OK && out->op[out->a[ret]] == IR_CONST;
                                ir_optimize_test_expect(test, check.error == IR_OK && (foldable ? result.folded != 0 && constant : !constant),
                                                        "environment-dependent SIMD results remain live; other constants propagate");
                                arena_pop_to(vector, 0);
                            }
                        }
                        arena_pop_to(input, mark);
                    }
                }
            }
        }
    }
    _mm_setcsr(saved_mxcsr);
    for (uint32_t kind = 0; kind < 5; kind += 1)
    {
        ir_optimize_test_expect(test, floating_folds[kind] != 0 && floating_refusals[kind] != 0, "each floating lane operation both folds and refuses");
    }
}

// A random floating operand, mostly near 1.0 with few significant bits, so that many sums, products and quotients are
// exact; otherwise a special value, a subnormal or any exponent.
static uint64_t ir_optimize_test_simd_float_operand(IrOptimizeTest* test, uint32_t width)
{
    static const uint64_t specials[2][10] = {
        {
            0,
            UINT64_C(0x80000000),
            UINT64_C(0x7f800000),
            UINT64_C(0xff800000),
            UINT64_C(0x7fc00001),
            UINT64_C(0xff800002),
            1,
            UINT64_C(0x807fffff),
            UINT64_C(0x00800000),
            UINT64_C(0x7f7fffff),
        },
        {
            0,
            UINT64_C(0x8000000000000000),
            UINT64_C(0x7ff0000000000000),
            UINT64_C(0xfff0000000000000),
            UINT64_C(0x7ff8000000000001),
            UINT64_C(0xfff0000000000002),
            1,
            UINT64_C(0x800fffffffffffff),
            UINT64_C(0x0010000000000000),
            UINT64_C(0x7fefffffffffffff),
        },
    };
    const uint32_t precision = width == 32 ? 24 : 53;
    const uint64_t bias = width == 32 ? 127 : 1023;
    const uint64_t sign = UINT64_C(1) << (width - 1);
    const uint64_t random = ir_optimize_test_random(test);
    const uint64_t choice = random & 7;
    const uint64_t kept = (random >> 3) % precision;
    const uint64_t fraction = (ir_optimize_test_random(test) & ((UINT64_C(1) << (precision - 1)) - 1)) >> kept << kept;
    const uint64_t exponent = choice == 6 ? (random >> 10) % (2 * bias + 1) : choice == 5 ? 1 + (random >> 10) % 3 : bias - 6 + (random >> 10) % 13;
    uint64_t result = ((random >> 40) & 1) != 0 ? sign : 0;
    if (choice == 7)
    {
        result = specials[width == 64][(random >> 10) % 10];
    }
    else
    {
        result |= (exponent << (precision - 1)) | fraction;
    }
    return result;
}

// The optimizer and the model on single lane pairs, each repeated across a 16-byte vector so that the whole vector's
// verdict is the pair's.
static void ir_optimize_test_simd_float_pairs(IrOptimizeTest* test)
{
    static const uint8_t operations[] = {
        IR_FADD,
        IR_FSUB,
        IR_FMUL,
        IR_FDIV,
        IR_VCMP,
    };
    static const uint8_t model[] = {
        IR_SIMD_FADD,
        IR_SIMD_FSUB,
        IR_SIMD_FMUL,
        IR_SIMD_FDIV,
        IR_SIMD_COMPARE,
    };
    const uint32_t saved_mxcsr = _mm_getcsr();
    uint32_t folds = 0;
    uint32_t refusals = 0;
    for (uint32_t trial = 0; trial < 4096; trial += 1)
    {
        const uint32_t width = (trial & 1) != 0 ? 64 : 32;
        const uint32_t kind = (trial >> 1) % 5;
        const uint32_t op = operations[kind];
        const uint32_t predicate = (trial / 10) % 6;
        const uint64_t a = ir_optimize_test_simd_float_operand(test, width);
        const uint64_t b = (trial & 2) != 0 ? a ^ (ir_optimize_test_random(test) & 3) : ir_optimize_test_simd_float_operand(test, width);
        IrSimdValue operands[2] = { 0 };
        for (uint32_t lane = 0; lane < 128 / width; lane += 1)
        {
            ir_simd_lane_write(operands, width, lane, a);
            ir_simd_lane_write(operands + 1, width, lane, b);
        }
        const IrSimdAction action = {
            .operation = (IrSimdOperation)model[kind],
            .result = op == IR_VCMP ? IR_SIMD_M8 : IR_SIMD_V4I32,
            .operands = {
                IR_SIMD_V4I32,
                IR_SIMD_V4I32,
                IR_SIMD_NONE,
            },
            .predicate = op == IR_VCMP ? (IrSimdPredicate)predicate : IR_SIMD_EQ,
            .lane = width == 32 ? IR_SIMD_LANE_F32 : IR_SIMD_LANE_F64,
        };
        const IrSimdValue* arguments[3] = { operands, operands + 1, NULL };
        IrSimdValue expected = { 0 };
        _mm_setcsr(UINT32_C(0x1f80));
        const bool modeled = ir_simd_evaluate(&action, arguments, NULL, NULL, 0, &expected);
        const bool foldable = modeled && ir_optimize_test_simd_environment_free(&action, arguments, &expected, 128 / width, width);
        IrSimdValue folded = { 0 };
        _mm_setcsr(UINT32_C(0xffc0) | (trial & 0x3f));
        const bool ok = ir_optimize_simd_float(op, width, 128, predicate, _mm512_loadu_si512(operands[0].words), _mm512_loadu_si512(operands[1].words), &folded);
        const uint32_t restored = _mm_getcsr();
        _mm_setcsr(UINT32_C(0x1f80));
        folds += foldable;
        refusals += !foldable;
        ir_optimize_test_expect(test, modeled && ok == foldable && restored == (UINT32_C(0xffc0) | (trial & 0x3f)) && (!foldable || memcmp(&folded, &expected, sizeof(expected)) == 0),
                                "random floating lane pairs fold exactly what every environment agrees on");
    }
    _mm_setcsr(saved_mxcsr);
    ir_optimize_test_expect(test, folds > 512 && refusals > 512, "random floating lane pairs both fold and refuse");
}

// Put each boundary pair at both ends of a vector of exact lanes. Distinct background lanes expose misordered
// comparison bits and lost lanes, while a refusal anywhere must leave the entire result cell alone.
static void ir_optimize_test_simd_float_boundaries(IrOptimizeTest* test)
{
    static const uint8_t operations[] = { IR_FADD, IR_FSUB, IR_FMUL, IR_FDIV, IR_VCMP };
    static const IrSimdOperation model[] = { IR_SIMD_FADD, IR_SIMD_FSUB, IR_SIMD_FMUL, IR_SIMD_FDIV, IR_SIMD_COMPARE };
    const uint32_t saved = _mm_getcsr();
    IrSimdValue sentinel;
    memset(&sentinel, 0xa5, sizeof(sentinel));
    for (uint32_t width = 32; width <= 64; width *= 2)
    {
        const uint32_t precision = width == 32 ? 24 : 53;
        const uint64_t bias = width == 32 ? 127 : 1023;
        const uint64_t sign = UINT64_C(1) << (width - 1);
        const uint64_t smallest_normal = UINT64_C(1) << (precision - 1);
        const uint64_t infinity = (2 * bias + 1) << (precision - 1);
        const uint64_t signaling_nan = sign | infinity | 0x123;
        const uint64_t quiet_nan = infinity | (smallest_normal >> 1) | 0x456;
        const uint64_t one = bias << (precision - 1);
        const uint64_t two = one + smallest_normal;
        const uint64_t three = two + (smallest_normal >> 1);
        const uint64_t half = one - smallest_normal;
        const uint64_t half_ulp = (bias - precision) << (precision - 1);
        const uint64_t pairs[][2] = {
            { one, half_ulp },
            { one, one },
            { one, sign | one },
            { sign, 0 },
            { sign, sign },
            { 0, infinity },
            { infinity, infinity },
            { infinity, sign | infinity },
            { sign | one, 0 },
            { smallest_normal, half },
            { smallest_normal, two },
            { smallest_normal + 1, smallest_normal },
            { infinity - 1, two },
            { one, three },
            { signaling_nan, quiet_nan },
            { quiet_nan, signaling_nan },
            { one, signaling_nan },
            { smallest_normal - 1, quiet_nan },
            { smallest_normal - 1, 0 },
        };
        for (uint32_t type = IR_V4I32; type <= IR_V16I32; type += 1)
        {
            const uint32_t bits = ir_type_bits[type];
            const uint32_t lanes = bits / width;
            const IrSimdLane lane_kind = width == 32 ? IR_SIMD_LANE_F32 : IR_SIMD_LANE_F64;
            const IrSimdShape shape = ir_simd_shape(type);
            for (uint32_t kind = 0; kind < BUSTER_ARRAY_LENGTH(operations); kind += 1)
            {
                const uint32_t op = operations[kind];
                IrSimdAction action = {
                    .operation = model[kind],
                    .result = op == IR_VCMP ? ir_simd_shape(ir_lane_mask(type, lane_kind)) : shape,
                    .operands = { shape, shape, IR_SIMD_NONE },
                    .lane = lane_kind,
                };
                for (uint32_t trial = 0; trial < BUSTER_ARRAY_LENGTH(pairs); trial += 1)
                {
                    for (uint32_t end = 0; end < 2; end += 1)
                    {
                        IrSimdValue operands[2] = { 0 };
                        for (uint32_t lane = 0; lane < lanes; lane += 1)
                        {
                            ir_simd_lane_write(operands, width, lane, (lane & 1) != 0 ? three : one);
                            ir_simd_lane_write(operands + 1, width, lane, two);
                        }
                        const uint32_t boundary_lane = end * (lanes - 1);
                        ir_simd_lane_write(operands, width, boundary_lane, pairs[trial][0]);
                        ir_simd_lane_write(operands + 1, width, boundary_lane, pairs[trial][1]);
                        const IrSimdValue* arguments[3] = { operands, operands + 1, NULL };
                        const uint32_t predicate_count = op == IR_VCMP ? IR_GE + 1 : 1;
                        for (uint32_t predicate = 0; predicate < predicate_count; predicate += 1)
                        {
                            action.predicate = (IrSimdPredicate)predicate;
                            IrSimdValue expected = { 0 };
                            const bool modeled = ir_optimize_test_simd_model_under(ir_optimize_test_simd_mxcsr(0), &action, arguments, &expected);
                            const bool foldable = modeled && ir_optimize_test_simd_environment_free(&action, arguments, &expected, lanes, width);
                            const uint32_t caller = ir_optimize_test_simd_mxcsr(trial + predicate + end) | ((trial * 3 + predicate) & 0x3f);
                            _mm_setcsr(caller);
                            IrSimdValue folded = sentinel;
                            const bool accepted = ir_optimize_simd_float(op, width, bits, predicate, _mm512_loadu_si512(operands[0].words), _mm512_loadu_si512(operands[1].words), &folded);
                            const uint32_t preserved = _mm_getcsr();
                            const bool passed = modeled && accepted == foldable && preserved == caller &&
                                                memcmp(&folded, foldable ? &expected : &sentinel, sizeof(folded)) == 0;
                            if (!passed && test->failures < 8)
                            {
                                fprintf(stderr, "ir-optimize: packed float op=%u predicate=%u bits=%u width=%u case=%u lane=%u accepted=%d expected=%d\n",
                                        op, predicate, bits, width, trial, boundary_lane, accepted, foldable);
                            }
                            ir_optimize_test_expect(test, passed, "packed floating boundaries preserve exact bits, untouched refusals and caller MXCSR");
                        }
                    }
                }
            }
        }
    }
    _mm_setcsr(saved);
}

static float ir_optimize_test_bits_float(uint32_t bits)
{
    float value;
    memcpy(&value, &bits, sizeof(value));
    return value;
}

static double ir_optimize_test_bits_double(uint64_t bits)
{
    double value;
    memcpy(&value, &bits, sizeof(value));
    return value;
}

static uint64_t ir_optimize_test_float_bits(float value)
{
    uint32_t bits;
    memcpy(&bits, &value, sizeof(bits));
    return bits;
}

static uint64_t ir_optimize_test_double_bits(double value)
{
    uint64_t bits;
    memcpy(&bits, &value, sizeof(bits));
    return bits;
}

// #2720's oracle: one scalar operation by its own instruction with MXCSR set to `control`, in one asm statement that
// loads the control, runs the instruction, stores the status and restores the caller's MXCSR, so that no compiler can
// move the operation out of the environment. Returns the result's bits and sets `flags` to the six exception flags
// raised. A comparison's flags are its comis's; its truth is the operands' own, which matters only where no flag is
// raised (no NaN). A conversion to an integer converts to 64 bits, and a value outside the narrower target raises
// invalid, as the truncation the lowering emits would lose it.
static __attribute__((noinline)) uint64_t ir_optimize_test_float_hardware(uint32_t control, uint32_t op, uint32_t from, uint32_t to, uint32_t predicate, uint64_t a, uint64_t b, uint32_t* flags)
{
    const uint32_t saved = _mm_getcsr();
    uint32_t status = 0;
    __m128i x = _mm_cvtsi64_si128((int64_t)a);
    const __m128i y = _mm_cvtsi64_si128((int64_t)b);
    const bool single = (op == IR_SITOFP || op == IR_UITOFP ? to : from) == 32;
    const uint64_t sign_mask = UINT64_C(1) << (from - 1);
    const uint64_t source_mask = UINT64_MAX >> (64 - from);
    const int64_t signed_value = (int64_t)(((a & source_mask) ^ sign_mask) - sign_mask);
    const uint64_t unsigned_value = a & source_mask;
    uint64_t integer = 0;
    uint64_t result = 0;
    switch (op)
    {
        case IR_FADD:
            if (single)
            {
                __asm__ volatile("ldmxcsr %[control]\n\taddss %[y], %[x]\n\tstmxcsr %[status]\n\tldmxcsr %[saved]" : [x] "+x"(x), [status] "=m"(status) : [y] "x"(y), [control] "m"(control), [saved] "m"(saved));
            }
            else
            {
                __asm__ volatile("ldmxcsr %[control]\n\taddsd %[y], %[x]\n\tstmxcsr %[status]\n\tldmxcsr %[saved]" : [x] "+x"(x), [status] "=m"(status) : [y] "x"(y), [control] "m"(control), [saved] "m"(saved));
            }
            break;
        case IR_FSUB:
            if (single)
            {
                __asm__ volatile("ldmxcsr %[control]\n\tsubss %[y], %[x]\n\tstmxcsr %[status]\n\tldmxcsr %[saved]" : [x] "+x"(x), [status] "=m"(status) : [y] "x"(y), [control] "m"(control), [saved] "m"(saved));
            }
            else
            {
                __asm__ volatile("ldmxcsr %[control]\n\tsubsd %[y], %[x]\n\tstmxcsr %[status]\n\tldmxcsr %[saved]" : [x] "+x"(x), [status] "=m"(status) : [y] "x"(y), [control] "m"(control), [saved] "m"(saved));
            }
            break;
        case IR_FMUL:
            if (single)
            {
                __asm__ volatile("ldmxcsr %[control]\n\tmulss %[y], %[x]\n\tstmxcsr %[status]\n\tldmxcsr %[saved]" : [x] "+x"(x), [status] "=m"(status) : [y] "x"(y), [control] "m"(control), [saved] "m"(saved));
            }
            else
            {
                __asm__ volatile("ldmxcsr %[control]\n\tmulsd %[y], %[x]\n\tstmxcsr %[status]\n\tldmxcsr %[saved]" : [x] "+x"(x), [status] "=m"(status) : [y] "x"(y), [control] "m"(control), [saved] "m"(saved));
            }
            break;
        case IR_FDIV:
            if (single)
            {
                __asm__ volatile("ldmxcsr %[control]\n\tdivss %[y], %[x]\n\tstmxcsr %[status]\n\tldmxcsr %[saved]" : [x] "+x"(x), [status] "=m"(status) : [y] "x"(y), [control] "m"(control), [saved] "m"(saved));
            }
            else
            {
                __asm__ volatile("ldmxcsr %[control]\n\tdivsd %[y], %[x]\n\tstmxcsr %[status]\n\tldmxcsr %[saved]" : [x] "+x"(x), [status] "=m"(status) : [y] "x"(y), [control] "m"(control), [saved] "m"(saved));
            }
            break;
        case IR_FCMP:
            if (single)
            {
                __asm__ volatile("ldmxcsr %[control]\n\tcomiss %[y], %[x]\n\tstmxcsr %[status]\n\tldmxcsr %[saved]" : [status] "=m"(status) : [x] "x"(x), [y] "x"(y), [control] "m"(control), [saved] "m"(saved) : "cc");
            }
            else
            {
                __asm__ volatile("ldmxcsr %[control]\n\tcomisd %[y], %[x]\n\tstmxcsr %[status]\n\tldmxcsr %[saved]" : [status] "=m"(status) : [x] "x"(x), [y] "x"(y), [control] "m"(control), [saved] "m"(saved) : "cc");
            }
            break;
        case IR_SITOFP:
            x = _mm_setzero_si128();
            if (single)
            {
                __asm__ volatile("ldmxcsr %[control]\n\tcvtsi2ssq %[v], %[x]\n\tstmxcsr %[status]\n\tldmxcsr %[saved]" : [x] "+x"(x), [status] "=m"(status) : [v] "r"(signed_value), [control] "m"(control), [saved] "m"(saved));
            }
            else
            {
                __asm__ volatile("ldmxcsr %[control]\n\tcvtsi2sdq %[v], %[x]\n\tstmxcsr %[status]\n\tldmxcsr %[saved]" : [x] "+x"(x), [status] "=m"(status) : [v] "r"(signed_value), [control] "m"(control), [saved] "m"(saved));
            }
            break;
        case IR_UITOFP:
            x = _mm_setzero_si128();
            if (single)
            {
                __asm__ volatile("ldmxcsr %[control]\n\tvcvtusi2ssq %[v], %[x], %[x]\n\tstmxcsr %[status]\n\tldmxcsr %[saved]" : [x] "+x"(x), [status] "=m"(status) : [v] "r"(unsigned_value), [control] "m"(control), [saved] "m"(saved));
            }
            else
            {
                __asm__ volatile("ldmxcsr %[control]\n\tvcvtusi2sdq %[v], %[x], %[x]\n\tstmxcsr %[status]\n\tldmxcsr %[saved]" : [x] "+x"(x), [status] "=m"(status) : [v] "r"(unsigned_value), [control] "m"(control), [saved] "m"(saved));
            }
            break;
        case IR_FPTOSI:
            // The integer result is written before the final MXCSR memory operands are used.
            if (single)
            {
                __asm__ volatile("ldmxcsr %[control]\n\tcvttss2siq %[x], %[v]\n\tstmxcsr %[status]\n\tldmxcsr %[saved]" : [v] "=&r"(integer), [status] "=m"(status) : [x] "x"(x), [control] "m"(control), [saved] "m"(saved));
            }
            else
            {
                __asm__ volatile("ldmxcsr %[control]\n\tcvttsd2siq %[x], %[v]\n\tstmxcsr %[status]\n\tldmxcsr %[saved]" : [v] "=&r"(integer), [status] "=m"(status) : [x] "x"(x), [control] "m"(control), [saved] "m"(saved));
            }
            break;
        case IR_FPTOUI:
            if (single)
            {
                __asm__ volatile("ldmxcsr %[control]\n\tvcvttss2usiq %[x], %[v]\n\tstmxcsr %[status]\n\tldmxcsr %[saved]" : [v] "=&r"(integer), [status] "=m"(status) : [x] "x"(x), [control] "m"(control), [saved] "m"(saved));
            }
            else
            {
                __asm__ volatile("ldmxcsr %[control]\n\tvcvttsd2usiq %[x], %[v]\n\tstmxcsr %[status]\n\tldmxcsr %[saved]" : [v] "=&r"(integer), [status] "=m"(status) : [x] "x"(x), [control] "m"(control), [saved] "m"(saved));
            }
            break;
        case IR_FEXT:
            __asm__ volatile("ldmxcsr %[control]\n\tcvtss2sd %[x], %[x]\n\tstmxcsr %[status]\n\tldmxcsr %[saved]" : [x] "+x"(x), [status] "=m"(status) : [control] "m"(control), [saved] "m"(saved));
            break;
        default:
            __asm__ volatile("ldmxcsr %[control]\n\tcvtsd2ss %[x], %[x]\n\tstmxcsr %[status]\n\tldmxcsr %[saved]" : [x] "+x"(x), [status] "=m"(status) : [control] "m"(control), [saved] "m"(saved));
            break;
    }
    uint32_t raised = status & 0x3f;
    if (op == IR_FCMP)
    {
        const double left = single ? (double)ir_optimize_test_bits_float((uint32_t)a) : ir_optimize_test_bits_double(a);
        const double right = single ? (double)ir_optimize_test_bits_float((uint32_t)b) : ir_optimize_test_bits_double(b);
        const bool truths[] = { left == right, left != right, left < right, left <= right, left > right, left >= right };
        result = truths[predicate];
    }
    else if (op == IR_FPTOSI || op == IR_FPTOUI)
    {
        // A signed target holds [-2^(to-1), 2^(to-1)), an unsigned one [0, 2^to).
        const int64_t value = (int64_t)integer;
        const bool inside = op == IR_FPTOSI ? to == 64 || (value >= -(INT64_C(1) << (to - 1)) && value < (INT64_C(1) << (to - 1))) : to == 64 || integer < (UINT64_C(1) << to);
        raised |= inside ? 0 : 1;
        result = integer & (UINT64_MAX >> (64 - to));
    }
    else
    {
        const uint32_t bits = op == IR_FEXT ? 64 : op == IR_FTRUNC ? 32 : op == IR_SITOFP || op == IR_UITOFP ? to : from;
        result = (uint64_t)_mm_cvtsi128_si64(x) & (UINT64_MAX >> (64 - bits));
    }
    *flags = raised;
    return result;
}

// Whether the operation gives the same bits and raises no flag with each rounding and with FTZ and DAZ, and those bits.
static bool ir_optimize_test_float_oracle(uint32_t op, uint32_t from, uint32_t to, uint32_t predicate, uint64_t a, uint64_t b, uint64_t* value)
{
    static const uint32_t controls[] = {
        UINT32_C(0x1f80),
        UINT32_C(0x3f80),
        UINT32_C(0x5f80),
        UINT32_C(0x7f80),
        UINT32_C(0x9fc0),
    };
    bool result = true;
    for (uint32_t control = 0; control < BUSTER_ARRAY_LENGTH(controls); control += 1)
    {
        uint32_t flags = 0;
        const uint64_t bits = ir_optimize_test_float_hardware(controls[control], op, from, to, predicate, a, b, &flags);
        result = result && flags == 0 && (control == 0 || bits == *value);
        *value = control == 0 ? bits : *value;
    }
    return result;
}

static uint64_t ir_optimize_test_float_integer(IrOptimizeTest* test, uint32_t width)
{
    const uint64_t random = ir_optimize_test_random(test);
    const uint64_t value = ir_optimize_test_random(test) >> (random % 64);
    const uint64_t negated = (random & 64) != 0 ? ~value + 1 : value;
    return negated & (UINT64_MAX >> (64 - width));
}

// #2806's independent oracle is the packed instruction itself. Unused lanes of the complete input cells are zero,
// so the zmm operation has no additional exceptions when a fixture represents an xmm or ymm value. Each asm keeps
// the operation between loading its own MXCSR and restoring the caller's, including when clang optimizes the tests.
static __attribute__((noinline)) uint32_t ir_optimize_test_simd_numeric_hardware(uint32_t control, uint32_t op, uint32_t width, const IrSimdValue operands[3], IrSimdValue* value)
{
    const uint32_t saved = _mm_getcsr();
    uint32_t status = 0;
    __m512i a = _mm512_loadu_si512(operands[0].words);
    const __m512i b = _mm512_loadu_si512(operands[1].words);
    const __m512i c = _mm512_loadu_si512(operands[2].words);
    if (op == IR_FMA && width == 32)
    {
        __asm__ volatile("ldmxcsr %[control]\n\tvfmadd213ps %[c], %[b], %[a]\n\tstmxcsr %[status]\n\tldmxcsr %[saved]" : [a] "+v"(a), [status] "=m"(status) : [b] "v"(b), [c] "v"(c), [control] "m"(control), [saved] "m"(saved));
    }
    else if (op == IR_FMA)
    {
        __asm__ volatile("ldmxcsr %[control]\n\tvfmadd213pd %[c], %[b], %[a]\n\tstmxcsr %[status]\n\tldmxcsr %[saved]" : [a] "+v"(a), [status] "=m"(status) : [b] "v"(b), [c] "v"(c), [control] "m"(control), [saved] "m"(saved));
    }
    else if (op == IR_SITOFP && width == 32)
    {
        __asm__ volatile("ldmxcsr %[control]\n\tvcvtdq2ps %[a], %[a]\n\tstmxcsr %[status]\n\tldmxcsr %[saved]" : [a] "+v"(a), [status] "=m"(status) : [control] "m"(control), [saved] "m"(saved));
    }
    else if (op == IR_SITOFP)
    {
        __asm__ volatile("ldmxcsr %[control]\n\tvcvtqq2pd %[a], %[a]\n\tstmxcsr %[status]\n\tldmxcsr %[saved]" : [a] "+v"(a), [status] "=m"(status) : [control] "m"(control), [saved] "m"(saved));
    }
    else if (op == IR_UITOFP && width == 32)
    {
        __asm__ volatile("ldmxcsr %[control]\n\tvcvtudq2ps %[a], %[a]\n\tstmxcsr %[status]\n\tldmxcsr %[saved]" : [a] "+v"(a), [status] "=m"(status) : [control] "m"(control), [saved] "m"(saved));
    }
    else if (op == IR_UITOFP)
    {
        __asm__ volatile("ldmxcsr %[control]\n\tvcvtuqq2pd %[a], %[a]\n\tstmxcsr %[status]\n\tldmxcsr %[saved]" : [a] "+v"(a), [status] "=m"(status) : [control] "m"(control), [saved] "m"(saved));
    }
    else if (op == IR_FPTOSI && width == 32)
    {
        __asm__ volatile("ldmxcsr %[control]\n\tvcvttps2dq %[a], %[a]\n\tstmxcsr %[status]\n\tldmxcsr %[saved]" : [a] "+v"(a), [status] "=m"(status) : [control] "m"(control), [saved] "m"(saved));
    }
    else if (op == IR_FPTOSI)
    {
        __asm__ volatile("ldmxcsr %[control]\n\tvcvttpd2qq %[a], %[a]\n\tstmxcsr %[status]\n\tldmxcsr %[saved]" : [a] "+v"(a), [status] "=m"(status) : [control] "m"(control), [saved] "m"(saved));
    }
    else if (width == 32)
    {
        __asm__ volatile("ldmxcsr %[control]\n\tvcvttps2udq %[a], %[a]\n\tstmxcsr %[status]\n\tldmxcsr %[saved]" : [a] "+v"(a), [status] "=m"(status) : [control] "m"(control), [saved] "m"(saved));
    }
    else
    {
        __asm__ volatile("ldmxcsr %[control]\n\tvcvttpd2uqq %[a], %[a]\n\tstmxcsr %[status]\n\tldmxcsr %[saved]" : [a] "+v"(a), [status] "=m"(status) : [control] "m"(control), [saved] "m"(saved));
    }
    _mm512_storeu_si512(value->words, a);
    return status & 0x3f;
}

static bool ir_optimize_test_simd_numeric_oracle(uint32_t op, uint32_t width, uint32_t bits, const IrSimdValue operands[3], IrSimdValue* value)
{
    bool result = true;
    for (uint32_t environment = 0; environment < 16; environment += 1)
    {
        IrSimdValue observed = { 0 };
        const uint32_t flags = ir_optimize_test_simd_numeric_hardware(ir_optimize_test_simd_mxcsr(environment), op, width, operands, &observed);
        result = result && flags == 0 && (environment == 0 || memcmp(&observed, value, sizeof(observed)) == 0);
        if (environment == 0)
        {
            *value = observed;
        }
    }
    // Quiet NaNs may raise no flag, and an infinite addend may suppress an input denormal's exception. Neither is
    // admitted by the new folds: this is a semantic restriction independent of the instruction's observed flags.
    if (op != IR_SITOFP && op != IR_UITOFP)
    {
        const uint64_t sign = UINT64_C(1) << (width - 1);
        const uint64_t exponent = width == 32 ? UINT64_C(0x7f800000) : UINT64_C(0x7ff0000000000000);
        for (uint32_t operand = 0; operand < (op == IR_FMA ? 3u : 1u); operand += 1)
        {
            for (uint32_t lane = 0; lane < bits / width; lane += 1)
            {
                const uint64_t magnitude = ir_simd_lane_read(operands + operand, width, lane) & ~sign;
                result = result && magnitude <= exponent && (magnitude == 0 || (magnitude & exponent) != 0);
            }
        }
    }
    return result;
}

// Named boundary shapes for each opcode, inserted into the last lane of an otherwise exact vector. Their expected
// decisions are constants of the cases; the hardware independently checks both those decisions and every result bit.
static bool ir_optimize_test_simd_numeric_boundary(uint32_t op, uint32_t width, uint32_t trial, uint64_t operands[3])
{
    const uint32_t precision = width == 32 ? 24 : 53;
    const uint32_t bias = width == 32 ? 127 : 1023;
    const uint64_t sign = UINT64_C(1) << (width - 1);
    const uint64_t one = (uint64_t)bias << (precision - 1);
    const uint64_t two = (uint64_t)(bias + 1) << (precision - 1);
    const uint64_t three = two | (UINT64_C(1) << (precision - 2));
    const uint64_t half = (uint64_t)(bias - 1) << (precision - 1);
    const uint64_t infinity = (uint64_t)(2 * bias + 1) << (precision - 1);
    const uint64_t normal = UINT64_C(1) << (precision - 1);
    const uint64_t quiet = UINT64_C(1) << (precision - 2);
    bool fold = true;
    operands[0] = one;
    operands[1] = two;
    operands[2] = three;
    if (op == IR_FMA)
    {
        switch (trial)
        {
            case 0: break;
            case 1: operands[0] = one + 1; operands[1] = one - 2; operands[2] = one | sign; break;
            case 2: operands[1] = one; operands[2] = one | sign; fold = false; break;
            case 3: operands[0] = sign; operands[2] = sign; break;
            case 4: operands[0] = 0; operands[2] = sign; fold = false; break;
            case 5: operands[0] = infinity - 1; operands[1] = infinity - 1; operands[2] = infinity; break;
            case 6: operands[0] = infinity; operands[1] = 0; fold = false; break;
            case 7: operands[0] = infinity; operands[2] = infinity | sign; fold = false; break;
            case 8: operands[0] = infinity | quiet | 0x123; fold = false; break;
            case 9: operands[1] = infinity | 0x123; fold = false; break;
            case 10: operands[2] = infinity | quiet | 0x456; fold = false; break;
            case 11: operands[0] = 1; fold = false; break;
            case 12: operands[0] = normal; operands[1] = half; operands[2] = 0; fold = false; break;
            case 13: operands[0] = infinity - 1; operands[2] = 0; fold = false; break;
            case 14: operands[1] = one; operands[2] = (uint64_t)(bias - precision - 1) << (precision - 1); fold = false; break;
            case 15:
                operands[0] = (uint64_t)(bias + (width == 32 ? 64 : 512)) << (precision - 1);
                operands[1] = operands[0];
                operands[2] = sign | ((uint64_t)(2 * bias) << (precision - 1));
                break;
            case 16:
                operands[0] = (uint64_t)(bias - (width == 32 ? 74 : 537)) << (precision - 1);
                operands[1] = (uint64_t)(bias - (width == 32 ? 75 : 537)) << (precision - 1);
                operands[2] = normal;
                break;
            case 17: operands[1] = one; operands[2] = three | sign; break;
            case 18: operands[0] = sign; break;
            case 19: operands[0] = infinity | sign; operands[2] = infinity | sign; break;
            case 20: operands[0] = 1; operands[2] = infinity; fold = false; break;
            case 21: operands[1] = 1; operands[2] = infinity; fold = false; break;
            case 22: operands[0] = infinity; operands[2] = 1; fold = false; break;
            // The second factor alone a zero: the product's zero added to a zero of its sign, and to the other one.
            case 23: operands[1] = 0; operands[2] = 0; break;
            case 24: operands[1] = sign; operands[2] = sign; break;
            case 25: operands[1] = sign; operands[2] = 0; fold = false; break;
            default: break;
        }
    }
    else if (op == IR_SITOFP || op == IR_UITOFP)
    {
        const uint64_t mask = UINT64_MAX >> (64 - width);
        const uint64_t exact = UINT64_C(1) << precision;
        const uint64_t step = UINT64_C(1) << (width - precision);
        static const bool ordinary_folds[20] = {
            true, true, true, true, true, false, true, true, true, false,
            true, false, true, true, true, false, true, true, false, true,
        };
        const uint64_t values[20] = {
            0, 1, sign, mask, exact, exact + 1, exact + 2, exact - 1, mask - (step - 1), sign - 1,
            sign + step, sign + 1, mask - 16, 17, (exact >> 1) + 1, (exact << 2) + 3, exact << 2, step, sign - 3, mask - (step * 2 - 1),
        };
        operands[0] = values[trial];
        fold = ordinary_folds[trial] && !(op == IR_UITOFP && (trial == 3 || trial == 12));
    }
    else
    {
        const uint64_t signed_limit = (uint64_t)(bias + width - 1) << (precision - 1);
        const uint64_t unsigned_limit = (uint64_t)(bias + width) << (precision - 1);
        static const bool ordinary_folds[20] = {
            true, true, true, true, false, false, false, false, false, false,
            false, false, true, true, true, false, true, true, true, false,
        };
        const uint64_t values[20] = {
            0, sign, one, one | sign, half, half | sign, normal, 1, infinity, infinity | sign,
            infinity | quiet | 0x123, infinity | 0x456, signed_limit | sign, signed_limit, unsigned_limit - 1, unsigned_limit,
            signed_limit - 1, three, three | sign, one | quiet,
        };
        operands[0] = values[trial];
        fold = ordinary_folds[trial] && !(op == IR_FPTOUI && (trial == 3 || trial == 12 || trial == 18)) && !(op == IR_FPTOSI && (trial == 13 || trial == 14));
    }
    return fold;
}

static void ir_optimize_test_simd_numeric_rewrite(IrOptimizeTest* test, const IrFunction* f, bool fold, Arena* output, Arena* scratch)
{
    const uint32_t op = f->op[3];
    const uint32_t saved = _mm_getcsr();
    for (uint32_t pass = 0; pass < 2; pass += 1)
    {
        const uint64_t mark = output->length;
        const uint64_t scratch_mark = scratch->length;
        IrOptimizeOptions options = ir_optimize_options();
        options.passes = pass == 0 ? BUSTER_IR_OPTIMIZE_SCCP : BUSTER_IR_OPTIMIZE_SCCP | BUSTER_IR_OPTIMIZE_DCE | BUSTER_IR_OPTIMIZE_CFG;
        IrOptimizeResult optimized = { 0 };
        const uint32_t unusual = UINT32_C(0xffe5);
        _mm_setcsr(unusual);
        const IrCheck check = ir_optimize(f, output, scratch, options, &optimized);
        const uint32_t preserved = _mm_getcsr();
        _mm_setcsr(UINT32_C(0x1f80));
        uint32_t kept = 0;
        uint32_t returned = BUSTER_IR_NONE;
        for (uint32_t i = 0; check.error == IR_OK && i < optimized.function.instruction_count; i += 1)
        {
            kept += optimized.function.op[i] == op;
            returned = optimized.function.op[i] == IR_RET ? optimized.function.a[i] : returned;
        }
        const bool constant = returned < optimized.function.instruction_count && optimized.function.op[returned] == IR_CONST;
        ir_optimize_test_expect(test, check.error == IR_OK && kept == 1 && constant == fold && preserved == unusual,
                                "vector fma and conversions propagate exact constants and retain their effect rows and caller MXCSR");
        if (check.error == IR_OK)
        {
            const InterpreterResult before = ir_optimize_test_simd_run(f, NULL, 0, scratch);
            const InterpreterResult after = ir_optimize_test_simd_run(&optimized.function, NULL, 0, scratch);
            ir_optimize_test_expect(test, before.status == after.status && (before.status != INTERPRETER_OK || (before.value.low == after.value.low && before.value.high == after.value.high)) && scratch->length == scratch_mark,
                                    "vector fma and conversion rewrites preserve every result bit and arithmetic failure");
        }
        arena_pop_to(output, mark);
    }
    _mm_setcsr(saved);
}

static void ir_optimize_test_simd_numeric(IrOptimizeTest* test, Arena* input, Arena* output, Arena* scratch)
{
    static const uint8_t operations[] = {
        IR_FMA,
        IR_SITOFP,
        IR_UITOFP,
        IR_FPTOSI,
        IR_FPTOUI,
    };
    IrOptimizeTest generator = { .random = test->random ^ UINT64_C(0x2806f32f64) };
    const uint32_t saved = _mm_getcsr();
    for (uint32_t type = IR_V4I32; type <= IR_V16I32; type += 1)
    {
        const uint32_t bits = ir_type_bits[type];
        for (uint32_t width = 32; width <= 64; width *= 2)
        {
            const uint32_t lane = width == 32 ? IR_SIMD_LANE_F32 : IR_SIMD_LANE_F64;
            const uint32_t mask = ir_lane_mask(type, IR_SIMD_LANE_I8);
            for (uint32_t kind = 0; kind < BUSTER_ARRAY_LENGTH(operations); kind += 1)
            {
                const uint32_t op = operations[kind];
                const uint64_t mark = input->length;
                const IrSizes sizes = {
                    .instruction_count = 7,
                    .block_count = 1,
                    .vector_constant_count = 4,
                };
                IrFunction f = { 0 };
                const bool created = ir_create(input, &sizes, &f) == IR_OK;
                ir_optimize_test_expect(test, created, "vector fma and conversion fold fixture allocation");
                if (created)
                {
                    f.result_type = mask;
                    f.block_offsets[1] = 7;
                    ir_optimize_test_instruction(&f, 0, IR_VCONST, type, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
                    ir_optimize_test_instruction(&f, 1, IR_VCONST, type, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
                    ir_optimize_test_instruction(&f, 2, IR_VCONST, type, 2, BUSTER_IR_NONE, BUSTER_IR_NONE);
                    ir_optimize_test_instruction(&f, 3, op, type, 0, op == IR_FMA ? 1 : BUSTER_IR_NONE, op == IR_FMA ? 2 : BUSTER_IR_NONE);
                    f.flags[3] = lane;
                    ir_optimize_test_instruction(&f, 4, IR_VCONST, type, 3, BUSTER_IR_NONE, BUSTER_IR_NONE);
                    ir_optimize_test_instruction(&f, 5, IR_VCMP, mask, 3, 4, IR_EQ);
                    f.flags[5] = IR_SIMD_LANE_I8;
                    ir_optimize_test_instruction(&f, 6, IR_RET, IR_VOID, 5, BUSTER_IR_NONE, BUSTER_IR_NONE);
                    uint32_t folds = 0;
                    uint32_t refusals = 0;
                    const uint32_t boundaries = op == IR_FMA ? 26 : 20;
                    for (uint32_t trial = 0; trial < boundaries + 512; trial += 1)
                    {
                        IrSimdValue operands[3] = { 0 };
                        bool boundary_fold = false;
                        for (uint32_t element = 0; element < bits / width; element += 1)
                        {
                            uint64_t values[3] = { 0 };
                            if (trial < boundaries)
                            {
                                boundary_fold = ir_optimize_test_simd_numeric_boundary(op, width, element + 1 == bits / width ? trial : 0, values);
                            }
                            else
                            {
                                values[0] = op == IR_SITOFP || op == IR_UITOFP ? ir_optimize_test_float_integer(&generator, width) : ir_optimize_test_simd_float_operand(&generator, width);
                                values[1] = ir_optimize_test_simd_float_operand(&generator, width);
                                values[2] = ir_optimize_test_simd_float_operand(&generator, width);
                            }
                            for (uint32_t operand = 0; operand < (op == IR_FMA ? 3u : 1u); operand += 1)
                            {
                                ir_simd_lane_write(operands + operand, width, element, values[operand]);
                            }
                        }
                        IrSimdValue expected = { 0 };
                        const bool fold = ir_optimize_test_simd_numeric_oracle(op, width, bits, operands, &expected);
                        if (trial < boundaries)
                        {
                            ir_optimize_test_expect(test, fold == boundary_fold, "packed hardware confirms the explicit fma and conversion fold boundaries");
                        }
                        const uint32_t environments = op == IR_FMA && trial < boundaries ? 16 : 1;
                        for (uint32_t environment = 0; environment < environments; environment += 1)
                        {
                            IrSimdValue folded;
                            memset(&folded, 0xa5, sizeof(folded));
                            const IrSimdValue untouched = folded;
                            const uint32_t control = ir_optimize_test_simd_mxcsr(environments == 16 ? environment : trial & 15);
                            const uint32_t unusual = control | ((trial / 16 + environment) & 0x3f);
                            _mm_setcsr(unusual);
                            const bool accepted = ir_optimize_simd_fold(&f, 3, operands, &folded);
                            const uint32_t preserved = _mm_getcsr();
                            _mm_setcsr(UINT32_C(0x1f80));
                            ir_optimize_test_expect(test, accepted == fold && memcmp(&folded, fold ? &expected : &untouched, sizeof(folded)) == 0 && preserved == unusual,
                                                    "vector fma and conversions fold exactly the quiet environment-independent hardware results");
                        }
                        if (trial < boundaries + 4)
                        {
                            memcpy(f.vector_constants, operands, sizeof(operands));
                            f.vector_constants[3] = expected;
                            ir_optimize_test_simd_numeric_rewrite(test, &f, fold, output, scratch);
                        }
                        folds += fold;
                        refusals += !fold;
                    }
                    ir_optimize_test_expect(test, folds != 0 && refusals != 0, "each vector fma or conversion folds and refuses at every width");
                }
                arena_pop_to(input, mark);
            }
        }
    }
    _mm_setcsr(saved);
}

// #2720: SCCP's scalar floating operations and conversions on random operands against the hardware. Each must fold
// exactly where the oracle finds the same bits and no flag in every environment and no operand is a NaN, to those bits;
// and the interpreter must give the same before and after.
static void ir_optimize_test_scalar_floats(IrOptimizeTest* test, Arena* input, Arena* output, Arena* scratch)
{
    static const uint8_t operations[] = {
        IR_FADD,
        IR_FSUB,
        IR_FMUL,
        IR_FDIV,
        IR_FCMP,
        IR_SITOFP,
        IR_UITOFP,
        IR_FPTOSI,
        IR_FPTOUI,
        IR_FEXT,
        IR_FTRUNC,
    };
    static const uint8_t integers[] = {
        IR_I8,
        IR_I16,
        IR_I32,
        IR_I64,
    };
    uint32_t folds[BUSTER_ARRAY_LENGTH(operations)] = { 0 };
    uint32_t refusals[BUSTER_ARRAY_LENGTH(operations)] = { 0 };
    // A stream of its own, so that the fixtures the shared stream generates after this test, and their frozen digests,
    // stay as they were.
    const uint64_t shared = test->random;
    test->random = UINT64_C(0x2720f10a7c0ffee5);
    for (uint32_t trial = 0; trial < 22000; trial += 1)
    {
        const uint32_t kind = trial % BUSTER_ARRAY_LENGTH(operations);
        const uint32_t op = operations[kind];
        const uint64_t random = ir_optimize_test_random(test);
        const uint32_t floating = (random & 1) != 0 ? IR_F64 : IR_F32;
        const uint32_t integer = integers[(random >> 1) & 3];
        const bool binary = kind <= 4;
        const uint32_t source = op == IR_SITOFP || op == IR_UITOFP ? integer : op == IR_FEXT ? IR_F32 : op == IR_FTRUNC ? IR_F64 : floating;
        const uint32_t target = op == IR_FCMP ? IR_I1 : op == IR_FPTOSI || op == IR_FPTOUI ? integer : op == IR_FEXT ? IR_F64 : op == IR_FTRUNC ? IR_F32 : floating;
        const uint32_t from = ir_type_bits[source];
        const uint32_t to = ir_type_bits[target];
        const uint32_t predicate = (uint32_t)(random >> 3) % 6;
        uint64_t a = source <= IR_I64 ? ir_optimize_test_float_integer(test, from) : ir_optimize_test_simd_float_operand(test, from);
        if ((op == IR_FPTOSI || op == IR_FPTOUI) && (random & 32) != 0)
        {
            // An integral value about half the time, near and past the targets' bounds.
            const double whole = (double)(int64_t)ir_optimize_test_float_integer(test, 64);
            a = floating == IR_F64 ? ir_optimize_test_double_bits(whole) : ir_optimize_test_float_bits((float)whole);
        }
        if (op == IR_FTRUNC && (random & 32) != 0)
        {
            a = ir_optimize_test_double_bits((double)ir_optimize_test_bits_float((uint32_t)ir_optimize_test_simd_float_operand(test, 32)));
        }
        const uint64_t b = !binary ? 0 : (random & 64) != 0 ? a ^ (ir_optimize_test_random(test) & 3) : ir_optimize_test_simd_float_operand(test, from);
        const uint64_t exponent = from == 32 ? UINT64_C(0x7f800000) : UINT64_C(0x7ff0000000000000);
        const uint64_t magnitude = from == 32 ? UINT64_C(0x7fffffff) : UINT64_C(0x7fffffffffffffff);
        const bool nan = source >= IR_F32 && ((a & magnitude) > exponent || (binary && (b & magnitude) > exponent));
        uint64_t expected_value = 0;
        const bool expected = ir_optimize_test_float_oracle(op, from, to, predicate, a, b, &expected_value) && !nan;
        const uint64_t mark = input->length;
        const uint32_t count = binary ? 4 : 3;
        const IrSizes sizes = {
            .instruction_count = count,
            .block_count = 1,
            .constant_count = binary ? 2 : 1,
        };
        IrFunction f = { 0 };
        const bool created = ir_create(input, &sizes, &f) == IR_OK;
        ir_optimize_test_expect(test, created, "scalar floating fixture allocation");
        if (created)
        {
            f.result_type = (uint8_t)target;
            f.block_offsets[1] = count;
            f.constants[0].low = a;
            ir_optimize_test_instruction(&f, 0, IR_CONST, (uint8_t)source, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
            if (binary)
            {
                f.constants[1].low = b;
                ir_optimize_test_instruction(&f, 1, IR_CONST, (uint8_t)source, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
                ir_optimize_test_instruction(&f, 2, (uint8_t)op, (uint8_t)target, 0, 1, op == IR_FCMP ? predicate : BUSTER_IR_NONE);
            }
            else
            {
                ir_optimize_test_instruction(&f, 1, (uint8_t)op, (uint8_t)target, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
            }
            ir_optimize_test_instruction(&f, count - 1, IR_RET, IR_VOID, count - 2, BUSTER_IR_NONE, BUSTER_IR_NONE);
            const uint64_t output_mark = output->length;
            IrOptimizeOptions options = ir_optimize_options();
            IrOptimizeResult optimized = { 0 };
            const IrCheck check = ir_optimize(&f, output, scratch, options, &optimized);
            bool kept = false;
            uint32_t returned = BUSTER_IR_NONE;
            for (uint32_t i = 0; check.error == IR_OK && i < optimized.function.instruction_count; i += 1)
            {
                kept = kept || optimized.function.op[i] == op;
                returned = optimized.function.op[i] == IR_RET ? optimized.function.a[i] : returned;
            }
            const bool constant = returned < optimized.function.instruction_count && optimized.function.op[returned] == IR_CONST;
            const IrConstant folded = constant ? optimized.function.constants[optimized.function.a[returned]] : (IrConstant){ 0 };
            ir_optimize_test_expect(test, check.error == IR_OK && kept == !expected && (!expected || (constant && folded.low == expected_value && folded.high == 0)),
                                    "scalar floating operations fold exactly where every environment gives their bits and no flag");
            if (check.error == IR_OK)
            {
                const uint64_t scratch_mark = scratch->length;
                const InterpreterResult before = ir_optimize_test_simd_run(&f, NULL, 0, scratch);
                const InterpreterResult after = ir_optimize_test_simd_run(&optimized.function, NULL, 0, scratch);
                ir_optimize_test_expect(test, before.status == after.status && (before.status != INTERPRETER_OK || (before.value.low == after.value.low && before.value.high == after.value.high)),
                                        "scalar floating folds keep the interpreter's results");
                arena_pop_to(scratch, scratch_mark);
            }
            folds[kind] += expected;
            refusals[kind] += !expected;
            arena_pop_to(output, output_mark);
        }
        arena_pop_to(input, mark);
    }
    test->random = shared;
    for (uint32_t kind = 0; kind < BUSTER_ARRAY_LENGTH(operations); kind += 1)
    {
        ir_optimize_test_expect(test, folds[kind] > 16 && refusals[kind] > 16, "each scalar floating operation both folds and refuses");
    }
}

static void ir_optimize_test_simd_flow(IrOptimizeTest* test, Arena* input, Arena* vector, Arena* scalar, Arena* scratch)
{
    const uint64_t mark = input->length;
    const IrSizes sizes = {
        .instruction_count = 11,
        .block_count = 4,
        .vector_constant_count = 2,
        .parameter_count = 1,
        .extra_count = 4,
    };
    IrFunction f = { 0 };
    const bool created = ir_create(input, &sizes, &f) == IR_OK;
    ir_optimize_test_expect(test, created, "SIMD lattice phi and bitcast fixture allocation");
    if (created)
    {
        f.result_type = IR_I128;
        f.parameter_types[0] = IR_I1;
        const uint32_t offsets[] = { 0, 4, 5, 6, 11 };
        memcpy(f.block_offsets, offsets, sizeof(offsets));
        f.vector_constants[0] = (IrSimdValue){ .words = { UINT64_C(0x0123456789abcdef), UINT64_C(0xfedcba9876543210) } };
        f.vector_constants[1] = f.vector_constants[0];
        const uint32_t incoming[] = { 1, 0, 2, 1 };
        memcpy(f.extra, incoming, sizeof(incoming));
        ir_optimize_test_instruction(&f, 0, IR_VCONST, IR_V4I32, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_optimize_test_instruction(&f, 1, IR_VCONST, IR_V4I32, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_optimize_test_instruction(&f, 2, IR_PARAM, IR_I1, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_optimize_test_instruction(&f, 3, IR_CBR, IR_VOID, 2, 1, 2);
        ir_optimize_test_instruction(&f, 4, IR_BR, IR_VOID, 3, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_optimize_test_instruction(&f, 5, IR_BR, IR_VOID, 3, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_optimize_test_instruction(&f, 6, IR_PHI, IR_V4I32, 0, 2, BUSTER_IR_NONE);
        ir_optimize_test_instruction(&f, 7, IR_BITCAST, IR_I128, 6, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_optimize_test_instruction(&f, 8, IR_BITCAST, IR_V4I32, 7, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_optimize_test_instruction(&f, 9, IR_BITCAST, IR_I128, 8, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_optimize_test_instruction(&f, 10, IR_RET, IR_VOID, 9, BUSTER_IR_NONE, BUSTER_IR_NONE);
        for (uint32_t distinct = 0; distinct < 2; distinct += 1)
        {
            f.vector_constants[1].words[1] ^= distinct;
            for (uint32_t passes = 0; passes < 16; passes += 1)
            {
                ir_optimize_test_simd_rewrite(test, &f, vector, scratch, passes);
            }
        }
        // An ordinary scalar select with an unknown predicate must also compare all vector words.
        f.op[6] = IR_SELECT;
        f.a[6] = 2;
        f.b[6] = 0;
        f.c[6] = 1;
        ir_optimize_test_simd_rewrite(test, &f, vector, scratch, 7);
        const uint64_t scratch_mark = scratch->length;
        IrOptimizeWork work = { 0 };
        const IrCheck prepared = ir_optimize_prepare(&work, &f, vector, scratch, true);
        ir_optimize_test_expect(test, prepared.error == IR_OK && work.vector_indices == NULL && work.vector_values == NULL,
                                "wide lattice storage is absent until a SIMD transfer");
        if (prepared.error == IR_OK)
        {
            Arena tiny = *scratch;
            tiny.capacity = tiny.length;
            work.scratch = &tiny;
            ir_optimize_test_expect(test, !ir_optimize_simd_storage(&work) && work.simd_error == IR_ERROR_MEMORY,
                                    "sparse SIMD lattice allocation failure is explicit");
        }
        arena_pop_to(scratch, scratch_mark);
    }
    arena_pop_to(input, mark);
}

static void ir_optimize_test_simd_loop(IrOptimizeTest* test, Arena* input, Arena* vector, Arena* scalar, Arena* scratch)
{
    const uint64_t mark = input->length;
    const IrSizes sizes = {
        .instruction_count = 14,
        .block_count = 3,
        .constant_count = 3,
        .vector_constant_count = 2,
        .extra_count = 8,
    };
    IrFunction f = { 0 };
    const bool created = ir_create(input, &sizes, &f) == IR_OK;
    ir_optimize_test_expect(test, created, "changing SIMD loop-phi fixture allocation");
    if (created)
    {
        f.result_type = IR_I128;
        const uint32_t offsets[] = { 0, 6, 12, 14 };
        const uint32_t incoming[] = { 0, 0, 1, 8, 0, 2, 1, 9 };
        memcpy(f.block_offsets, offsets, sizeof(offsets));
        memcpy(f.extra, incoming, sizeof(incoming));
        memset(f.vector_constants[1].words, 1, 16);
        f.constants[1].low = 1;
        f.constants[2].low = 3;
        ir_optimize_test_instruction(&f, 0, IR_VCONST, IR_V4I32, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_optimize_test_instruction(&f, 1, IR_VCONST, IR_V4I32, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
        for (uint32_t i = 2; i < 5; i += 1)
        {
            ir_optimize_test_instruction(&f, i, IR_CONST, IR_I64, i - 2, BUSTER_IR_NONE, BUSTER_IR_NONE);
        }
        ir_optimize_test_instruction(&f, 5, IR_BR, IR_VOID, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_optimize_test_instruction(&f, 6, IR_PHI, IR_V4I32, 0, 2, BUSTER_IR_NONE);
        ir_optimize_test_instruction(&f, 7, IR_PHI, IR_I64, 4, 2, BUSTER_IR_NONE);
        ir_optimize_test_instruction(&f, 8, IR_ADD, IR_V4I32, 6, 1, BUSTER_IR_NONE);
        f.flags[8] = IR_SIMD_LANE_I8;
        ir_optimize_test_instruction(&f, 9, IR_ADD, IR_I64, 7, 3, BUSTER_IR_NONE);
        ir_optimize_test_instruction(&f, 10, IR_ICMP, IR_I1, 9, 4, IR_LT);
        ir_optimize_test_instruction(&f, 11, IR_CBR, IR_VOID, 10, 1, 2);
        ir_optimize_test_instruction(&f, 12, IR_BITCAST, IR_I128, 8, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_optimize_test_instruction(&f, 13, IR_RET, IR_VOID, 12, BUSTER_IR_NONE, BUSTER_IR_NONE);
        for (uint32_t passes = 0; passes < 16; passes += 1)
        {
            ir_optimize_test_simd_rewrite(test, &f, vector, scratch, passes);
        }
    }
    arena_pop_to(input, mark);
}

static void ir_optimize_test_simd_splats(IrOptimizeTest* test, Arena* input, Arena* vector, Arena* scalar, Arena* scratch)
{
    static const uint8_t sources[] = { IR_I8, IR_I16, IR_I32, IR_I64, IR_F32, IR_F64 };
    for (uint32_t type = IR_V4I32; type <= IR_V16I32; type += 1)
    {
        for (uint32_t source = 0; source < sizeof(sources); source += 1)
        {
            const uint64_t mark = input->length;
            const uint32_t scalar_type = sources[source];
            const uint32_t bits = ir_type_bits[scalar_type];
            const uint64_t word = (source == 4 ? UINT64_C(0x7f800123) : source == 5 ? UINT64_C(0x7ff0000000000456) : UINT64_C(0xfedcba9876543210)) & (UINT64_MAX >> (64 - bits));
            const uint32_t mask = ir_lane_mask(type, IR_SIMD_LANE_I8);
            const IrSizes sizes = {
                .instruction_count = 5,
                .block_count = 1,
                .constant_count = 1,
                .vector_constant_count = 1,
            };
            IrFunction f = { 0 };
            const bool created = ir_create(input, &sizes, &f) == IR_OK;
            ir_optimize_test_expect(test, created, "constant splat optimizer fixture allocation");
            if (created)
            {
                f.result_type = mask;
                f.block_offsets[1] = 5;
                f.constants[0].low = word;
                // Independent expected bytes, including signaling-NaN payloads: a splat performs no arithmetic.
                const uint32_t bytes = ir_type_bits[type] / 8;
                for (uint32_t byte = 0; byte < bytes; byte += 1)
                {
                    const uint8_t value = (uint8_t)(word >> (8 * (byte % (bits / 8))));
                    f.vector_constants[0].words[byte / 8] |= (uint64_t)value << (8 * (byte & 7));
                }
                ir_optimize_test_instruction(&f, 0, IR_CONST, scalar_type, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
                ir_optimize_test_instruction(&f, 1, IR_INTRINSIC, type, 0, BUSTER_IR_NONE, BUSTER_IR_INTRINSIC_SPLAT);
                ir_optimize_test_instruction(&f, 2, IR_VCONST, type, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
                ir_optimize_test_instruction(&f, 3, IR_VCMP, mask, 1, 2, IR_EQ);
                f.flags[3] = IR_SIMD_LANE_I8;
                ir_optimize_test_instruction(&f, 4, IR_RET, IR_VOID, 3, BUSTER_IR_NONE, BUSTER_IR_NONE);
                ir_optimize_test_simd_rewrite(test, &f, vector, scratch, 7);
                IrOptimizeResult result = { 0 };
                IrOptimizeOptions options = ir_optimize_options();
                const IrCheck check = ir_optimize(&f, vector, scratch, options, &result);
                ir_optimize_test_expect(test, check.error == IR_OK && result.function.instruction_count == 2 && result.function.op[0] == IR_CONST,
                                        "constant unary splat folds through lane comparison without reading absent b");
                arena_pop_to(vector, 0);
            }
            arena_pop_to(input, mark);
        }
    }
}

// The width changes (#1840): SCCP folds a constant insert, the extract of its inserted part and the extract of a widen's
// zeros past its operand, by both paths, through a comparison with the values written out, to its constant mask; and
// keeps an extract of another part apart from one whose value differs.
static void ir_optimize_test_simd_widths(IrOptimizeTest* test, Arena* input, Arena* vector, Arena* scalar, Arena* scratch)
{
    for (uint32_t part = 0; part < 4; part += 1)
    {
        const uint64_t mark = input->length;
        const IrSizes sizes = { .instruction_count = 12, .block_count = 1, .vector_constant_count = 3 };
        IrFunction f = { 0 };
        const bool created = ir_create(input, &sizes, &f) == IR_OK;
        ir_optimize_test_expect(test, created, "constant width change optimizer fixture allocation");
        if (created)
        {
            f.result_type = IR_M16;
            f.block_offsets[1] = 12;
            for (uint32_t w = 0; w < 8; w += 1)
            {
                f.vector_constants[0].words[w] = UINT64_C(0x0123456789abcdef) * (w + 3);
            }
            f.vector_constants[1].words[0] = UINT64_C(0xfeedfacecafebeef);
            f.vector_constants[1].words[1] = UINT64_C(0x0badf00d8badf00d);
            ir_optimize_test_instruction(&f, 0, IR_VCONST, IR_V16I32, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
            ir_optimize_test_instruction(&f, 1, IR_VCONST, IR_V4I32, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
            ir_optimize_test_instruction(&f, 2, IR_INTRINSIC, IR_V16I32, 0, 1, BUSTER_IR_INTRINSIC_INSERT);
            f.flags[2] = (uint8_t)part;
            ir_optimize_test_instruction(&f, 3, IR_INTRINSIC, IR_V4I32, 2, BUSTER_IR_NONE, BUSTER_IR_INTRINSIC_EXTRACT);
            f.flags[3] = (uint8_t)part;
            // The inserted part back, equal to the constant inserted, every byte.
            ir_optimize_test_instruction(&f, 4, IR_VCMP, IR_M16, 3, 1, IR_EQ);
            f.flags[4] = IR_SIMD_LANE_I8;
            // A widen's part 1 is zeros: equal to the zero constant.
            ir_optimize_test_instruction(&f, 5, IR_INTRINSIC, IR_V8I32, 1, BUSTER_IR_NONE, BUSTER_IR_INTRINSIC_WIDEN);
            ir_optimize_test_instruction(&f, 6, IR_INTRINSIC, IR_V4I32, 5, BUSTER_IR_NONE, BUSTER_IR_INTRINSIC_EXTRACT);
            f.flags[6] = 1;
            ir_optimize_test_instruction(&f, 7, IR_VCONST, IR_V4I32, 2, BUSTER_IR_NONE, BUSTER_IR_NONE);
            ir_optimize_test_instruction(&f, 8, IR_VCMP, IR_M16, 6, 7, IR_EQ);
            f.flags[8] = IR_SIMD_LANE_I8;
            // Another part of the insert's result is the first constant's, which differs from the inserted one.
            ir_optimize_test_instruction(&f, 9, IR_INTRINSIC, IR_V4I32, 2, BUSTER_IR_NONE, BUSTER_IR_INTRINSIC_EXTRACT);
            f.flags[9] = (uint8_t)((part + 1) & 3);
            ir_optimize_test_instruction(&f, 10, IR_VCMP, IR_M16, 9, 3, IR_NE);
            f.flags[10] = IR_SIMD_LANE_I8;
            // Its bytes against the inserted ones, written out.
            uint64_t differ = 0;
            for (uint32_t byte = 0; byte < 16; byte += 1)
            {
                const uint32_t at = ((part + 1) & 3) * 16 + byte;
                const uint8_t mine = (uint8_t)(f.vector_constants[0].words[at / 8] >> (8 * (at & 7)));
                const uint8_t inserted = (uint8_t)(f.vector_constants[1].words[byte / 8] >> (8 * (byte & 7)));
                differ |= (uint64_t)(mine != inserted) << byte;
            }
            ir_optimize_test_instruction(&f, 11, IR_RET, IR_VOID, 4, BUSTER_IR_NONE, BUSTER_IR_NONE);
            ir_optimize_test_simd_rewrite(test, &f, vector, scratch, 7);
            IrOptimizeResult result = { 0 };
            IrOptimizeOptions options = ir_optimize_options();
            IrCheck check = ir_optimize(&f, vector, scratch, options, &result);
            ir_optimize_test_expect(test, check.error == IR_OK && result.function.instruction_count == 2 && result.function.op[0] == IR_CONST && result.function.constants[0].low == 0xffff,
                                    "a constant insert's inserted part folds to its every-lane-equal mask");
            arena_pop_to(vector, 0);
            f.a[11] = 8;
            check = ir_optimize(&f, vector, scratch, options, &result);
            ir_optimize_test_expect(test, check.error == IR_OK && result.function.instruction_count == 2 && result.function.op[0] == IR_CONST && result.function.constants[0].low == 0xffff,
                                    "a widen's zeros past its operand fold");
            arena_pop_to(vector, 0);
            f.a[11] = 10;
            check = ir_optimize(&f, vector, scratch, options, &result);
            ir_optimize_test_expect(test, check.error == IR_OK && result.function.instruction_count == 2 && result.function.op[0] == IR_CONST && result.function.constants[0].low == differ && differ != 0,
                                    "another part's extract keeps its own value");
            arena_pop_to(vector, 0);
        }
        arena_pop_to(input, mark);
    }
}

// The permutes and the conversions (#1840): each kind of constant vectors compared with another, folded by both SCCP
// paths alike and to the interpreter's value of the original (ir_optimize_test_simd_rewrite), at each width and a valid
// flags byte, and to a constant.
static void ir_optimize_test_simd_permutes(IrOptimizeTest* test, Arena* input, Arena* vector, Arena* scalar, Arena* scratch)
{
    // The conversions (#1840) after them: extend's of each width from its own (bytes to words, signed; words to
    // quadwords; doublewords to quadwords, signed) and truncate's of a 16-byte vector into one (words to bytes, unsigned
    // saturation), the only one whose source is its own type.
    static const uint8_t flags[6][3] = { { 0, 1, 3 }, { 0, 0, 0 }, { 0x21, 0x33, 0x2b }, { 0, 2, 0xb1 }, { 0x14, 0x0d, 0x1e }, { 0x21, 0, 0 } };
    for (uint32_t kind = 0; kind < 6; kind += 1)
    {
        for (uint32_t width = kind == 3 ? 1 : 0; width < (kind == 5 ? 1u : 3u); width += 1)
        {
            const uint64_t mark = input->length;
            const IrSizes sizes = { .instruction_count = 6, .block_count = 1, .vector_constant_count = 3 };
            IrFunction f = { 0 };
            if (ir_create(input, &sizes, &f) != IR_OK)
            {
                ir_optimize_test_expect(test, false, "constant permute optimizer fixture allocation");
                continue;
            }
            const IrType type = (IrType)(IR_V4I32 + width);
            const uint32_t mask = ir_lane_mask(type, IR_SIMD_LANE_I8);
            f.result_type = (uint8_t)mask;
            f.block_offsets[1] = 6;
            for (uint32_t w = 0; w < (2u << width); w += 1)
            {
                f.vector_constants[0].words[w] = UINT64_C(0x8796a5b4c3d2e1f0) * (w + 1);
                f.vector_constants[1].words[w] = UINT64_C(0x0f1e2d3c4b5a6978) ^ (w * UINT64_C(0x0101010101010101));
                f.vector_constants[2].words[w] = UINT64_C(0x5555aaaa3333cccc) + w;
            }
            ir_optimize_test_instruction(&f, 0, IR_VCONST, type, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
            ir_optimize_test_instruction(&f, 1, IR_VCONST, type, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
            ir_optimize_test_instruction(&f, 2, IR_INTRINSIC, type, 0, kind < 4 ? 1 : BUSTER_IR_NONE, BUSTER_IR_INTRINSIC_PERMUTE + kind);
            f.flags[2] = flags[kind][width];
            ir_optimize_test_instruction(&f, 3, IR_VCONST, type, 2, BUSTER_IR_NONE, BUSTER_IR_NONE);
            ir_optimize_test_instruction(&f, 4, IR_VCMP, mask, 2, 3, IR_ULT);
            f.flags[4] = IR_SIMD_LANE_I8;
            ir_optimize_test_instruction(&f, 5, IR_RET, IR_VOID, 4, BUSTER_IR_NONE, BUSTER_IR_NONE);
            ir_optimize_test_simd_rewrite(test, &f, vector, scratch, 7);
            IrOptimizeResult result = { 0 };
            IrOptimizeOptions options = ir_optimize_options();
            const IrCheck check = ir_optimize(&f, vector, scratch, options, &result);
            ir_optimize_test_expect(test, check.error == IR_OK && result.function.instruction_count == 2 && result.function.op[0] == IR_CONST,
                                    "a constant permute folds through a comparison");
            arena_pop_to(vector, 0);
            arena_pop_to(input, mark);
        }
    }
}

// The shifts by a scalar count (#1840): a constant vector shifted by a constant count, each shift and lanes' size at each
// width, by counts below and past the lanes' bits, compared with another constant: folded by both SCCP paths alike and
// to the interpreter's value of the original (ir_optimize_test_simd_rewrite), and to a constant.
static void ir_optimize_test_simd_shifts(IrOptimizeTest* test, Arena* input, Arena* vector, Arena* scalar, Arena* scratch)
{
    static const uint32_t amounts[4] = { 3, 17, 40, 65536 };
    for (uint32_t width = 0; width < 3; width += 1)
    {
        for (uint32_t flags = 1; flags < 12; flags += 1)
        {
            for (uint32_t amount = 0; (flags & 3) != 0 && amount < 4; amount += 1)
            {
                const uint64_t mark = input->length;
                const IrSizes sizes = { .instruction_count = 6, .block_count = 1, .constant_count = 1, .vector_constant_count = 2 };
                IrFunction f = { 0 };
                if (ir_create(input, &sizes, &f) != IR_OK)
                {
                    ir_optimize_test_expect(test, false, "constant scalar shift optimizer fixture allocation");
                    continue;
                }
                const IrType type = (IrType)(IR_V4I32 + width);
                const uint32_t mask = ir_lane_mask(type, IR_SIMD_LANE_I8);
                f.result_type = (uint8_t)mask;
                f.block_offsets[1] = 6;
                f.constants[0].low = amounts[amount];
                for (uint32_t w = 0; w < (2u << width); w += 1)
                {
                    f.vector_constants[0].words[w] = UINT64_C(0x8796a5b4c3d2e1f0) * (w + 1);
                    f.vector_constants[1].words[w] = UINT64_C(0x5555aaaa3333cccc) + w;
                }
                ir_optimize_test_instruction(&f, 0, IR_VCONST, type, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
                ir_optimize_test_instruction(&f, 1, IR_CONST, IR_I32, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
                ir_optimize_test_instruction(&f, 2, IR_INTRINSIC, type, 0, 1, BUSTER_IR_INTRINSIC_SHIFT);
                f.flags[2] = (uint8_t)flags;
                ir_optimize_test_instruction(&f, 3, IR_VCONST, type, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
                ir_optimize_test_instruction(&f, 4, IR_VCMP, mask, 2, 3, IR_ULT);
                f.flags[4] = IR_SIMD_LANE_I8;
                ir_optimize_test_instruction(&f, 5, IR_RET, IR_VOID, 4, BUSTER_IR_NONE, BUSTER_IR_NONE);
                ir_optimize_test_simd_rewrite(test, &f, vector, scratch, 7);
                IrOptimizeResult result = { 0 };
                IrOptimizeOptions options = ir_optimize_options();
                const IrCheck check = ir_optimize(&f, vector, scratch, options, &result);
                ir_optimize_test_expect(test, check.error == IR_OK && result.function.instruction_count == 2 && result.function.op[0] == IR_CONST,
                                        "a constant scalar shift folds through a comparison");
                arena_pop_to(vector, 0);
                arena_pop_to(input, mark);
            }
        }
    }
}

// The lane operations (#1840): each operation of two constant vectors at each lanes' size it takes and each width,
// compared with another constant: folded by both SCCP paths alike and to the interpreter's value of the original
// (ir_optimize_test_simd_rewrite), and to a constant.
static void ir_optimize_test_simd_lane_ops(IrOptimizeTest* test, Arena* input, Arena* vector, Arena* scalar, Arena* scratch)
{
    for (uint32_t width = 0; width < 3; width += 1)
    {
        for (uint32_t flags = 0; flags < 32; flags += 1)
        {
            if (((flags >> 2) & 7) >= 4 && (flags & 3) > 1)
            {
                continue;
            }
            const uint64_t mark = input->length;
            const IrSizes sizes = { .instruction_count = 6, .block_count = 1, .vector_constant_count = 3 };
            IrFunction f = { 0 };
            if (ir_create(input, &sizes, &f) != IR_OK)
            {
                ir_optimize_test_expect(test, false, "constant lane operation optimizer fixture allocation");
                continue;
            }
            const IrType type = (IrType)(IR_V4I32 + width);
            const uint32_t mask = ir_lane_mask(type, IR_SIMD_LANE_I8);
            f.result_type = (uint8_t)mask;
            f.block_offsets[1] = 6;
            for (uint32_t w = 0; w < (2u << width); w += 1)
            {
                f.vector_constants[0].words[w] = UINT64_C(0x8796a5b4c3d2e1f0) * (w + 1);
                f.vector_constants[1].words[w] = UINT64_C(0x0f1e2d3c4b5a6978) ^ (w * UINT64_C(0x0101010101010101));
                f.vector_constants[2].words[w] = UINT64_C(0x5555aaaa3333cccc) + w;
            }
            ir_optimize_test_instruction(&f, 0, IR_VCONST, type, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
            ir_optimize_test_instruction(&f, 1, IR_VCONST, type, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
            ir_optimize_test_instruction(&f, 2, IR_INTRINSIC, type, 0, 1, BUSTER_IR_INTRINSIC_LANE_OP);
            f.flags[2] = (uint8_t)flags;
            ir_optimize_test_instruction(&f, 3, IR_VCONST, type, 2, BUSTER_IR_NONE, BUSTER_IR_NONE);
            ir_optimize_test_instruction(&f, 4, IR_VCMP, mask, 2, 3, IR_ULT);
            f.flags[4] = IR_SIMD_LANE_I8;
            ir_optimize_test_instruction(&f, 5, IR_RET, IR_VOID, 4, BUSTER_IR_NONE, BUSTER_IR_NONE);
            ir_optimize_test_simd_rewrite(test, &f, vector, scratch, 7);
            IrOptimizeResult result = { 0 };
            IrOptimizeOptions options = ir_optimize_options();
            const IrCheck check = ir_optimize(&f, vector, scratch, options, &result);
            ir_optimize_test_expect(test, check.error == IR_OK && result.function.instruction_count == 2 && result.function.op[0] == IR_CONST,
                                    "a constant lane operation folds through a comparison");
            arena_pop_to(vector, 0);
            arena_pop_to(input, mark);
        }
    }
}

// The permutes of two tables (#1840), whose third operand is in the extra array, and the other kinds folded the same way
// (ternlog, compress, expand, AES, and #2780's pairwise operations and dot products): of three constant vectors, folded
// by both SCCP paths alike and to a constant at each lanes' size and width; and in a loop, an invariant one twice feeding a
// loop-carried one, its result the interpreter's under every set of passes (ir_licm_test_permute2 numbers and hoists it).
static void ir_optimize_test_simd_permute2(IrOptimizeTest* test, Arena* input, Arena* vector, Arena* scalar, Arena* scratch)
{
    for (uint32_t width = 0; width < 3; width += 1)
    {
        for (uint32_t flags = 0; flags < 20; flags += 1)
        {
            const uint64_t mark = input->length;
            const IrSizes sizes = { .instruction_count = 7, .block_count = 1, .vector_constant_count = 4, .extra_count = 1, .constant_count = 1 };
            IrFunction f = { 0 };
            if (ir_create(input, &sizes, &f) != IR_OK)
            {
                ir_optimize_test_expect(test, false, "constant permute2 optimizer fixture allocation");
                continue;
            }
            const IrType type = (IrType)(IR_V4I32 + width);
            const uint32_t mask = ir_lane_mask(type, IR_SIMD_LANE_I8);
            f.result_type = (uint8_t)mask;
            f.block_offsets[1] = 7;
            for (uint32_t w = 0; w < (2u << width); w += 1)
            {
                f.vector_constants[0].words[w] = UINT64_C(0x8796a5b4c3d2e1f0) * (w + 1);
                f.vector_constants[1].words[w] = UINT64_C(0x0f1e2d3c4b5a6978) ^ (w * UINT64_C(0x0101010101010101));
                f.vector_constants[2].words[w] = UINT64_C(0x5555aaaa3333cccc) + w;
                f.vector_constants[3].words[w] = UINT64_C(0x0123456789abcdef) * (w + 3);
            }
            f.extra[0] = 3;
            ir_optimize_test_instruction(&f, 0, IR_VCONST, type, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
            // Flags 8 to 11: a compress (8, 9) or an expand (10, 11) of dwords or quadwords under a constant mask.
            static const uint8_t compress_lanes[2] = { IR_SIMD_LANE_I32, IR_SIMD_LANE_I64 };
            const bool compress = flags >= 8 && flags < 12;
            f.constants[0].low = UINT64_C(0xc3);
            if (compress)
            {
                ir_optimize_test_instruction(&f, 1, IR_CONST, ir_lane_mask(type, compress_lanes[flags & 1]), 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
            }
            else
            {
                ir_optimize_test_instruction(&f, 1, IR_VCONST, type, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
            }
            ir_optimize_test_instruction(&f, 2, IR_VCONST, type, 2, BUSTER_IR_NONE, BUSTER_IR_NONE);
            ir_optimize_test_instruction(&f, 3, IR_VCONST, type, 3, BUSTER_IR_NONE, BUSTER_IR_NONE);
            // A permute2 of each lanes' size, and a ternlog of 4 tables (flags 4 to 7: 0x96, 0xe8, 0xca and 0x3c).
            static const uint8_t ternlog_tables[4] = { 0x96, 0xe8, 0xca, 0x3c };
            // Flags 12 and 13: an AES round and a last round of two constants, a binary kind; 14 and 15 a multiply-add of
            // words and a pack of doublewords to unsigned words (#2780), binary too; 16 to 19 the dot products, ternary.
            const uint32_t kind = flags < 4 ? BUSTER_IR_INTRINSIC_PERMUTE2 : flags < 8 ? BUSTER_IR_INTRINSIC_TERNLOG : flags < 10 ? BUSTER_IR_INTRINSIC_COMPRESS :
                                  flags < 12 ? BUSTER_IR_INTRINSIC_EXPAND : BUSTER_IR_INTRINSIC_DOT;
            const uint32_t binary = flags < 14 ? BUSTER_IR_INTRINSIC_AES : BUSTER_IR_INTRINSIC_PAIRWISE;
            ir_optimize_test_instruction(&f, 4, IR_INTRINSIC, type, 0, 1, flags >= 12 && flags < 16 ? binary : ir_intrinsic_ternary_c(kind, 0));
            f.flags[4] = flags < 4 ? (uint8_t)flags : flags < 8 ? ternlog_tables[flags - 4] : flags < 12 ? (uint8_t)(2 + (flags & 1)) : flags < 14 ? (uint8_t)(flags - 12) :
                         flags < 16 ? (uint8_t)(flags == 14 ? BUSTER_IR_PAIRWISE_MADD_WORDS : BUSTER_IR_PAIRWISE_PACK_FIRST + 3) : (uint8_t)(flags - 16);
            ir_optimize_test_instruction(&f, 5, IR_VCMP, mask, 4, 2, IR_ULT);
            f.flags[5] = IR_SIMD_LANE_I8;
            ir_optimize_test_instruction(&f, 6, IR_RET, IR_VOID, 5, BUSTER_IR_NONE, BUSTER_IR_NONE);
            ir_optimize_test_simd_rewrite(test, &f, vector, scratch, 7);
            IrOptimizeResult result = { 0 };
            IrOptimizeOptions options = ir_optimize_options();
            const IrCheck check = ir_optimize(&f, vector, scratch, options, &result);
            ir_optimize_test_expect(test, check.error == IR_OK && result.function.instruction_count == 2 && result.function.op[0] == IR_CONST,
                                    "a constant permute2, ternlog, compress, expand, AES round, pairwise operation or dot product folds through a comparison");
            arena_pop_to(vector, 0);
            arena_pop_to(input, mark);
        }
    }
    for (uint32_t flags = 0; flags < 4; flags += 1)
    {
        const uint64_t mark = input->length;
        const IrSizes sizes = {
            .instruction_count = 18,
            .block_count = 3,
            .constant_count = 3,
            .vector_constant_count = 3,
            .extra_count = 11,
        };
        IrFunction f = { 0 };
        const bool created = ir_create(input, &sizes, &f) == IR_OK;
        ir_optimize_test_expect(test, created, "permute2 loop fixture allocation");
        if (created)
        {
            f.result_type = IR_I128;
            const uint32_t offsets[] = { 0, 7, 16, 18 };
            const uint32_t extra[] = { 0, 0, 1, 12, 0, 3, 1, 13, 2, 2, 2 };
            memcpy(f.block_offsets, offsets, sizeof(offsets));
            memcpy(f.extra, extra, sizeof(extra));
            for (uint32_t w = 0; w < 2; w += 1)
            {
                f.vector_constants[0].words[w] = UINT64_C(0x8796a5b4c3d2e1f0) * (w + 1);
                f.vector_constants[1].words[w] = UINT64_C(0x0f1e2d3c4b5a6978) ^ (w * UINT64_C(0x0303030303030303));
                f.vector_constants[2].words[w] = UINT64_C(0x5555aaaa3333cccc) + w;
            }
            f.constants[1].low = 1;
            f.constants[2].low = 3;
            for (uint32_t i = 0; i < 3; i += 1)
            {
                ir_optimize_test_instruction(&f, i, IR_VCONST, IR_V4I32, i, BUSTER_IR_NONE, BUSTER_IR_NONE);
                ir_optimize_test_instruction(&f, 3 + i, IR_CONST, IR_I64, i, BUSTER_IR_NONE, BUSTER_IR_NONE);
            }
            ir_optimize_test_instruction(&f, 6, IR_BR, IR_VOID, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
            ir_optimize_test_instruction(&f, 7, IR_PHI, IR_V4I32, 0, 2, BUSTER_IR_NONE);
            ir_optimize_test_instruction(&f, 8, IR_PHI, IR_I64, 4, 2, BUSTER_IR_NONE);
            ir_optimize_test_instruction(&f, 9, IR_INTRINSIC, IR_V4I32, 1, 1, ir_intrinsic_ternary_c(BUSTER_IR_INTRINSIC_PERMUTE2, 8));
            ir_optimize_test_instruction(&f, 10, IR_INTRINSIC, IR_V4I32, 1, 1, ir_intrinsic_ternary_c(BUSTER_IR_INTRINSIC_PERMUTE2, 9));
            ir_optimize_test_instruction(&f, 11, IR_ADD, IR_V4I32, 9, 10, BUSTER_IR_NONE);
            ir_optimize_test_instruction(&f, 12, IR_INTRINSIC, IR_V4I32, 7, 11, ir_intrinsic_ternary_c(BUSTER_IR_INTRINSIC_PERMUTE2, 10));
            f.flags[9] = (uint8_t)flags;
            f.flags[10] = (uint8_t)flags;
            f.flags[12] = (uint8_t)flags;
            ir_optimize_test_instruction(&f, 13, IR_ADD, IR_I64, 8, 4, BUSTER_IR_NONE);
            ir_optimize_test_instruction(&f, 14, IR_ICMP, IR_I1, 13, 5, IR_LT);
            ir_optimize_test_instruction(&f, 15, IR_CBR, IR_VOID, 14, 1, 2);
            ir_optimize_test_instruction(&f, 16, IR_BITCAST, IR_I128, 12, BUSTER_IR_NONE, BUSTER_IR_NONE);
            ir_optimize_test_instruction(&f, 17, IR_RET, IR_VOID, 16, BUSTER_IR_NONE, BUSTER_IR_NONE);
            for (uint32_t passes = 0; passes < 16; passes += 1)
            {
                ir_optimize_test_simd_rewrite(test, &f, vector, scratch, passes);
            }
        }
        arena_pop_to(input, mark);
    }
}

// C's mask intrinsics (#1344) carry a comparison's mask through an integer before the next intrinsic consumes it.
// Every mask width returns to the original bits, including its high bit. Repeated round trips disappear as well, but
// a shared integer consumer, real integer arithmetic, a changed mask width and a truncation's lost bits must remain.
static void ir_optimize_test_mask_identities(IrOptimizeTest* test, Arena* input, Arena* output, Arena* scratch)
{
    static const uint8_t masks[] = { IR_M8, IR_M16, IR_M32, IR_M64 };
    static const uint8_t integers[] = { IR_I8, IR_I16, IR_I32, IR_I64 };
    for (uint32_t width = 0; width < BUSTER_ARRAY_LENGTH(masks); width += 1)
    {
        const uint32_t mask = masks[width];
        const uint32_t integer = integers[width];
        const uint64_t all = UINT64_MAX >> (64 - ir_type_bits[mask]);
        const uint64_t arguments[] = { 0, 1, all, UINT64_C(1) << (ir_type_bits[mask] - 1),
                                       UINT64_C(0xaaaaaaaaaaaaaaaa) & all, UINT64_C(0x5555555555555555) & all,
                                       UINT64_C(0x0123456789abcdef) & all, UINT64_C(0xfedcba9876543210) & all };
        for (uint32_t kind = 0; kind < 5; kind += 1)
        {
            const uint64_t input_mark = input->length;
            const uint64_t scratch_mark = scratch->length;
            const uint32_t other = width + 1 < BUSTER_ARRAY_LENGTH(masks) ? width + 1 : width - 1;
            const uint32_t narrow = width == 0 ? IR_I1 : integers[width - 1];
            const uint32_t result_mask = kind == 3 ? masks[other] : mask;
            const uint32_t count = kind == 0 ? 4 : kind == 2 ? 8 : kind == 3 ? 5 : 6;
            const IrSizes sizes = { .instruction_count = count, .block_count = 1, .parameter_count = 1, .constant_count = kind == 2 };
            IrFunction f = { 0 };
            const bool created = ir_create(input, &sizes, &f) == IR_OK;
            if (created)
            {
                f.result_type = result_mask;
                f.parameter_types[0] = mask;
                f.block_offsets[1] = count;
                ir_optimize_test_instruction(&f, 0, IR_PARAM, mask, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
                ir_optimize_test_instruction(&f, 1, IR_BITCAST, integer, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
                if (kind < 2)
                {
                    ir_optimize_test_instruction(&f, 2, IR_BITCAST, mask, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
                    if (kind == 1)
                    {
                        ir_optimize_test_instruction(&f, 3, IR_BITCAST, integer, 2, BUSTER_IR_NONE, BUSTER_IR_NONE);
                        ir_optimize_test_instruction(&f, 4, IR_BITCAST, mask, 3, BUSTER_IR_NONE, BUSTER_IR_NONE);
                    }
                }
                else if (kind == 2)
                {
                    f.constants[0].low = 1;
                    ir_optimize_test_instruction(&f, 2, IR_BITCAST, mask, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
                    ir_optimize_test_instruction(&f, 3, IR_CONST, integer, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
                    ir_optimize_test_instruction(&f, 4, IR_ADD, integer, 1, 3, BUSTER_IR_NONE);
                    ir_optimize_test_instruction(&f, 5, IR_BITCAST, mask, 4, BUSTER_IR_NONE, BUSTER_IR_NONE);
                    ir_optimize_test_instruction(&f, 6, IR_XOR, mask, 2, 5, BUSTER_IR_NONE);
                }
                else if (kind == 3)
                {
                    ir_optimize_test_instruction(&f, 2, width < other ? IR_ZEXT : IR_TRUNC, integers[other], 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
                    ir_optimize_test_instruction(&f, 3, IR_BITCAST, result_mask, 2, BUSTER_IR_NONE, BUSTER_IR_NONE);
                }
                else
                {
                    ir_optimize_test_instruction(&f, 2, IR_TRUNC, narrow, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
                    ir_optimize_test_instruction(&f, 3, IR_ZEXT, integer, 2, BUSTER_IR_NONE, BUSTER_IR_NONE);
                    ir_optimize_test_instruction(&f, 4, IR_BITCAST, mask, 3, BUSTER_IR_NONE, BUSTER_IR_NONE);
                }
                ir_optimize_test_instruction(&f, count - 1, IR_RET, IR_VOID, count - 2, BUSTER_IR_NONE, BUSTER_IR_NONE);
            }
            const bool valid = created && ir_verify(&f, scratch, 0).error == IR_OK;
            ir_optimize_test_expect(test, valid, "mask identity fixture verifies at every width");
            for (uint32_t identity = 0; valid && identity < 2; identity += 1)
            {
                const uint64_t output_mark = output->length;
                IrOptimizeOptions options = ir_optimize_options();
                options.passes |= identity != 0 ? BUSTER_IR_OPTIMIZE_IDENTITY : 0;
                IrOptimizeResult result = { 0 };
                const IrCheck check = ir_optimize(&f, output, scratch, options, &result);
                ir_optimize_test_expect(test, check.error == IR_OK && scratch->length == scratch_mark, "mask identity optimization verifies and restores scratch");
                if (check.error == IR_OK)
                {
                    const IrFunction* out = &result.function;
                    uint32_t counts[IR_OP_COUNT] = { 0 };
                    for (uint32_t i = 0; i < out->instruction_count; i += 1)
                    {
                        counts[out->op[i]] += 1;
                    }
                    const uint32_t casts = kind < 2 ? (identity != 0 ? 0 : 2 + kind * 2) : kind == 2 ? (identity != 0 ? 2 : 3) : 2;
                    bool shape = counts[IR_BITCAST] == casts;
                    if (kind < 2 && identity != 0)
                    {
                        shape = shape && out->instruction_count == 2 && out->op[0] == IR_PARAM && out->op[1] == IR_RET && out->a[1] == 0;
                    }
                    else if (kind == 2)
                    {
                        shape = shape && counts[IR_ADD] == 1 && counts[IR_XOR] == 1;
                    }
                    else if (kind >= 3)
                    {
                        shape = shape && counts[IR_TRUNC] == (uint32_t)(kind == 4 || width > other) && counts[IR_ZEXT] == (uint32_t)(kind == 4 || width < other);
                    }
                    ir_optimize_test_expect(test, shape, "only exact mask round trips disappear; integer uses and width changes remain");
                    for (uint32_t trial = 0; trial < BUSTER_ARRAY_LENGTH(arguments); trial += 1)
                    {
                        const InterpreterValue argument = { .low = arguments[trial] };
                        const uint64_t expected = kind == 2 ? argument.low ^ ((argument.low + 1) & all) :
                                                  kind == 3 ? argument.low & (UINT64_MAX >> (64 - ir_type_bits[result_mask])) :
                                                  kind == 4 ? argument.low & (UINT64_MAX >> (64 - ir_type_bits[narrow])) : argument.low;
                        const InterpreterResult before = ir_optimize_test_simd_run(&f, &argument, 1, scratch);
                        const InterpreterResult after = ir_optimize_test_simd_run(out, &argument, 1, scratch);
                        ir_optimize_test_expect(test, before.status == INTERPRETER_OK && after.status == INTERPRETER_OK &&
                                                before.value.low == expected && after.value.low == expected && before.value.high == 0 && after.value.high == 0 && scratch->length == scratch_mark,
                                                "mask identities preserve independently computed bits, including the highest lane");
                    }
                }
                arena_pop_to(output, output_mark);
            }
            arena_pop_to(input, input_mark);
        }
    }
}

// The round trip neither defines nor clears any bits (#3424): an undef remains undefined, including at a phi's
// incoming edge. Forward mask operands both into and out of the join, keeping dominance and the selected value.
static void ir_optimize_test_mask_identity_flow(IrOptimizeTest* test, Arena* input, Arena* output, Arena* scratch)
{
    static const uint8_t integers[] = { IR_I8, IR_I16, IR_I32, IR_I64 };
    for (uint32_t width = 0; width < BUSTER_ARRAY_LENGTH(integers); width += 1)
    {
        const uint32_t mask = IR_M8 + width;
        const uint32_t integer = integers[width];
        const uint64_t all = UINT64_MAX >> (64 - ir_type_bits[mask]);
        for (uint32_t undefined = 0; undefined < 2; undefined += 1)
        {
            const uint64_t input_mark = input->length;
            const uint64_t output_mark = output->length;
            const uint64_t scratch_mark = scratch->length;
            const IrSizes sizes = { .instruction_count = 14, .block_count = 4, .parameter_count = undefined != 0 ? 2 : 3, .extra_count = 4 };
            IrFunction f = { 0 };
            const bool created = ir_create(input, &sizes, &f) == IR_OK;
            if (created)
            {
                f.result_type = mask;
                f.parameter_types[0] = mask;
                f.parameter_types[1] = IR_I1;
                if (undefined == 0)
                {
                    f.parameter_types[2] = mask;
                }
                const uint32_t offsets[] = { 0, 4, 7, 10, 14 };
                const uint32_t incoming[] = { 1, 5, 2, 8 };
                memcpy(f.block_offsets, offsets, sizeof(offsets));
                memcpy(f.extra, incoming, sizeof(incoming));
                ir_optimize_test_instruction(&f, 0, IR_PARAM, mask, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
                ir_optimize_test_instruction(&f, 1, IR_PARAM, IR_I1, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
                ir_optimize_test_instruction(&f, 2, undefined != 0 ? IR_UNDEF : IR_PARAM, mask, undefined != 0 ? BUSTER_IR_NONE : 2, BUSTER_IR_NONE, BUSTER_IR_NONE);
                ir_optimize_test_instruction(&f, 3, IR_CBR, IR_VOID, 1, 1, 2);
                ir_optimize_test_instruction(&f, 4, IR_BITCAST, integer, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
                ir_optimize_test_instruction(&f, 5, IR_BITCAST, mask, 4, BUSTER_IR_NONE, BUSTER_IR_NONE);
                ir_optimize_test_instruction(&f, 6, IR_BR, IR_VOID, 3, BUSTER_IR_NONE, BUSTER_IR_NONE);
                ir_optimize_test_instruction(&f, 7, IR_BITCAST, integer, 2, BUSTER_IR_NONE, BUSTER_IR_NONE);
                ir_optimize_test_instruction(&f, 8, IR_BITCAST, mask, 7, BUSTER_IR_NONE, BUSTER_IR_NONE);
                ir_optimize_test_instruction(&f, 9, IR_BR, IR_VOID, 3, BUSTER_IR_NONE, BUSTER_IR_NONE);
                ir_optimize_test_instruction(&f, 10, IR_PHI, mask, 0, 2, BUSTER_IR_NONE);
                ir_optimize_test_instruction(&f, 11, IR_BITCAST, integer, 10, BUSTER_IR_NONE, BUSTER_IR_NONE);
                ir_optimize_test_instruction(&f, 12, IR_BITCAST, mask, 11, BUSTER_IR_NONE, BUSTER_IR_NONE);
                ir_optimize_test_instruction(&f, 13, IR_RET, IR_VOID, 12, BUSTER_IR_NONE, BUSTER_IR_NONE);
            }
            const bool valid = created && ir_verify(&f, scratch, 0).error == IR_OK;
            ir_optimize_test_expect(test, valid, "mask phi identity fixture verifies");
            if (valid)
            {
                IrOptimizeOptions options = ir_optimize_options();
                options.passes |= BUSTER_IR_OPTIMIZE_IDENTITY;
                IrOptimizeResult result = { 0 };
                const IrCheck check = ir_optimize(&f, output, scratch, options, &result);
                ir_optimize_test_expect(test, check.error == IR_OK, "mask identities across phi edges preserve verified dominance");
                if (check.error == IR_OK)
                {
                    uint32_t casts = 0;
                    uint32_t phis = 0;
                    for (uint32_t i = 0; i < result.function.instruction_count; i += 1)
                    {
                        casts += result.function.op[i] == IR_BITCAST;
                        phis += result.function.op[i] == IR_PHI;
                    }
                    ir_optimize_test_expect(test, casts == 0 && phis == 1, "mask round trips into and out of a phi are forwarded");
                    for (uint32_t branch = 0; branch < 2; branch += 1)
                    {
                        const InterpreterValue arguments[] = { { .low = all }, { .low = branch }, { .low = UINT64_C(0xaaaaaaaaaaaaaaaa) & all } };
                        const InterpreterStatus status = undefined != 0 && branch == 0 ? INTERPRETER_UNDEFINED : INTERPRETER_OK;
                        const uint64_t expected = branch != 0 ? arguments[0].low : arguments[2].low;
                        const InterpreterResult before = ir_optimize_test_simd_run(&f, arguments, f.parameter_count, scratch);
                        const InterpreterResult after = ir_optimize_test_simd_run(&result.function, arguments, f.parameter_count, scratch);
                        ir_optimize_test_expect(test, before.status == status && after.status == status && scratch->length == scratch_mark &&
                                                (status != INTERPRETER_OK || (before.value.low == expected && after.value.low == expected && before.value.high == 0 && after.value.high == 0)),
                                                "mask identity phi preserves defined bits and diagnoses the undefined edge");
                    }
                }
            }
            arena_pop_to(output, output_mark);
            arena_pop_to(input, input_mark);
        }
    }
}

// The integer lanes' fold (ir_optimize_simd_integer) at each vector size and lane width, with each lane holding each
// pair of 0, 1, the greatest and the least signed value and all ones in turn: the ten comparisons' bits, where equal
// lanes and lanes whose signed and unsigned orders differ decide, and the sums, differences, products and bitwise
// results, each lane against the same operation on its own two values; no bit past the vector is set.
// The floating comparisons at the zeros and around them, by C's own comparisons of the values: -0 and +0 are equal
// whichever comes first, and neither is less. A predicate floating lanes have none of (the unsigned ones, and one
// past the IR's) is refused, and the value is left as it was. One lane too, as a scalar comparison folds.
static void ir_optimize_test_simd_float_compares(IrOptimizeTest* test)
{
    static const double values[5] = { -1.0, -0.0, 0.0, 1.0, 2.0 };
    for (uint32_t width = 32; width <= 64; width += 32)
    {
        for (uint32_t bits = width; bits <= 512; bits = bits < 128 ? 128 : bits * 2)
        {
            const uint32_t lanes = bits / width;
            for (uint32_t round = 0; round < 25; round += 1)
            {
                IrSimdValue operands[2] = { 0 };
                uint64_t expected[IR_GE + 1] = { 0 };
                for (uint32_t element = 0; element < lanes; element += 1)
                {
                    const uint32_t pair = (element + round) % 25;
                    const double a = values[pair % 5];
                    const double b = values[pair / 5];
                    const float narrow_a = (float)a;
                    const float narrow_b = (float)b;
                    uint64_t a_bits = 0;
                    uint64_t b_bits = 0;
                    memcpy(&a_bits, width == 32 ? (const void*)&narrow_a : (const void*)&a, width / 8);
                    memcpy(&b_bits, width == 32 ? (const void*)&narrow_b : (const void*)&b, width / 8);
                    ir_simd_lane_write(operands, width, element, a_bits);
                    ir_simd_lane_write(operands + 1, width, element, b_bits);
                    expected[IR_EQ] |= (uint64_t)(a == b) << element;
                    expected[IR_NE] |= (uint64_t)(a != b) << element;
                    expected[IR_LT] |= (uint64_t)(a < b) << element;
                    expected[IR_LE] |= (uint64_t)(a <= b) << element;
                    expected[IR_GT] |= (uint64_t)(a > b) << element;
                    expected[IR_GE] |= (uint64_t)(a >= b) << element;
                }
                const __m512i left = _mm512_loadu_si512(operands[0].words);
                const __m512i right = _mm512_loadu_si512(operands[1].words);
                for (uint32_t predicate = IR_EQ; predicate <= IR_GE; predicate += 1)
                {
                    const IrSimdValue mask = { .words = { expected[predicate] } };
                    IrSimdValue folded;
                    memset(&folded, 0xff, sizeof(folded));
                    const bool ok = ir_optimize_simd_float(IR_VCMP, width, bits, predicate, left, right, &folded);
                    ir_optimize_test_expect(test, ok && memcmp(&folded, &mask, sizeof(folded)) == 0, "a floating comparison at the zeros is C's");
                }
                static const uint8_t refused_predicates[6] = { IR_ULT, IR_ULE, IR_UGT, IR_UGE, IR_PREDICATE_COUNT, 255 };
                for (uint32_t refusal = 0; refusal < sizeof(refused_predicates); refusal += 1)
                {
                    IrSimdValue folded;
                    IrSimdValue untouched;
                    memset(&folded, 0xff, sizeof(folded));
                    memset(&untouched, 0xff, sizeof(untouched));
                    const bool refused = !ir_optimize_simd_float(IR_VCMP, width, bits, refused_predicates[refusal], left, right, &folded);
                    ir_optimize_test_expect(test, refused && memcmp(&folded, &untouched, sizeof(folded)) == 0, "a floating comparison by no floating predicate is refused");
                }
            }
        }
    }
}

static void ir_optimize_test_simd_integers(IrOptimizeTest* test, Arena* input)
{
    static const uint8_t operations[] = { IR_VCMP, IR_ADD, IR_SUB, IR_MUL, IR_AND, IR_OR, IR_XOR, IR_NOT };
    static const uint8_t lanes[] = { IR_SIMD_LANE_I8, IR_SIMD_LANE_I16, IR_SIMD_LANE_I32, IR_SIMD_LANE_I64 };
    for (uint32_t type = IR_V4I32; type <= IR_V16I32; type += 1)
    {
        const uint32_t bits = ir_type_bits[type];
        for (uint32_t l = 0; l < sizeof(lanes); l += 1)
        {
            const uint32_t lane = lanes[l];
            const uint32_t width = ir_simd_lane_bits((IrSimdLane)lane);
            const uint64_t mask = UINT64_MAX >> (64 - width);
            const uint64_t sign = UINT64_C(1) << (width - 1);
            const uint64_t values[5] = { 0, 1, sign - 1, sign, mask };
            for (uint32_t round = 0; round < 25; round += 1)
            {
                IrSimdValue operands[3] = { 0 };
                for (uint32_t element = 0; element < bits / width; element += 1)
                {
                    const uint32_t pair = (element + round) % 25;
                    ir_simd_lane_write(operands, width, element, values[pair % 5]);
                    ir_simd_lane_write(operands + 1, width, element, values[pair / 5]);
                }
                for (uint32_t operation = 0; operation < sizeof(operations); operation += 1)
                {
                    const uint32_t op = operations[operation];
                    for (uint32_t predicate = 0; predicate < (op == IR_VCMP ? (uint32_t)IR_PREDICATE_COUNT : 1); predicate += 1)
                    {
                        IrSimdValue expected = { 0 };
                        for (uint32_t element = 0; element < bits / width; element += 1)
                        {
                            const uint64_t a = ir_simd_lane_read(operands, width, element);
                            const uint64_t b = ir_simd_lane_read(operands + 1, width, element);
                            // A signed lane's order is its bits' with the sign bit flipped.
                            const uint64_t signed_a = a ^ sign;
                            const uint64_t signed_b = b ^ sign;
                            if (op == IR_VCMP)
                            {
                                bool bit = false;
                                switch (predicate)
                                {
                                    case IR_EQ: bit = a == b; break;
                                    case IR_NE: bit = a != b; break;
                                    case IR_LT: bit = signed_a < signed_b; break;
                                    case IR_LE: bit = signed_a <= signed_b; break;
                                    case IR_GT: bit = signed_a > signed_b; break;
                                    case IR_GE: bit = signed_a >= signed_b; break;
                                    case IR_ULT: bit = a < b; break;
                                    case IR_ULE: bit = a <= b; break;
                                    case IR_UGT: bit = a > b; break;
                                    default: bit = a >= b; break;
                                }
                                expected.words[0] |= (uint64_t)bit << element;
                            }
                            else
                            {
                                const uint64_t value = op == IR_ADD ? a + b : op == IR_SUB ? a - b : op == IR_MUL ? a * b : op == IR_AND ? a & b : op == IR_OR ? a | b : op == IR_XOR ? a ^ b : ~a;
                                ir_simd_lane_write(&expected, width, element, value & mask);
                            }
                        }
                        const uint64_t mark = input->length;
                        IrFunction f = { 0 };
                        const bool created = ir_optimize_test_simd_function(input, type, lane, op, predicate, operands, &expected, &f);
                        // Ones where the fold must leave zeros.
                        IrSimdValue folded;
                        memset(&folded, 0xff, sizeof(folded));
                        const bool ok = created && ir_optimize_simd_fold(&f, 3, operands, &folded);
                        ir_optimize_test_expect(test, ok && memcmp(&folded, &expected, sizeof(folded)) == 0, "the integer lanes' fold is each lane's own operation, at the extremes");
                        arena_pop_to(input, mark);
                    }
                }
                // A comparison by a predicate the IR has none of, and an operation it has no lanes' form of (a division, a
                // remainder), are refused, and the value is left as it was.
                static const uint8_t refused_operations[6] = { IR_VCMP, IR_VCMP, IR_SDIV, IR_UDIV, IR_SREM, IR_UREM };
                static const uint8_t refused_predicates[6] = { IR_PREDICATE_COUNT, 255, IR_EQ, IR_EQ, IR_EQ, IR_EQ };
                for (uint32_t refusal = 0; refusal < sizeof(refused_operations); refusal += 1)
                {
                    const uint64_t mark = input->length;
                    const IrSimdValue unused = { 0 };
                    IrFunction f = { 0 };
                    const bool created = ir_optimize_test_simd_function(input, type, lane, refused_operations[refusal], refused_predicates[refusal], operands, &unused, &f);
                    IrSimdValue folded;
                    IrSimdValue untouched;
                    memset(&folded, 0xff, sizeof(folded));
                    memset(&untouched, 0xff, sizeof(untouched));
                    const bool refused = created && !ir_optimize_simd_fold(&f, 3, operands, &folded);
                    ir_optimize_test_expect(test, refused && memcmp(&folded, &untouched, sizeof(folded)) == 0, "an integer comparison by no predicate, and a division of lanes, are refused");
                    arena_pop_to(input, mark);
                }
            }
        }
    }
}

static void ir_optimize_test_simd(IrOptimizeTest* test)
{
    Arena input = arena_reserve(UINT64_C(16) << 20);
    Arena vector = arena_reserve(UINT64_C(16) << 20);
    Arena scalar = arena_reserve(UINT64_C(16) << 20);
    Arena scratch = arena_reserve(UINT64_C(16) << 20);
    const bool ready = input.base != NULL && vector.base != NULL && scalar.base != NULL && scratch.base != NULL;
    ir_optimize_test_expect(test, ready, "SIMD optimization test arenas");
    if (ready)
    {
        ir_optimize_test_simd_lanes(test, &input, &vector, &scalar, &scratch);
        ir_optimize_test_simd_integers(test, &input);
        ir_optimize_test_simd_float_compares(test);
        ir_optimize_test_simd_float_pairs(test);
        ir_optimize_test_simd_float_boundaries(test);
        ir_optimize_test_scalar_floats(test, &input, &vector, &scratch);
        ir_optimize_test_mask_identities(test, &input, &vector, &scratch);
        ir_optimize_test_mask_identity_flow(test, &input, &vector, &scratch);
        ir_optimize_test_simd_numeric(test, &input, &vector, &scratch);
        ir_optimize_test_simd_flow(test, &input, &vector, &scalar, &scratch);
        ir_optimize_test_simd_loop(test, &input, &vector, &scalar, &scratch);
        ir_optimize_test_simd_splats(test, &input, &vector, &scalar, &scratch);
        ir_optimize_test_simd_widths(test, &input, &vector, &scalar, &scratch);
        ir_optimize_test_simd_permutes(test, &input, &vector, &scalar, &scratch);
        ir_optimize_test_simd_shifts(test, &input, &vector, &scalar, &scratch);
        ir_optimize_test_simd_lane_ops(test, &input, &vector, &scalar, &scratch);
        ir_optimize_test_simd_permute2(test, &input, &vector, &scalar, &scratch);
    }
    arena_release(&input);
    arena_release(&vector);
    arena_release(&scalar);
    arena_release(&scratch);
}
