// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

// The scheduler needs no arena space in these cases, including when asked to publish the permutation.
static void tier1_schedule_ir_test_identity(IrOptimizeTest* test, IrFunction* f, const char* description)
{
    uint8_t storage[1024];
    for (uint32_t trial = 0; trial < 3; trial += 1)
    {
        Arena scratch = { .base = storage, .length = 8, .capacity = trial == 0 ? sizeof(storage) : 8, .peak = 8 };
        uint32_t order[10];
        memset(order, 0xff, sizeof(order));
        Tier1ScheduleIrStats stats = { .segments = 1, .moved = 1, .glued = 1 };
        const IrError error = tier1_schedule_ir_function(f, &scratch, trial == 2 ? NULL : order + 1, &stats);
        bool ok = error == IR_OK && stats.segments == 0 && stats.moved == 0 && stats.glued == 0 && scratch.length == 8 && scratch.peak == 8;
        for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(order); i += 1)
        {
            const uint32_t expected = trial != 2 && i > 0 && i <= f->instruction_count ? i - 1 : UINT32_MAX;
            ok = ok && order[i] == expected;
        }
        ir_optimize_test_expect(test, ok, description);
    }
}

static void tier1_schedule_ir_test_empty_segments(IrOptimizeTest* test)
{
    uint8_t ops[] = { IR_PARAM, IR_FENCE, IR_LOAD, IR_FENCE, IR_FENCE, IR_LOAD, IR_FENCE, IR_RET };
    uint8_t flags[] = { 0, 0, BUSTER_IR_VOLATILE, 0, 0, BUSTER_IR_ATOMIC, 0, 0 };
    uint32_t operands[8] = { 0 };
    uint32_t blocks[] = { 0, 0, 4, 4, 8, 8 };
    IrFunction f = { .op = ops, .flags = flags, .a = operands, .b = operands, .c = operands, .block_offsets = blocks };
    tier1_schedule_ir_test_identity(test, &f, "preschedule: empty function");
    f.block_count = 1;
    tier1_schedule_ir_test_identity(test, &f, "preschedule: empty block");
    f.instruction_count = BUSTER_ARRAY_LENGTH(ops);
    f.block_count = BUSTER_ARRAY_LENGTH(blocks) - 1;
    tier1_schedule_ir_test_identity(test, &f, "preschedule: all barriers");
    // Rows 3 and 4 touch in the columns but belong to different blocks, with an empty block in between.
    ops[1] = IR_UNDEF;
    ops[3] = IR_UNDEF;
    ops[4] = IR_UNDEF;
    ops[6] = IR_UNDEF;
    tier1_schedule_ir_test_identity(test, &f, "preschedule: singletons separated by an observable load or a block end");
}

