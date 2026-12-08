// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// #4408's regressions, included by tier1_emit_test.c: a join's phis' operands, which tier1_emit_cfg_problem and
// tier1_cfg_from_ir take in one pass over each phi's pairs through the join's position table (tier1_cfg_join_enter)
// where they scanned every pair for each predecessor.
//
// - The table itself, on a row that names a block twice and the added entry, against the operands' definition: each
//   predecessor's operand is its phi's last pair from it, none where it has none, and a pair from a block the row
//   doesn't name is none's. Then the table must be clear again.
// - A join of BUSTER_TIER1_JOIN_PAIRS_TEST_CASES + 1 predecessors through Tier 1, natively: a chain of blocks counting
//   the argument down, each leaving for the join where it reaches zero, and the join's two phis, whose pairs are in
//   reverse and rotated orders, each predecessor's value distinct. The returned value names the phis' operands, so a
//   wrong association returns another; every exit is taken.

#define BUSTER_TIER1_JOIN_PAIRS_TEST_CASES 2000u
#define BUSTER_TIER1_JOIN_PAIRS_TEST_SHIFT 24u

static void tier1_join_pairs_table_tests(Tier1EmitTest* test)
{
    // IR blocks 0 to 5, one added entry before them: the row names block 3 twice, the added entry (0, as the IR's
    // block UINT32_MAX) and blocks 1 and 4; block 2 and 5 aren't in it.
    const uint32_t added = 1;
    const uint32_t row[] = { 4, 0, 2, 4, 5 };
    const uint32_t width = BUSTER_ARRAY_LENGTH(row);
    // Pairs: block 1 twice (the last wins), block 3, block 2 (not a predecessor), and none from block 4.
    const uint32_t pairs[] = { 1, 10, 3, 30, 2, 20, 1, 11 };
    const IrSizes sizes = {
        .instruction_count = 1,
        .block_count = 6,
        .extra_count = BUSTER_ARRAY_LENGTH(pairs),
    };
    IrFunction function;
    bool ready = ir_create(&test->input, &sizes, &function) == IR_OK;
    uint32_t* slots = ready ? arena_push_array(&test->scratch, sizes.block_count, sizeof(uint32_t), _Alignof(uint32_t)) : 0;
    uint32_t firsts[BUSTER_ARRAY_LENGTH(row)];
    uint32_t incoming[BUSTER_ARRAY_LENGTH(row)];
    ready = ready && slots != 0;
    tier1_emit_test_expect(test, ready, "the join table's fixture is made");
    if (ready)
    {
        memset(slots, 0, sizes.block_count * sizeof(uint32_t));
        memcpy(function.extra, pairs, sizeof(pairs));
        function.op[0] = IR_PHI;
        function.type[0] = IR_I64;
        function.a[0] = 0;
        function.b[0] = BUSTER_ARRAY_LENGTH(pairs) / 2;
        tier1_cfg_join_enter(row, width, added, sizes.block_count, slots, firsts);
        tier1_cfg_join_incoming(pairs, BUSTER_ARRAY_LENGTH(pairs) / 2, sizes.block_count, slots, firsts, width, incoming);
        bool matches = true;
        for (uint32_t j = 0; j < width; j += 1)
        {
            // The operand's definition: the last pair from the predecessor, by a scan of every pair.
            const uint32_t source = row[j] - added;
            uint32_t expected = BUSTER_IR_NONE;
            for (uint32_t pair = 0; pair < function.b[0]; pair += 1)
            {
                expected = pairs[2 * pair] == source ? pairs[2 * pair + 1] : expected;
            }
            matches = matches && incoming[j] == expected;
        }
        tier1_emit_test_expect(test, matches, "the join table gives each predecessor its last pair, a repeated one its first's, and the added entry none");
        tier1_emit_test_expect(test, incoming[0] == 30 && incoming[1] == BUSTER_IR_NONE && incoming[2] == 11 && incoming[3] == 30 && incoming[4] == BUSTER_IR_NONE, "the join table's operands are the fixed ones");
        tier1_cfg_join_leave(row, width, added, sizes.block_count, slots);
        bool clear = true;
        for (uint32_t b = 0; b < sizes.block_count; b += 1)
        {
            clear = clear && slots[b] == 0;
        }
        tier1_emit_test_expect(test, clear, "leaving a join clears its table");
    }
    arena_pop_to(&test->scratch, 0);
    arena_pop_to(&test->input, 0);
}