// The two unary operations tie. The independent multiply comes first, moving three instructions and their debug data.
static void tier1_schedule_ir_test_segment(IrOptimizeTest* test)
{
    const uint32_t none = BUSTER_IR_NONE;
    uint8_t ops[] = { IR_PARAM, IR_NEG, IR_NOT, IR_MUL, IR_ADD, IR_ADD, IR_RET };
    uint8_t types[] = { IR_I64, IR_I64, IR_I64, IR_I64, IR_I64, IR_I64, IR_VOID };
    uint8_t flags[7] = { 0 };
    uint8_t alignments[7] = { 0 };
    uint32_t a[] = { 0, 0, 0, 0, 1, 4, 5 };
    uint32_t b[] = { none, none, none, 0, 2, 3, none };
    uint32_t c[] = { none, none, none, none, none, none, none };
    uint32_t blocks[] = { 0, 7 };
    uint32_t origins[] = { 0, 1, 2, 3, 4, 5, 6 };
    IrDebugBinding binding = { .entry = 3, .value = 3, .anchor = 3, .kind = IR_DEBUG_BIND_VALUE, .bytes = 8, .type = IR_I64 };
    IrDebugRegion region = { .begin = 3, .end = 6, .block_end = 7, .value = 3, .next = none, .kind = IR_DEBUG_BIND_VALUE, .bytes = 8, .type = IR_I64 };
    uint8_t binding_flags[] = { BUSTER_IR_DEBUG_BIND_REGIONS };
    IrDebugInfo debug = {
        .origins = origins,
        .instruction_count = 7,
        .entry_count = 7,
        .local_count = 1,
        .bindings = &binding,
        .binding_count = 1,
        .regions = &region,
        .region_count = 1,
        .binding_flags = binding_flags,
    };
    Tier1ScheduleIrOriginal original = { .function = {
        .op = ops,
        .type = types,
        .flags = flags,
        .alignment_log2 = alignments,
        .a = a,
        .b = b,
        .c = c,
        .block_offsets = blocks,
        .block_count = 1,
        .instruction_count = 7,
        .parameter_count = 1,
        .parameter_types = types,
        .result_type = IR_I64,
        .debug = &debug,
    } };
    const uint32_t expected[] = { 0, 3, 1, 2, 4, 5, 6 };
    const uint32_t identity[] = { 0, 1, 2, 3, 4, 5, 6 };
    uint8_t data[8192];
    _Alignas(8) uint8_t work[1024];
    // After the successful run, deny all space and then only the last byte of the permutation's scratch.
    uint64_t capacities[] = { sizeof(work), 8, 8 };
    for (uint32_t trial = 0; trial < BUSTER_ARRAY_LENGTH(capacities); trial += 1)
    {
        Arena copies = { .base = data, .capacity = sizeof(data) };
        Tier1ScheduleIrOriginal copy = { 0 };
        const bool copied = tier1_schedule_ir_copy(&original.function, &copies, &copy);
        ir_optimize_test_expect(test, copied, "preschedule: copy the original instructions and debug sidecar");
        if (copied)
        {
            Arena scratch = { .base = work, .length = 8, .capacity = capacities[trial], .peak = 8 };
            uint32_t order[7];
            uint32_t place[7];
            memset(order, 0xff, sizeof(order));
            Tier1ScheduleIrStats stats = { .segments = 1, .moved = 1, .glued = 1 };
            const IrError error = tier1_schedule_ir_function(&copy.function, &scratch, order, &stats);
            ir_optimize_test_expect(test, scratch.length == 8, "preschedule: restore the scratch mark");
            if (trial == 0)
            {
                capacities[2] = scratch.peak - 1;
                ir_optimize_test_expect(test, error == IR_OK && stats.segments == 1 && stats.moved == 3 && stats.glued == 0, "preschedule: schedule the real segment");
                ir_optimize_test_expect(test, memcmp(order, expected, sizeof(expected)) == 0 && tier1_schedule_ir_verify(&original, &copy.function, order, place) &&
                                        ir_verify_complete(&copy.function, &copies).error == IR_OK,
                                        "preschedule: exact tie order, operands, and debug origins, bindings and regions");
                const IrOptimizeExecution run = ir_optimize_test_execute(&copy.function, &copies, 5, 0);
                ir_optimize_test_expect(test, run.status == 1 && run.value == 14, "preschedule: 5 * 5 + (-5) + (~5)");
            }
            else
            {
                bool untouched = ir_optimize_test_equal(&original.function, &copy.function) && tier1_schedule_ir_verify(&original, &copy.function, identity, place);
                for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(order); i += 1)
                {
                    untouched = untouched && order[i] == UINT32_MAX;
                }
                ir_optimize_test_expect(test, error == IR_ERROR_MEMORY && stats.segments == 0 && stats.moved == 0 && stats.glued == 0 && untouched,
                                        "preschedule: leave instructions, debug state and caller order untouched on failure");
            }
        }
    }
}

// #4231: the pre scheduler moves values a barrier after the segment keeps in extra, perm.c's vpermi2b table (a ^ b, of
// least height, placed after b + c and a + c) and a scatter's stored vector and its mask (after the multiply's chain),
// each of which then named another value until the renaming read ir_extra_value_count's values. tier1_sink_ir_test.c's
// runner checks the order, the SSA and the interpreted results.
static const Tier1ScheduleIrExtraFixture tier1_schedule_ir_test_extra_fixtures[] = {
    {
        .name = "preschedule permute2",
        .text = "function (i64) -> i64 {\n"
                "  slot $0 size=16 align=16 type=void flags=0x01\n"
                "b0:\n"
                "  %0 = param.i64 0\n"
                "  %1 = intrinsic.v4i32 %0 splat\n"
                "  %2 = vconst.v4i32 0x2d2a2724211e1b1815120f0c09060300\n"
                "  %3 = vconst.v4i32 0x3633302d2a2724211e1b1815120f0c09\n"
                "  %4 = vconst.v4i32 0x3f3c393633302d2a2724211e1b181512\n"
                "  %5 = add.v16i8 %2, %1\n"
                "  %6 = xor.v4i32 %5, %3\n"
                "  %7 = add.v16i8 %3, %4\n"
                "  %8 = add.v16i8 %5, %4\n"
                "  %9 = xor.v4i32 %7, %8\n"
                "  %10 = intrinsic.v4i32 %5, %9, %6 permute2 0\n"
                "  %11 = stack_addr.ptr $0\n"
                "  %12 = store.void %11, %10 align=16\n"
                "  %13 = load.i64 %11 align=8\n"
                "  %14 = address.ptr %11 offset=8\n"
                "  %15 = load.i64 %14 align=8\n"
                "  %16 = const.i64 0x00000000000000000000000000000003\n"
                "  %17 = mul.i64 %15, %16\n"
                "  %18 = xor.i64 %13, %17\n"
                "  %19 = ret.void %18\n"
                "}\n",
        .sink = false,
        .moved = 8,
    },
    {
        .name = "preschedule scatter",
        .text = "function (i64) -> i64 {\n"
                "  slot $0 size=16 align=16 type=void flags=0x01\n"
                "b0:\n"
                "  %0 = param.i64 0\n"
                "  %1 = stack_addr.ptr $0\n"
                "  %2 = vconst.v4i32 0x00000000000000000000000000000000\n"
                "  %3 = store.void %1, %2 align=16\n"
                "  %4 = intrinsic.v4i32 %0 splat\n"
                "  %5 = vconst.v4i32 0x00000001000000030000000000000002\n"
                "  %6 = vconst.v4i32 0xc2b2ae3585ebca6b7f4a7c159e3779b9\n"
                "  %7 = xor.v4i32 %4, %6\n"
                "  %8 = vconst.v4i32 0xfd7046c5d3a2646c165667b127d4eb2f\n"
                "  %9 = add.v4i32 %4, %8\n"
                "  %10 = mul.v4i32 %9, %9\n"
                "  %11 = vcmp.m8 %10, %6 ugt lanes=i32\n"
                "  %12 = scatter.void %1, %5, %7, %11 scale=4 lanes=i32\n"
                "  %13 = load.i64 %1 align=8\n"
                "  %14 = address.ptr %1 offset=8\n"
                "  %15 = load.i64 %14 align=8\n"
                "  %16 = const.i64 0x00000000000000000000000000000003\n"
                "  %17 = mul.i64 %15, %16\n"
                "  %18 = xor.i64 %13, %17\n"
                "  %19 = ret.void %18\n"
                "}\n",
        .sink = false,
        .moved = 9,
    },
};

static void tier1_schedule_ir_test_extra_values(IrOptimizeTest* test)
{
    Arena input = arena_reserve(4ull << 20);
    Arena copies = arena_reserve(4ull << 20);
    Arena scratch = arena_reserve(16ull << 20);
    const bool ready = input.base != 0 && copies.base != 0 && scratch.base != 0;
    ir_optimize_test_expect(test, ready, "preschedule: extra operand fixture arenas");
    for (uint32_t k = 0; ready && k < BUSTER_ARRAY_LENGTH(tier1_schedule_ir_test_extra_fixtures); k += 1)
    {
        tier1_schedule_ir_test_extra(test, &tier1_schedule_ir_test_extra_fixtures[k], &input, &copies, &scratch);
    }
    arena_release(&scratch);
    arena_release(&copies);
    arena_release(&input);
}