// f(p): block i (0 to n - 1) counts d down by one, v up by one, and leaves for the join where d reaches zero; block n
// goes there unconditionally. The join's phi `low` takes v_i from block i and p from block n, its phi `high` v_{i/2}
// and the constant 1; it returns low + (high << 24). Exit i (p = i + 1) returns (2i + 2) + ((p + i/2 + 1) << 24).
static bool tier1_join_pairs_function(Tier1EmitTest* test, uint32_t n, IrFunction* function)
{
    const uint32_t join = n + 1;
    const IrSizes sizes = {
        .instruction_count = 4 + 4 * n + 1 + 5,
        .block_count = n + 2,
        .extra_count = 4 * ((uint64_t)n + 1),
        .constant_count = 3,
        .parameter_count = 1,
    };
    bool ready = ir_create(&test->input, &sizes, function) == IR_OK;
    if (ready)
    {
        function->result_type = IR_I64;
        function->parameter_types[0] = IR_I64;
        uint32_t next = 0;
        const uint32_t p = tier1_select_test_append(function, &next, IR_PARAM, IR_I64, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        const uint64_t constants[] = { 0, 1, BUSTER_TIER1_JOIN_PAIRS_TEST_SHIFT };
        uint32_t constant_nodes[BUSTER_ARRAY_LENGTH(constants)];
        for (uint32_t constant = 0; constant < BUSTER_ARRAY_LENGTH(constants); constant += 1)
        {
            function->constants[constant].low = constants[constant];
            constant_nodes[constant] = tier1_select_test_append(function, &next, IR_CONST, IR_I64, constant, BUSTER_IR_NONE, BUSTER_IR_NONE);
        }
        const uint32_t zero = constant_nodes[0];
        const uint32_t one = constant_nodes[1];
        const uint32_t shift = constant_nodes[2];
        // v_i, each block's value for the phis.
        uint32_t* v = arena_push_array(&test->scratch, n, sizeof(uint32_t), _Alignof(uint32_t));
        ready = v != 0;
        uint32_t d = p;
        uint32_t previous = p;
        for (uint32_t block = 0; ready && block < n; block += 1)
        {
            function->block_offsets[block] = block == 0 ? 0 : next;
            d = tier1_select_test_append(function, &next, IR_SUB, IR_I64, d, one, BUSTER_IR_NONE);
            const uint32_t reached = tier1_select_test_append(function, &next, IR_ICMP, IR_I1, d, zero, IR_EQ);
            v[block] = tier1_select_test_append(function, &next, IR_ADD, IR_I64, previous, one, BUSTER_IR_NONE);
            previous = v[block];
            tier1_select_test_append(function, &next, IR_CBR, IR_VOID, reached, join, block + 1);
        }
        function->block_offsets[n] = next;
        tier1_select_test_append(function, &next, IR_BR, IR_VOID, join, BUSTER_IR_NONE, BUSTER_IR_NONE);
        function->block_offsets[join] = next;
        // `low`'s pairs from block n down to block 0, `high`'s from block n/3 around to block n/3 - 1.
        const uint32_t high_pairs = 2 * (n + 1);
        for (uint32_t k = 0; ready && k <= n; k += 1)
        {
            const uint32_t low_block = n - k;
            const uint32_t high_block = (n / 3 + k) % (n + 1);
            function->extra[2 * k] = low_block;
            function->extra[2 * k + 1] = low_block < n ? v[low_block] : p;
            function->extra[high_pairs + 2 * k] = high_block;
            function->extra[high_pairs + 2 * k + 1] = high_block < n ? v[high_block / 2] : one;
        }
        const uint32_t low = tier1_select_test_append(function, &next, IR_PHI, IR_I64, 0, n + 1, BUSTER_IR_NONE);
        const uint32_t high = tier1_select_test_append(function, &next, IR_PHI, IR_I64, high_pairs, n + 1, BUSTER_IR_NONE);
        const uint32_t shifted = tier1_select_test_append(function, &next, IR_SHL, IR_I64, high, shift, BUSTER_IR_NONE);
        const uint32_t sum = tier1_select_test_append(function, &next, IR_ADD, IR_I64, low, shifted, BUSTER_IR_NONE);
        tier1_select_test_append(function, &next, IR_RET, IR_VOID, sum, BUSTER_IR_NONE, BUSTER_IR_NONE);
        function->block_offsets[function->block_count] = next;
        ready = ready && next == function->instruction_count;
    }
    return ready;
}

static __attribute__((no_sanitize("function"))) uint64_t tier1_join_pairs_call(const void* code, uint64_t p)
{
    uint64_t (*function)(uint64_t);
    memcpy(&function, &code, sizeof(function));
    return function(p);
}

static void tier1_join_pairs_wide_tests(Tier1EmitTest* test)
{
    const uint32_t n = BUSTER_TIER1_JOIN_PAIRS_TEST_CASES;
    IrFunction function;
    const bool created = tier1_join_pairs_function(test, n, &function);
    const bool valid = created && ir_verify(&function, &test->scratch, 0).error == IR_OK;
    tier1_emit_test_expect(test, valid, "the wide join's fixture is valid IR");
    IrDominance dominance;
    const bool dominated = valid && tier1_terminal_dominance(test, &function, &dominance);
    Tier1SelectPlan plan;
    uint32_t node = BUSTER_IR_NONE;
    const bool planned = dominated && tier1_select_plan(&function, &dominance, &test->output, &test->scratch, &plan, &node) == TIER1_SELECT_OK;
    tier1_emit_test_expect(test, planned, "the wide join's fixture selects");
    Tier1EmitDiagnostic diagnostic = { 0 };
    const Tier1EmitOptions options = {
        .diagnostic = &diagnostic,
        .register_mask = (1u << X86_REGISTER_RAX) | (1u << X86_REGISTER_RCX) | (1u << X86_REGISTER_RDX) | (1u << X86_REGISTER_RSI) | (1u << X86_REGISTER_RDI),
        .rematerialize = true,
        .certify = true,
    };
    Tier1EmitResult emitted;
    const Tier1EmitError error = planned ? tier1_emit_function(&plan, &options, test->allowed, &test->output, &test->scratch, &emitted, &node) : TIER1_EMIT_INVALID;
    const bool certified = error == TIER1_EMIT_OK && emitted.general && emitted.code_checked && emitted.code_reason == TIER1_CERT_EMITTED_OK;
    tier1_emit_test_expect(test, certified, "the wide join's allocation and emitted code certify");
    if (!certified && test->failures < 20)
    {
        fprintf(stderr, "  wide join error=%u node=%u cause=%u cause_error=%u\n", error, node, (uint32_t)diagnostic.cause, diagnostic.error);
    }
    const bool shaped = certified && emitted.cfg_input.predecessor_offsets[n + 2] - emitted.cfg_input.predecessor_offsets[n + 1] == n + 1 && emitted.cfg_input.phi_count == 2;
    tier1_emit_test_expect(test, !certified || shaped, "the wide join is one block of every exit's predecessors and both phis");
    void* executable = MAP_FAILED;
    uint64_t bytes = 0;
    if (shaped && tier1_emit_test_load(test, &emitted.code, &executable, &bytes))
    {
        bool returned = true;
        for (uint64_t p = 0; p <= (uint64_t)n + 1; p += 1)
        {
            // p = 0 and p = n + 1 leave through block n (d passes zero, or reaches it past the chain).
            const bool chain = p >= 1 && p <= n;
            const uint64_t exit = chain ? p - 1 : n;
            const uint64_t low = chain ? 2 * exit + 2 : p;
            const uint64_t high = chain ? p + exit / 2 + 1 : 1;
            const uint64_t expected = low + (high << BUSTER_TIER1_JOIN_PAIRS_TEST_SHIFT);
            returned = returned && tier1_join_pairs_call(executable, p) == expected;
        }
        tier1_emit_test_expect(test, returned, "every exit of the wide join returns its own predecessor's phi operands");
    }
    if (executable != MAP_FAILED)
    {
        munmap(executable, bytes);
    }
    arena_pop_to(&test->output, 0);
    arena_pop_to(&test->scratch, 0);
    arena_pop_to(&test->input, 0);
}

static void tier1_join_pairs_tests(Tier1EmitTest* test)
{
    test->terms = 2;
    test->width = 8;
    test->selects = false;
    tier1_join_pairs_table_tests(test);
    tier1_join_pairs_wide_tests(test);
}
