// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Original real-IR/selector tests for #143's selected-use adapter. The independent oracle searches CFG paths from
// each block for a use before definition, rather than iterating the production bitset equations. Corpus source
// lowering is not represented by these fixtures. Include after dominators.c and tier1_liveness.c.

#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <unistd.h>

typedef struct Tier1LivenessTest Tier1LivenessTest;
struct Tier1LivenessTest
{
    uint64_t checks;
    uint64_t failures;
    uint32_t seed;
    Arena input;
    Arena left;
    Arena right;
    Arena scratch;
    uint8_t* allowed;
};

static void tier1_liveness_test_expect(Tier1LivenessTest* test, bool condition, const char* what)
{
    test->checks += 1;
    if (!condition)
    {
        if (test->failures < 12)
        {
            fprintf(stderr, "tier1-liveness: %s (seed=%u)\n", what, test->seed);
        }
        test->failures += 1;
    }
}

static void tier1_liveness_test_node(IrFunction* function, uint32_t node, uint32_t op, uint32_t type, uint32_t a, uint32_t b, uint32_t c)
{
    function->op[node] = (uint8_t)op;
    function->type[node] = (uint8_t)type;
    function->a[node] = a;
    function->b[node] = b;
    function->c[node] = c;
}

static bool tier1_liveness_test_plan(Tier1LivenessTest* test, const IrFunction* function, Tier1SelectPlan* plan, IrCfg* cfg)
{
    bool valid = ir_build_cfg(function, &test->input, &test->scratch, cfg) == IR_OK;
    Dominators dominators = { 0 };
    if (valid)
    {
        const DominatorCfg graph = {
            .block_count = cfg->block_count,
            .edge_count = cfg->edge_count,
            .entry = 0,
            .successor_offsets = cfg->successor_offsets,
            .successors = cfg->successors,
            .predecessor_offsets = cfg->predecessor_offsets,
            .predecessors = cfg->predecessors,
        };
        DominatorOptions options = dominators_options();
        options.outputs = 0;
        valid = dominators_analyze(&test->input, &test->scratch, &graph, options, &dominators) == DOMINATOR_OK;
    }
    if (valid)
    {
        const IrDominance view = {
            .enter = dominators.preorder,
            .leave = dominators.subtree_end,
            .block_count = cfg->block_count,
        };
        uint32_t error_node;
        valid = tier1_select_plan(function, &view, &test->input, &test->scratch, plan, &error_node) == TIER1_SELECT_OK;
        if (!valid && test->failures < 12)
        {
            fprintf(stderr, "tier1-liveness: planner rejected node %u\n", error_node);
        }
    }
    tier1_liveness_test_expect(test, valid, "real IR, dominators and selector plan accepted");
    return valid;
}

static bool tier1_liveness_test_reaches_use(const Tier1SelectPlan* plan, const IrCfg* cfg, uint32_t value, uint32_t begin, uint8_t* seen, uint32_t* pending)
{
    memset(seen, 0, cfg->block_count);
    uint32_t count = 1;
    pending[0] = begin;
    seen[begin] = 1;
    bool found = false;
    const IrFunction* function = plan->function;
    while (!found && count != 0)
    {
        const uint32_t block = pending[--count];
        // The supported SSA subset has no uses before the definition in its own block and no phi edges.
        if (cfg->instruction_blocks[value] != block || function->op[value] == IR_PARAM)
        {
            for (uint32_t node = function->block_offsets[block]; !found && node < function->block_offsets[block + 1]; node += 1)
            {
                for (uint32_t use = plan->effective_use_offsets[node]; use < plan->effective_use_offsets[node + 1]; use += 1)
                {
                    found |= plan->effective_use_values[use] == value;
                }
            }
            for (uint32_t edge = cfg->successor_offsets[block]; !found && edge < cfg->successor_offsets[block + 1]; edge += 1)
            {
                const uint32_t next = cfg->successors[edge];
                if (!seen[next])
                {
                    pending[count++] = next;
                    seen[next] = 1;
                }
            }
        }
    }
    return found;
}

static void tier1_liveness_test_oracle(Tier1LivenessTest* test, const Tier1SelectPlan* plan, const IrCfg* cfg, const Tier1Liveness* live)
{
    const IrFunction* function = plan->function;
    uint8_t* seen = malloc(cfg->block_count);
    uint32_t* pending = malloc((uint64_t)cfg->block_count * sizeof(uint32_t));
    const bool allocated = seen && pending;
    tier1_liveness_test_expect(test, allocated, "independent graph-search scratch allocated");
    uint32_t cross_values = 0;
    for (uint32_t interval = 0; allocated && interval < live->allocation.count; interval += 1)
    {
        const uint32_t value = live->allocation.values[interval];
        uint32_t first = function->op[value] == IR_PARAM ? 0 : value * 2 + 1;
        uint32_t end = first + 1;
        uint32_t uses = 0;
        bool cross = false;
        for (uint32_t node = 0; node < function->instruction_count; node += 1)
        {
            for (uint32_t use = plan->effective_use_offsets[node]; use < plan->effective_use_offsets[node + 1]; use += 1)
            {
                if (plan->effective_use_values[use] == value)
                {
                    const uint32_t position = node * 2;
                    const uint32_t offset = live->allocation.use_offsets[interval] + uses;
                    tier1_liveness_test_expect(test, offset < live->allocation.use_offsets[interval + 1] && live->allocation.use_positions[offset] == position, "retained CSR is the exact sorted selected-use sequence");
                    uses += 1;
                    end = end > position ? end : position + 1;
                    cross |= cfg->instruction_blocks[value] != cfg->instruction_blocks[node];
                    cross |= function->op[value] == IR_PARAM && cfg->predecessor_offsets[1] != 0;
                }
            }
        }
        tier1_liveness_test_expect(test, uses == live->allocation.use_offsets[interval + 1] - live->allocation.use_offsets[interval], "no invented or dropped uses");
        if (cross)
        {
            cross_values += 1;
            for (uint32_t block = 0; block < cfg->block_count; block += 1)
            {
                if (tier1_liveness_test_reaches_use(plan, cfg, value, block, seen, pending))
                {
                    const uint32_t boundary = function->block_offsets[block] * 2;
                    first = first < boundary ? first : boundary;
                }
                bool out = false;
                for (uint32_t edge = cfg->successor_offsets[block]; !out && edge < cfg->successor_offsets[block + 1]; edge += 1)
                {
                    out = tier1_liveness_test_reaches_use(plan, cfg, value, cfg->successors[edge], seen, pending);
                }
                if (out)
                {
                    const uint32_t boundary = function->block_offsets[block + 1] * 2;
                    end = end > boundary ? end : boundary;
                }
            }
        }
        tier1_liveness_test_expect(test, live->allocation.starts[interval] == first && live->allocation.ends[interval] == end, "interval envelope equals independent path-search liveness");
        if (function->op[value] == IR_PARAM)
        {
            tier1_liveness_test_expect(test, first == 0 && live->allocation.allowed_registers[interval] == tier1_liveness_parameter_mask(function, function->a[value]), "incoming parameter is live from entry in its SysV register");
        }
    }
    tier1_liveness_test_expect(test, cross_values == live->cross_block_values, "only actual cross-block selected uses enter the dense matrix");
    free(pending);
    free(seen);
}

// Builds `plan`'s liveness into `live` and checks it against the independent path search (tier1_liveness_test_oracle).
static bool tier1_liveness_test_build(Tier1LivenessTest* test, const Tier1SelectPlan* plan, const IrCfg* cfg, Tier1Liveness* live)
{
    arena_pop_to(&test->right, 0);
    const uint64_t scratch_mark = test->scratch.length;
    const bool valid = tier1_liveness_build(plan, &test->right, &test->scratch, live) == TIER1_LIVENESS_OK;
    tier1_liveness_test_expect(test, test->scratch.length == scratch_mark, "the adapter restores scratch");
    tier1_liveness_test_expect(test, valid, "the adapter accepts the real selected plan");
    if (valid)
    {
        tier1_liveness_test_oracle(test, plan, cfg, live);
    }
    return valid;
}

static __attribute__((no_sanitize("function"))) uint64_t tier1_liveness_test_execute(const uint8_t* code, uint64_t a, uint64_t b)
{
    return ((uint64_t (*)(uint64_t, uint64_t))code)(a, b);
}

static void tier1_liveness_test_emit(Tier1LivenessTest* test, const Tier1SelectPlan* plan, const Tier1Liveness* live, Arena* arena, bool execute)
{
    Tier1Allocation allocation;
    const Tier1AllocationError allocated = tier1_allocate(&live->allocation, arena, &allocation);
    const bool valid = allocated == TIER1_ALLOCATION_OK && tier1_allocation_verify(&live->allocation, &allocation);
    tier1_liveness_test_expect(test, valid, "actual allocator verifies the selected-use intervals");
    if (valid)
    {
        Tier1SelectCode code;
        uint32_t error_node;
        const Tier1SelectError emitted = tier1_select_emit(plan, allocation.value_registers, test->allowed, arena, &code, &error_node);
        tier1_liveness_test_expect(test, emitted == TIER1_SELECT_OK && x86_validate(code.records, code.count) == code.count, "actual selector consumes allocated registers");
        if (execute && emitted == TIER1_SELECT_OK)
        {
            const uint64_t capacity = 8192;
            uint8_t* machine = mmap(0, capacity, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
            bool ready = machine != MAP_FAILED && code.branch_count == 0 && BUSTER_X86_ENCODER_CAPACITY(code.count) <= capacity;
            if (ready)
            {
                const int64_t length = x86_encode(code.records, code.count, machine, capacity, 0, 0);
                ready = length > 0 && mprotect(machine, capacity, PROT_READ | PROT_EXEC) == 0;
            }
            tier1_liveness_test_expect(test, ready, "the allocated folded function encodes");
            for (uint64_t i = 0; ready && i < 64; i += 1)
            {
                const uint64_t a = UINT64_C(11939) * i;
                const uint64_t b = UINT64_C(7777771) * (i + 7);
                tier1_liveness_test_expect(test, tier1_liveness_test_execute(machine, a, b) == ~a + (b << 3), "selected-use allocation preserves executed folded arithmetic");
            }
            if (machine != MAP_FAILED)
            {
                munmap(machine, capacity);
            }
        }
    }
}

static void tier1_liveness_test_fold(Tier1LivenessTest* test)
{
    arena_pop_to(&test->input, 0);
    const IrSizes sizes = { .instruction_count = 7, .block_count = 1, .constant_count = 1, .parameter_count = 2 };
    IrFunction function;
    bool valid = ir_create(&test->input, &sizes, &function) == IR_OK;
    if (valid)
    {
        function.result_type = IR_I64;
        function.parameter_types[0] = IR_I64;
        function.parameter_types[1] = IR_I64;
        function.constants[0].low = 3;
        function.block_offsets[1] = 7;
        tier1_liveness_test_node(&function, 0, IR_PARAM, IR_I64, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_liveness_test_node(&function, 1, IR_PARAM, IR_I64, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_liveness_test_node(&function, 2, IR_CONST, IR_I64, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_liveness_test_node(&function, 3, IR_SHL, IR_I64, 1, 2, BUSTER_IR_NONE);
        tier1_liveness_test_node(&function, 4, IR_NOT, IR_I64, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_liveness_test_node(&function, 5, IR_ADD, IR_I64, 4, 3, BUSTER_IR_NONE);
        tier1_liveness_test_node(&function, 6, IR_RET, IR_VOID, 5, BUSTER_IR_NONE, BUSTER_IR_NONE);
        Tier1SelectPlan plan;
        IrCfg cfg;
        valid = tier1_liveness_test_plan(test, &function, &plan, &cfg);
        if (valid)
        {
            Tier1Liveness vector;
            valid = tier1_liveness_test_build(test, &plan, &cfg, &vector);
            tier1_liveness_test_expect(test, plan.covered[3] != 0, "fixture really folds the shift into its later consumer");
            if (valid)
            {
                tier1_liveness_test_expect(test, vector.cross_block_values == 0 && vector.matrix_bytes == 0, "local-only values allocate no bitset rows");
                for (uint32_t interval = 0; interval < vector.allocation.count; interval += 1)
                {
                    const uint32_t value = vector.allocation.values[interval];
                    tier1_liveness_test_expect(test, value != 3, "covered shift has no physical definition");
                    if (value == 1)
                    {
                        tier1_liveness_test_expect(test, vector.allocation.ends[interval] == 11, "folded shift source stays live until the ADD use");
                    }
                }
                tier1_liveness_test_emit(test, &plan, &vector, &test->right, true);
                const uint64_t mark = test->input.length;
                Tier1Liveness same_arena;
                tier1_liveness_test_expect(test, tier1_liveness_build(&plan, &test->input, &test->scratch, &same_arena) == TIER1_LIVENESS_OK, "retained plan and output may occupy successive arena regions");
                arena_pop_to(&test->input, mark);
            }
            Tier1Liveness sentinel;
            memset(&sentinel, 0x5a, sizeof(sentinel));
            Tier1Liveness rejected = sentinel;
            const uint64_t mark = test->right.length;
            const uint32_t saved = plan.effective_use_offsets[7];
            plan.effective_use_offsets[7] = UINT32_MAX;
            tier1_liveness_test_expect(test, tier1_liveness_build(&plan, &test->right, &test->scratch, &rejected) == TIER1_LIVENESS_INVALID, "malformed use offsets fail closed");
            plan.effective_use_offsets[7] = saved;
            tier1_liveness_test_expect(test, test->right.length == mark && memcmp(&sentinel, &rejected, sizeof(sentinel)) == 0, "invalid input is transactional");
            const uint32_t saved_value = plan.effective_use_values[0];
            plan.effective_use_values[0] = 3;
            tier1_liveness_test_expect(test, tier1_liveness_build(&plan, &test->right, &test->scratch, &rejected) == TIER1_LIVENESS_INVALID, "a selected use of a covered value fails closed");
            plan.effective_use_values[0] = saved_value;
            Arena tiny = arena_reserve(64);
            tier1_liveness_test_expect(test, tier1_liveness_build(&plan, &tiny, &test->scratch, &rejected) == TIER1_LIVENESS_MEMORY && tiny.length == 0, "allocation exhaustion restores the arena");
            arena_release(&tiny);
            tier1_liveness_test_expect(test, tier1_liveness_build(&plan, &test->right, &test->right, &rejected) == TIER1_LIVENESS_INVALID, "same output and scratch arena is rejected");
            IrFunction oversized = function;
            oversized.instruction_count = BUSTER_TIER1_ALLOCATE_MAX_INPUTS + 1;
            Tier1SelectPlan oversized_plan = plan;
            oversized_plan.function = &oversized;
            tier1_liveness_test_expect(test, tier1_liveness_build(&oversized_plan, &test->right, &test->scratch, &rejected) == TIER1_LIVENESS_LIMIT, "oversized instruction count fails before reading borrowed columns");
        }
    }
    tier1_liveness_test_expect(test, valid, "fold fixture completed");
}

static uint32_t tier1_liveness_test_random(uint32_t* state)
{
    *state = *state * 1664525u + 1013904223u;
    return *state;
}

static void tier1_liveness_test_empty(Tier1LivenessTest* test)
{
    arena_pop_to(&test->input, 0);
    arena_pop_to(&test->left, 0);
    arena_pop_to(&test->right, 0);
    const IrSizes sizes = { 0 };
    IrFunction function;
    Tier1SelectPlan plan;
    uint32_t error_node;
    bool valid = ir_create(&test->input, &sizes, &function) == IR_OK &&
                 tier1_select_plan(&function, 0, &test->input, &test->scratch, &plan, &error_node) == TIER1_SELECT_OK;
    Tier1Liveness vector;
    valid = valid && tier1_liveness_build(&plan, &test->right, &test->scratch, &vector) == TIER1_LIVENESS_OK;
    tier1_liveness_test_expect(test, valid, "empty real IR and selector plan accepted");
    if (valid)
    {
        tier1_liveness_test_expect(test, vector.allocation.count == 0 && vector.allocation.use_count == 0 && vector.matrix_bytes == 0, "empty input has no intervals, uses or matrices");
    }
}

static void tier1_liveness_test_entry_loop(Tier1LivenessTest* test)
{
    arena_pop_to(&test->input, 0);
    const IrSizes sizes = { .instruction_count = 5, .block_count = 1, .parameter_count = 2 };
    IrFunction function;
    bool valid = ir_create(&test->input, &sizes, &function) == IR_OK;
    if (valid)
    {
        function.result_type = IR_VOID;
        function.parameter_types[0] = IR_I64;
        function.parameter_types[1] = IR_I64;
        function.block_offsets[1] = 5;
        tier1_liveness_test_node(&function, 0, IR_PARAM, IR_I64, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_liveness_test_node(&function, 1, IR_PARAM, IR_I64, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_liveness_test_node(&function, 2, IR_ADD, IR_I64, 0, 1, BUSTER_IR_NONE);
        tier1_liveness_test_node(&function, 3, IR_NOT, IR_I64, 2, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_liveness_test_node(&function, 4, IR_BR, IR_VOID, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        Tier1SelectPlan plan;
        IrCfg cfg;
        valid = tier1_liveness_test_plan(test, &function, &plan, &cfg);
        if (valid)
        {
            Tier1Liveness vector;
            valid = tier1_liveness_test_build(test, &plan, &cfg, &vector);
            if (valid)
            {
                tier1_liveness_test_expect(test, vector.cross_block_values == 2 && vector.allocation.ends[0] == 10 && vector.allocation.ends[1] == 10, "PARAMs stay live through the entry backedge despite no later local use");
                tier1_liveness_test_emit(test, &plan, &vector, &test->right, false);
            }
        }
    }
    tier1_liveness_test_expect(test, valid, "entry-self-loop parameter fixture completed");
}

static void tier1_liveness_test_loop_definition(Tier1LivenessTest* test)
{
    arena_pop_to(&test->input, 0);
    const IrSizes sizes =
    {
        .instruction_count = 8,
        .block_count = 4,
        .parameter_count = 1,
    };
    IrFunction function;
    bool valid = ir_create(&test->input, &sizes, &function) == IR_OK;
    if (valid)
    {
        function.result_type = IR_I64;
        function.parameter_types[0] = IR_I64;
        function.block_offsets[1] = 2;
        function.block_offsets[2] = 4;
        function.block_offsets[3] = 7;
        function.block_offsets[4] = 8;
        tier1_liveness_test_node(&function, 0, IR_PARAM, IR_I64, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_liveness_test_node(&function, 1, IR_BR, IR_VOID, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_liveness_test_node(&function, 2, IR_NOT, IR_I64, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_liveness_test_node(&function, 3, IR_BR, IR_VOID, 2, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_liveness_test_node(&function, 4, IR_NOT, IR_I64, 2, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_liveness_test_node(&function, 5, IR_ICMP, IR_I1, 0, 2, IR_ULT);
        tier1_liveness_test_node(&function, 6, IR_CBR, IR_VOID, 5, 1, 3);
        tier1_liveness_test_node(&function, 7, IR_RET, IR_VOID, 4, BUSTER_IR_NONE, BUSTER_IR_NONE);
        Tier1SelectPlan plan;
        IrCfg cfg;
        valid = tier1_liveness_test_plan(test, &function, &plan, &cfg);
        if (valid)
        {
            Tier1Liveness vector;
            valid = tier1_liveness_test_build(test, &plan, &cfg, &vector);
            if (valid)
            {
                uint8_t seen[4];
                uint32_t pending[4];
                tier1_liveness_test_expect(test, !tier1_liveness_test_reaches_use(&plan, &cfg, 2, 1, seen, pending) && tier1_liveness_test_reaches_use(&plan, &cfg, 2, 2, seen, pending), "loop definition kills the old value on the backedge before its next use");
                bool found = false;
                for (uint32_t interval = 0; interval < vector.allocation.count; interval += 1)
                {
                    if (vector.allocation.values[interval] == 2)
                    {
                        found = true;
                        tier1_liveness_test_expect(test, vector.allocation.starts[interval] == 5 && vector.allocation.ends[interval] == 13, "cross-block loop value begins at its definition and ends at its last selected use");
                    }
                }
                tier1_liveness_test_expect(test, found && plan.covered[5] != 0, "loop fixture retains the nonparameter definition and folds the compare into its branch");
                tier1_liveness_test_emit(test, &plan, &vector, &test->right, false);
            }
        }
    }
    tier1_liveness_test_expect(test, valid, "cyclic nonparameter-definition fixture completed");
}

static void tier1_liveness_test_cfg(Tier1LivenessTest* test, uint32_t blocks, uint32_t* state)
{
    arena_pop_to(&test->input, 0);
    const IrSizes sizes = { .instruction_count = 3 + (blocks - 1) * 4, .block_count = blocks, .parameter_count = 2 };
    IrFunction function;
    bool valid = ir_create(&test->input, &sizes, &function) == IR_OK;
    if (valid)
    {
        function.result_type = IR_I64;
        function.parameter_types[0] = IR_I64;
        function.parameter_types[1] = IR_I64;
        tier1_liveness_test_node(&function, 0, IR_PARAM, IR_I64, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_liveness_test_node(&function, 1, IR_PARAM, IR_I64, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_liveness_test_node(&function, 2, IR_BR, IR_VOID, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
        for (uint32_t block = 1; block < blocks; block += 1)
        {
            const uint32_t first = 3 + (block - 1) * 4;
            function.block_offsets[block] = first;
            tier1_liveness_test_node(&function, first, IR_NOT, IR_I64, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
            tier1_liveness_test_node(&function, first + 1, IR_ADD, IR_I64, first, 1, BUSTER_IR_NONE);
            tier1_liveness_test_node(&function, first + 2, IR_ICMP, IR_I1, 0, 1, IR_ULT);
            if (block + 1 < blocks)
            {
                const uint32_t other = 1 + tier1_liveness_test_random(state) % (blocks - 1);
                tier1_liveness_test_node(&function, first + 3, IR_CBR, IR_VOID, first + 2, block + 1, other);
            }
            else
            {
                tier1_liveness_test_node(&function, first + 3, IR_RET, IR_VOID, first + 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
            }
        }
        function.block_offsets[blocks] = function.instruction_count;
        Tier1SelectPlan plan;
        IrCfg cfg;
        valid = tier1_liveness_test_plan(test, &function, &plan, &cfg);
        if (valid)
        {
            Tier1Liveness vector;
            valid = tier1_liveness_test_build(test, &plan, &cfg, &vector);
            if (valid)
            {
                tier1_liveness_test_emit(test, &plan, &vector, &test->right, false);
            }
        }
    }
    tier1_liveness_test_expect(test, valid, "random accepted cyclic CFG completed");
}

// #1379's batches (tier1_liveness_batch) prove 16 nodes at a time and leave the rest to each node's own checks: a
// planted error at every node of a function of several batches and blocks must give the plan's verdict, and the first
// of two errors must decide it, wherever they fall in their batches. The function is tier1_liveness_test_cfg's shape
// with fixed branches: each block's NOT of the first parameter, ADD of that and the second, and ICMP the CBR folds.
static void tier1_liveness_test_batches(Tier1LivenessTest* test, uint32_t blocks, bool joins)
{
    arena_pop_to(&test->input, 0);
    // With `joins`, each block after the second starts with a phi of the first parameter from its one predecessor,
    // which its NOT reads.
    const uint32_t phis = joins && blocks > 2 ? blocks - 2 : 0;
    const IrSizes sizes = { .instruction_count = 3 + (blocks - 1) * 4 + phis, .block_count = blocks, .parameter_count = 2, .extra_count = phis * 2 };
    IrFunction function;
    bool valid = ir_create(&test->input, &sizes, &function) == IR_OK;
    if (valid)
    {
        function.result_type = IR_I64;
        function.parameter_types[0] = IR_I64;
        function.parameter_types[1] = IR_I64;
        tier1_liveness_test_node(&function, 0, IR_PARAM, IR_I64, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_liveness_test_node(&function, 1, IR_PARAM, IR_I64, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_liveness_test_node(&function, 2, IR_BR, IR_VOID, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
        uint32_t first = 3;
        for (uint32_t block = 1; block < blocks; block += 1)
        {
            function.block_offsets[block] = first;
            uint32_t source = 0;
            if (joins && block > 1)
            {
                const uint32_t join = (block - 2) * 2;
                function.extra[join] = block - 1;
                function.extra[join + 1] = 0;
                tier1_liveness_test_node(&function, first, IR_PHI, IR_I64, join, 1, BUSTER_IR_NONE);
                source = first;
                first += 1;
            }
            tier1_liveness_test_node(&function, first, IR_NOT, IR_I64, source, BUSTER_IR_NONE, BUSTER_IR_NONE);
            tier1_liveness_test_node(&function, first + 1, IR_ADD, IR_I64, first, 1, BUSTER_IR_NONE);
            tier1_liveness_test_node(&function, first + 2, IR_ICMP, IR_I1, 0, 1, IR_ULT);
            if (block + 1 < blocks)
            {
                tier1_liveness_test_node(&function, first + 3, IR_CBR, IR_VOID, first + 2, block + 1, 1);
            }
            else
            {
                tier1_liveness_test_node(&function, first + 3, IR_RET, IR_VOID, first + 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
            }
            first += 4;
        }
        function.block_offsets[blocks] = function.instruction_count;
    }
    Tier1SelectPlan plan;
    IrCfg cfg;
    valid = valid && tier1_liveness_test_plan(test, &function, &plan, &cfg);
    const uint32_t count = function.instruction_count;
    const uint64_t scratch_mark = test->scratch.length;
    // The straight-line consumer refuses a phi (its first is node 7, in the third block), and takes the rest.
    const Tier1LivenessError straight_valid = phis != 0 ? TIER1_LIVENESS_UNSUPPORTED : TIER1_LIVENESS_OK;
    tier1_liveness_test_expect(test, !valid || tier1_liveness_validate_plan(&plan, &test->scratch, true) == TIER1_LIVENESS_OK, "the batches' fixture plan is valid for the CFG consumer");
    tier1_liveness_test_expect(test, !valid || tier1_liveness_validate_plan(&plan, &test->scratch, false) == straight_valid, "the straight-line consumer refuses the fixture's phis alone");
    // A node with an effective use, and the nodes with none of the CFG consumer's own kinds of rule.
    uint32_t covered_value = BUSTER_IR_NONE;
    for (uint32_t node = 0; valid && node < count; node += 1)
    {
        covered_value = covered_value == BUSTER_IR_NONE && plan.covered[node] != 0 ? node : covered_value;
    }
    tier1_liveness_test_expect(test, !valid || blocks < 3 || covered_value != BUSTER_IR_NONE, "the batches' fixture folds a comparison into its branch");
    uint32_t planted = 0;
    for (uint32_t node = 0; valid && node < count; node += 1)
    {
        const bool ordinary = function.op[node] != IR_PARAM && function.op[node] != IR_PHI;
        // Two covers.
        const uint8_t cover = plan.covered[node];
        plan.covered[node] = 2;
        tier1_liveness_test_expect(test, tier1_liveness_validate_plan(&plan, &test->scratch, true) == TIER1_LIVENESS_INVALID, "a node covered twice is refused in any lane");
        plan.covered[node] = cover;
        // A pattern of a call's rule on an operation that is no call.
        const uint8_t rule = plan.patterns[node].rule;
        plan.patterns[node].rule = TIER1_RULE_CALL;
        tier1_liveness_test_expect(test, !ordinary || tier1_liveness_validate_plan(&plan, &test->scratch, true) == TIER1_LIVENESS_INVALID, "a call's rule on another operation is refused in any lane");
        // A division by a register, which the straight-line consumer doesn't take, and an error after it.
        plan.patterns[node].rule = TIER1_RULE_DIVIDE;
        if (ordinary && cover == 0 && phis == 0)
        {
            tier1_liveness_test_expect(test, tier1_liveness_validate_plan(&plan, &test->scratch, false) == TIER1_LIVENESS_UNSUPPORTED, "a division by a register is the CFG consumer's in any lane");
            for (uint32_t later = node + 1; later < count; later += 7)
            {
                const uint8_t saved = plan.covered[later];
                plan.covered[later] = 2;
                tier1_liveness_test_expect(test, tier1_liveness_validate_plan(&plan, &test->scratch, false) == TIER1_LIVENESS_UNSUPPORTED, "an earlier node's refusal decides over a later node's error");
                plan.covered[later] = saved;
            }
            for (uint32_t earlier = 0; earlier < node; earlier += 5)
            {
                const uint8_t saved = plan.covered[earlier];
                plan.covered[earlier] = 2;
                tier1_liveness_test_expect(test, tier1_liveness_validate_plan(&plan, &test->scratch, false) == TIER1_LIVENESS_INVALID, "an earlier node's error decides over a later node's refusal");
                plan.covered[earlier] = saved;
            }
        }
        plan.patterns[node].rule = rule;
        // A phi's own pattern: uncovered, of the phi rule.
        if (function.op[node] == IR_PHI)
        {
            plan.covered[node] = 1;
            tier1_liveness_test_expect(test, tier1_liveness_validate_plan(&plan, &test->scratch, true) == TIER1_LIVENESS_INVALID, "a covered phi is refused in any lane");
            // Its reader, the NOT after it, would refuse its own type: the phi's error comes first.
            const uint8_t reader = function.type[node + 1];
            function.type[node + 1] = IR_I128;
            tier1_liveness_test_expect(test, tier1_liveness_validate_plan(&plan, &test->scratch, true) == TIER1_LIVENESS_INVALID, "a covered phi's error decides over its reader's refusal");
            function.type[node + 1] = reader;
            plan.covered[node] = cover;
            plan.patterns[node].rule = TIER1_RULE_ROW;
            tier1_liveness_test_expect(test, tier1_liveness_validate_plan(&plan, &test->scratch, true) == TIER1_LIVENESS_INVALID, "a phi of another rule is refused in any lane");
            plan.patterns[node].rule = rule;
        }
        // A float, which the CFG consumer alone takes, and a 128-bit integer, which neither does.
        const uint8_t type = function.type[node];
        if (ordinary && type != IR_VOID)
        {
            function.type[node] = IR_F32;
            tier1_liveness_test_expect(test, tier1_liveness_validate_plan(&plan, &test->scratch, true) == TIER1_LIVENESS_OK, "a float is the CFG consumer's in any lane");
            tier1_liveness_test_expect(test, phis != 0 || tier1_liveness_validate_plan(&plan, &test->scratch, false) == TIER1_LIVENESS_UNSUPPORTED, "a float isn't the straight-line consumer's in any lane");
            function.type[node] = IR_I128;
            tier1_liveness_test_expect(test, tier1_liveness_validate_plan(&plan, &test->scratch, true) == TIER1_LIVENESS_UNSUPPORTED, "a 128-bit integer is neither consumer's in any lane");
            function.type[node] = type;
        }
        // A slice that ends before it begins.
        const uint32_t begin = plan.effective_use_offsets[node];
        const uint32_t end = plan.effective_use_offsets[node + 1];
        if (begin != 0)
        {
            plan.effective_use_offsets[node + 1] = begin - 1;
            tier1_liveness_test_expect(test, tier1_liveness_validate_plan(&plan, &test->scratch, true) == TIER1_LIVENESS_INVALID, "an unordered use slice is refused in any lane");
            plan.effective_use_offsets[node + 1] = end;
        }
        // Each effective use's value: the node itself, a void one, a covered one, one past the function, and one of a
        // later block, which the CFG consumer alone takes.
        for (uint32_t use = begin; use < end; use += 1)
        {
            const uint32_t value = plan.effective_use_values[use];
            const uint32_t block = cfg.instruction_blocks[node];
            const uint32_t values[] = { node, 2, covered_value, count, count - 2 };
            for (uint32_t k = 0; k < sizeof(values) / sizeof(values[0]); k += 1)
            {
                plan.effective_use_values[use] = values[k];
                // The last block's comparison, which its return doesn't fold: before the node, or in a later block.
                const bool before = k == 4 && values[k] < node;
                const bool beyond = k == 4 && values[k] >= function.block_offsets[block + 1];
                const Tier1LivenessError cfg_error = tier1_liveness_validate_plan(&plan, &test->scratch, true);
                tier1_liveness_test_expect(test, cfg_error == (before || beyond ? TIER1_LIVENESS_OK : TIER1_LIVENESS_INVALID), "a use's value is ordered, uncovered, typed and within the function in any lane");
                tier1_liveness_test_expect(test, k != 4 || phis != 0 || tier1_liveness_validate_plan(&plan, &test->scratch, false) == (before ? TIER1_LIVENESS_OK : TIER1_LIVENESS_INVALID), "the straight-line consumer takes no later block's value");
                planted += 1;
            }
            plan.effective_use_values[use] = value;
        }
    }
    tier1_liveness_test_expect(test, !valid || planted >= count, "the batches' fixture planted its uses' errors");
    tier1_liveness_test_expect(test, test->scratch.length == scratch_mark, "plan validation restores its scratch");
    tier1_liveness_test_expect(test, !valid || tier1_liveness_validate_plan(&plan, &test->scratch, true) == TIER1_LIVENESS_OK, "the batches' fixture is restored after each planted error");
    tier1_liveness_test_expect(test, !valid || tier1_liveness_validate_plan(&plan, &test->scratch, false) == straight_valid, "the batches' fixture is restored for the straight-line consumer");
    tier1_liveness_test_expect(test, valid, "batches' fixture completed");
}

static void tier1_liveness_test_many_values(Tier1LivenessTest* test, uint32_t count)
{
    arena_pop_to(&test->input, 0);
    const IrSizes sizes = { .instruction_count = count * 2 + 2, .block_count = 2, .constant_count = count };
    IrFunction function;
    bool valid = ir_create(&test->input, &sizes, &function) == IR_OK;
    if (valid)
    {
        function.result_type = IR_I64;
        function.block_offsets[1] = count + 1;
        function.block_offsets[2] = function.instruction_count;
        for (uint32_t i = 0; i < count; i += 1)
        {
            function.constants[i].low = i + 17;
            tier1_liveness_test_node(&function, i, IR_CONST, IR_I64, i, BUSTER_IR_NONE, BUSTER_IR_NONE);
            tier1_liveness_test_node(&function, count + 1 + i, IR_NOT, IR_I64, i, BUSTER_IR_NONE, BUSTER_IR_NONE);
        }
        tier1_liveness_test_node(&function, count, IR_BR, IR_VOID, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_liveness_test_node(&function, count * 2 + 1, IR_RET, IR_VOID, count * 2, BUSTER_IR_NONE, BUSTER_IR_NONE);
        Tier1SelectPlan plan;
        IrCfg cfg;
        valid = tier1_liveness_test_plan(test, &function, &plan, &cfg);
        if (valid)
        {
            Tier1Liveness vector;
            valid = tier1_liveness_test_build(test, &plan, &cfg, &vector);
            tier1_liveness_test_expect(test, valid && vector.cross_block_values == count, "actual selected values cross dense word/vector boundaries");
        }
    }
    tier1_liveness_test_expect(test, valid, "dense-value boundary fixture completed");
}

static void tier1_liveness_test_guards(Tier1LivenessTest* test)
{
    const long page = sysconf(_SC_PAGESIZE);
    uint8_t* mapping = mmap(0, page * 2, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    const bool allocated = mapping != MAP_FAILED && mprotect(mapping, page, PROT_READ | PROT_WRITE) == 0;
    tier1_liveness_test_expect(test, allocated, "guarded kernel input allocated");
    if (allocated)
    {
        for (uint32_t count = 0; count <= 65; count += 1)
        {
            uint8_t* cross = mapping + page - count;
            // The definition: each crossing value's dense ID is the crossing values before it, every other value's
            // none; the values in order, then the tail's canary.
            uint32_t expected_ids[65];
            uint32_t expected_values[65];
            uint32_t ids[65];
            uint32_t values[65];
            memset(expected_values, 0x5a, sizeof(expected_values));
            memset(values, 0x5a, sizeof(values));
            uint32_t expected = 0;
            for (uint32_t i = 0; i < count; i += 1)
            {
                cross[i] = i % 3 != 0;
                expected_ids[i] = cross[i] ? expected : BUSTER_IR_NONE;
                expected_values[expected] = cross[i] ? i : expected_values[expected];
                expected += cross[i];
            }
            const uint32_t dense = tier1_liveness_dense(cross, count, ids, values);
            tier1_liveness_test_expect(test, dense == expected && memcmp(ids, expected_ids, count * 4) == 0 && memcmp(values, expected_values, sizeof(values)) == 0, "guarded dense compaction and untouched output tail");
        }
        for (uint32_t count = 0; count <= 16; count += 1)
        {
            uint32_t* ids = (uint32_t*)(mapping + page - count * 4);
            // The definition: a bit for each ID but none.
            uint64_t expected[16] = { 0 };
            uint64_t row[16] = { 0 };
            for (uint32_t i = 0; i < count; i += 1)
            {
                ids[i] = i % 5 == 0 ? BUSTER_IR_NONE : i * 3;
                if (ids[i] != BUSTER_IR_NONE)
                {
                    expected[ids[i] / 64] |= UINT64_C(1) << (ids[i] & 63);
                }
            }
            tier1_liveness_set_row(row, ids, count);
            tier1_liveness_test_expect(test, memcmp(row, expected, sizeof(row)) == 0, "guarded collision-combining use/def builder");
        }
    }
    if (mapping != MAP_FAILED)
    {
        munmap(mapping, page * 2);
    }
}

static void tier1_liveness_test_calls(Tier1LivenessTest* test)
{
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
    const uint32_t arguments[] =
    {
        5,
        0,
        1,
        1,
        4,
        2,
    };
    for (uint32_t type = 0; type < sizeof(result_types); type += 1)
    {
        for (uint32_t count = 0; count <= BUSTER_TIER1_SELECT_CALL_ARGUMENTS; count += 1)
        {
            arena_pop_to(&test->input, 0);
            const IrSizes sizes =
            {
                .instruction_count = 11,
                .block_count = 3,
                .extra_count = count,
                .call_count = 1,
                .call_type_count = count,
                .parameter_count = 6,
            };
            IrFunction function;
            bool valid = ir_create(&test->input, &sizes, &function) == IR_OK;
            if (valid)
            {
                function.result_type = result_types[type];
                function.symbol_count = 2;
                function.block_offsets[1] = 7;
                function.block_offsets[2] = 9;
                function.block_offsets[3] = 11;
                memcpy(function.parameter_types, parameter_types, sizeof(parameter_types));
                for (uint32_t p = 0; p < 6; p += 1)
                {
                    tier1_liveness_test_node(&function, p, IR_PARAM, parameter_types[p], p, BUSTER_IR_NONE, BUSTER_IR_NONE);
                }
                for (uint32_t p = 0; p < count; p += 1)
                {
                    function.extra[p] = arguments[p];
                    function.call_types[p] = parameter_types[arguments[p]];
                }
                function.calls[0] = (IrCall)
                {
                    .argument_count = count,
                    .parameter_count = count,
                    .result_type = result_types[type],
                };
                tier1_liveness_test_node(&function, 6, IR_BR, IR_VOID, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
                tier1_liveness_test_node(&function, 7, IR_CALL, result_types[type], 1, 0, BUSTER_IR_NONE);
                tier1_liveness_test_node(&function, 8, IR_BR, IR_VOID, 2, BUSTER_IR_NONE, BUSTER_IR_NONE);
                tier1_liveness_test_node(&function, 9, IR_COPY, IR_I64, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
                tier1_liveness_test_node(&function, 10, IR_RET, IR_VOID, result_types[type] == IR_VOID ? BUSTER_IR_NONE : 7, BUSTER_IR_NONE, BUSTER_IR_NONE);
                Tier1SelectPlan plan;
                IrCfg cfg;
                valid = tier1_liveness_test_plan(test, &function, &plan, &cfg);
                if (valid)
                {
                    Tier1Liveness vector;
                    valid = tier1_liveness_test_build(test, &plan, &cfg, &vector);
                    if (valid)
                    {
                        tier1_liveness_test_expect(test, vector.allocation.count == 7 + (result_types[type] != IR_VOID) && vector.allocation.use_count == count + 1 + (result_types[type] != IR_VOID), "call result and every duplicate argument have exact interval/use counts");
                        bool have_result = false;
                        bool have_live_across = false;
                        for (uint32_t interval = 0; interval < vector.allocation.count; interval += 1)
                        {
                            const uint32_t value = vector.allocation.values[interval];
                            if (value == 7)
                            {
                                have_result = vector.allocation.starts[interval] == 15 && vector.allocation.ends[interval] == 21 && vector.allocation.use_positions[vector.allocation.use_offsets[interval]] == 20;
                            }
                            if (value == 1)
                            {
                                have_live_across = vector.allocation.starts[interval] == 0 && vector.allocation.ends[interval] == 19;
                                if (count >= 4)
                                {
                                    const uint32_t first = vector.allocation.use_offsets[interval];
                                    tier1_liveness_test_expect(test, vector.allocation.use_offsets[interval + 1] - first == 3 && vector.allocation.use_positions[first] == 14 && vector.allocation.use_positions[first + 1] == 14 && vector.allocation.use_positions[first + 2] == 18, "duplicate argument positions precede the same value's live-across use");
                                }
                            }
                        }
                        tier1_liveness_test_expect(test, have_live_across && have_result == (result_types[type] != IR_VOID), "call definition and caller value spanning the call retain their machine positions");
                    }
                    if (count == 6 && result_types[type] == IR_I64)
                    {
                        for (uint32_t mutation = 0; mutation < 5; mutation += 1)
                        {
                            const uint32_t first = plan.effective_use_offsets[7];
                            const uint32_t saved_use = plan.effective_use_values[first];
                            const uint32_t saved_end = plan.effective_use_offsets[8];
                            const Tier1SelectPattern saved_pattern = plan.patterns[7];
                            if (mutation == 0)
                            {
                                plan.effective_use_values[first] = 0;
                            }
                            else if (mutation == 1)
                            {
                                plan.effective_use_offsets[8] -= 1;
                            }
                            else if (mutation == 2)
                            {
                                plan.patterns[7].immediate = 0;
                            }
                            else if (mutation == 3)
                            {
                                plan.patterns[7].rule = TIER1_RULE_LEAF;
                            }
                            else
                            {
                                plan.patterns[7].values[0] = 0;
                            }
                            Tier1Liveness rejected;
                            memset(&rejected, 0xa5, sizeof(rejected));
                            const Tier1Liveness before = rejected;
                            const uint64_t mark = test->left.length;
                            const uint64_t scratch_mark = test->scratch.length;
                            const Tier1LivenessError error = tier1_liveness_build(&plan, &test->left, &test->scratch, &rejected);
                            tier1_liveness_test_expect(test, error == TIER1_LIVENESS_INVALID && test->left.length == mark && test->scratch.length == scratch_mark && memcmp(&rejected, &before, sizeof(rejected)) == 0, "malformed call pattern/use handoff is rejected transactionally");
                            plan.effective_use_values[first] = saved_use;
                            plan.effective_use_offsets[8] = saved_end;
                            plan.patterns[7] = saved_pattern;
                        }
                    }
                }
            }
            tier1_liveness_test_expect(test, valid, "real direct-call selected-use fixture completed");
        }
    }
}

static void tier1_liveness_test_call_fold(Tier1LivenessTest* test)
{
    arena_pop_to(&test->input, 0);
    const IrSizes sizes =
    {
        .instruction_count = 8,
        .block_count = 1,
        .constant_count = 1,
        .call_count = 1,
        .parameter_count = 2,
    };
    IrFunction function;
    bool valid = ir_create(&test->input, &sizes, &function) == IR_OK;
    if (valid)
    {
        function.result_type = IR_I64;
        function.symbol_count = 2;
        function.block_offsets[1] = 8;
        function.parameter_types[0] = IR_I64;
        function.parameter_types[1] = IR_I64;
        function.constants[0].low = 3;
        tier1_liveness_test_node(&function, 0, IR_PARAM, IR_I64, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_liveness_test_node(&function, 1, IR_PARAM, IR_I64, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_liveness_test_node(&function, 2, IR_NOT, IR_I64, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_liveness_test_node(&function, 3, IR_CONST, IR_I64, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_liveness_test_node(&function, 4, IR_SHL, IR_I64, 2, 3, BUSTER_IR_NONE);
        tier1_liveness_test_node(&function, 5, IR_CALL, IR_VOID, 1, 0, BUSTER_IR_NONE);
        tier1_liveness_test_node(&function, 6, IR_ADD, IR_I64, 0, 4, BUSTER_IR_NONE);
        tier1_liveness_test_node(&function, 7, IR_RET, IR_VOID, 6, BUSTER_IR_NONE, BUSTER_IR_NONE);
        Tier1SelectPlan plan;
        IrCfg cfg;
        valid = tier1_liveness_test_plan(test, &function, &plan, &cfg);
        if (valid)
        {
            Tier1Liveness vector;
            valid = tier1_liveness_test_build(test, &plan, &cfg, &vector);
            if (valid)
            {
                bool extended = false;
                for (uint32_t interval = 0; interval < vector.allocation.count; interval += 1)
                {
                    const uint32_t value = vector.allocation.values[interval];
                    tier1_liveness_test_expect(test, value != 4, "folded pre-call shift has no physical definition");
                    if (value == 2)
                    {
                        const uint32_t first = vector.allocation.use_offsets[interval];
                        extended = vector.allocation.starts[interval] == 5 && vector.allocation.ends[interval] == 13 && vector.allocation.use_offsets[interval + 1] - first == 1 && vector.allocation.use_positions[first] == 12;
                    }
                }
                tier1_liveness_test_expect(test, extended && plan.covered[4] != 0 && plan.patterns[6].rule == TIER1_RULE_LEA_SHIFT, "selected-use handoff extends folded source across call for native preservation");
            }
        }
    }
    tier1_liveness_test_expect(test, valid, "folded source spanning direct call fixture completed");
}

static void tier1_liveness_test_narrow(Tier1LivenessTest* test)
{
    const IrSizes sizes =
    {
        .instruction_count = 7,
        .block_count = 2,
        .parameter_count = 1,
    };
    IrFunction function;
    if (ir_create(&test->input, &sizes, &function) == IR_OK)
    {
        function.result_type = IR_I64;
        function.block_offsets[1] = 3;
        function.block_offsets[2] = 7;
        function.parameter_types[0] = IR_PTR;
        tier1_liveness_test_node(&function, 0, IR_PARAM, IR_PTR, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_liveness_test_node(&function, 1, IR_LOAD, IR_I8, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_liveness_test_node(&function, 2, IR_BR, IR_VOID, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_liveness_test_node(&function, 3, IR_SEXT, IR_I16, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_liveness_test_node(&function, 4, IR_STORE, IR_VOID, 0, 3, BUSTER_IR_NONE);
        tier1_liveness_test_node(&function, 5, IR_ZEXT, IR_I64, 3, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_liveness_test_node(&function, 6, IR_RET, IR_VOID, 5, BUSTER_IR_NONE, BUSTER_IR_NONE);
        Tier1SelectPlan plan;
        IrCfg cfg;
        if (tier1_liveness_test_plan(test, &function, &plan, &cfg))
        {
            Tier1Liveness vector;
            if (tier1_liveness_test_build(test, &plan, &cfg, &vector))
            {
                // The I64 zero extension is the I16's register (#2843): the I16 has its store and the extension, and its
                // canonical storage is zero past its 16 bits, so the return reads it, and nothing computes the extension.
                const uint32_t expected_values[] =
                {
                    0,
                    1,
                    3,
                };
                const uint32_t expected_starts[] =
                {
                    0,
                    3,
                    7,
                };
                const uint32_t expected_ends[] =
                {
                    9,
                    7,
                    13,
                };
                const uint32_t expected_offsets[] =
                {
                    0,
                    2,
                    3,
                    5,
                };
                const uint32_t expected_uses[] =
                {
                    2,
                    8,
                    6,
                    8,
                    12,
                };
                const Tier1AllocationInput* allocation = &vector.allocation;
                tier1_liveness_test_expect(test, allocation->count == 3 && allocation->use_count == 5 && vector.cross_block_values == 2, "narrow definitions and cross-block uses retain ordinary GPR intervals");
                if (allocation->count == 3 && allocation->use_count == 5)
                {
                    tier1_liveness_test_expect(test, memcmp(allocation->values, expected_values, sizeof(expected_values)) == 0 && memcmp(allocation->starts, expected_starts, sizeof(expected_starts)) == 0 && memcmp(allocation->ends, expected_ends, sizeof(expected_ends)) == 0, "narrow load and widened value have exact use-before-definition endpoints");
                    tier1_liveness_test_expect(test, memcmp(allocation->use_offsets, expected_offsets, sizeof(expected_offsets)) == 0 && memcmp(allocation->use_positions, expected_uses, sizeof(expected_uses)) == 0, "narrow selected uses are neither dropped nor fabricated");
                }
                tier1_liveness_test_expect(test, plan.covered[5] != 0 && plan.patterns[6].values[0] == 3, "the return reads the I16's register for its zero extension (#2843)");
                tier1_liveness_test_expect(test, tier1_select_width(IR_I8) == 4 && tier1_select_width(IR_I16) == 4 && plan.patterns[1].width == 1 && plan.patterns[4].width == 2, "narrow register storage is separate from source memory width");
            }
        }
    }
    else
    {
        tier1_liveness_test_expect(test, false, "create narrow liveness fixture");
    }
    arena_pop_to(&test->input, 0);
    arena_pop_to(&test->left, 0);
    arena_pop_to(&test->right, 0);
}

static void tier1_liveness_test_unreachable(Tier1LivenessTest* test)
{
    const IrSizes sizes =
    {
        .instruction_count = 1,
        .block_count = 1,
    };
    IrFunction function;
    if (ir_create(&test->input, &sizes, &function) == IR_OK)
    {
        function.block_offsets[1] = 1;
        tier1_liveness_test_node(&function, 0, IR_UNREACHABLE, IR_VOID, BUSTER_IR_NONE, BUSTER_IR_NONE, BUSTER_IR_NONE);
        Tier1SelectPlan plan;
        IrCfg cfg;
        if (tier1_liveness_test_plan(test, &function, &plan, &cfg))
        {
            Tier1Liveness vector;
            if (tier1_liveness_test_build(test, &plan, &cfg, &vector))
            {
                tier1_liveness_test_expect(test, vector.allocation.count == 0 && vector.allocation.use_count == 0 && vector.cross_block_values == 0, "unreachable requires neither a value interval nor a use");
            }
            for (uint32_t mutation = 0; mutation < 3; mutation += 1)
            {
                const Tier1SelectPattern before_pattern = plan.patterns[0];
                plan.patterns[0].width = mutation == 0 ? 4 : 0;
                plan.patterns[0].values[0] = mutation == 1 ? 0 : BUSTER_IR_NONE;
                plan.covered[0] = mutation == 2;
                Tier1Liveness live;
                memset(&live, 0xa5, sizeof(live));
                const Tier1Liveness before = live;
                const uint64_t mark = test->left.length;
                const uint64_t scratch_mark = test->scratch.length;
                const Tier1LivenessError error = tier1_liveness_build(&plan, &test->left, &test->scratch, &live);
                tier1_liveness_test_expect(test, error == TIER1_LIVENESS_INVALID && test->left.length == mark && test->scratch.length == scratch_mark && memcmp(&live, &before, sizeof(live)) == 0, "malformed unreachable plan is refused transactionally");
                plan.patterns[0] = before_pattern;
                plan.covered[0] = 0;
            }
        }
    }
    else
    {
        tier1_liveness_test_expect(test, false, "create unreachable liveness fixture");
    }
    arena_pop_to(&test->input, 0);
    arena_pop_to(&test->left, 0);
    arena_pop_to(&test->right, 0);
}

static int run_tier1_liveness_tests(int argc, char** argv)
{
    Tier1LivenessTest test = { .seed = 143 };
    bool valid = true;
    for (int i = 0; valid && i < argc; i += 1)
    {
        if (strcmp(argv[i], "--seed") == 0 && i + 1 < argc)
        {
            char* end = 0;
            errno = 0;
            const unsigned long value = strtoul(argv[i + 1], &end, 10);
            valid = errno == 0 && end != argv[i + 1] && *end == 0 && value <= UINT32_MAX;
            test.seed = (uint32_t)value;
            i += 1;
        }
        else
        {
            valid = false;
        }
    }
    valid = valid && x86_encoder_initialize() && x86_semantics_initialize() && x86_zen5_initialize();
    if (valid)
    {
        test.input = arena_reserve(64ull << 20);
        test.left = arena_reserve(64ull << 20);
        test.right = arena_reserve(64ull << 20);
        test.scratch = arena_reserve(64ull << 20);
        test.allowed = malloc(X86_FORM_COUNT);
        valid = test.input.capacity && test.left.capacity && test.right.capacity && test.scratch.capacity && test.allowed;
    }
    if (valid)
    {
        const X86Target target = { .architecture = X86_ARCH_BASELINE };
        x86_target_forms(&target, test.allowed);
        tier1_liveness_test_fold(&test);
        tier1_liveness_test_empty(&test);
        tier1_liveness_test_entry_loop(&test);
        tier1_liveness_test_loop_definition(&test);
        uint32_t state = test.seed;
        for (uint32_t trial = 0; trial < 96; trial += 1)
        {
            tier1_liveness_test_cfg(&test, 2 + tier1_liveness_test_random(&state) % 12, &state);
        }
        const uint32_t boundaries[] = { 1, 15, 16, 17, 31, 32, 33, 63, 64, 65, 511, 512, 513 };
        for (uint32_t i = 0; i < sizeof(boundaries) / sizeof(boundaries[0]); i += 1)
        {
            tier1_liveness_test_many_values(&test, boundaries[i]);
        }
        const uint32_t batch_blocks[] = { 2, 5, 9, 12, 40 };
        for (uint32_t i = 0; i < sizeof(batch_blocks) / sizeof(batch_blocks[0]); i += 1)
        {
            tier1_liveness_test_batches(&test, batch_blocks[i], false);
            tier1_liveness_test_batches(&test, batch_blocks[i], true);
        }
        tier1_liveness_test_guards(&test);
        tier1_liveness_test_calls(&test);
        tier1_liveness_test_call_fold(&test);
        tier1_liveness_test_narrow(&test);
        tier1_liveness_test_unreachable(&test);
    }
    else
    {
        fprintf(stderr, "test-tier1-liveness: invalid arguments, initialization or allocation failure\n");
    }
    arena_release(&test.input);
    arena_release(&test.left);
    arena_release(&test.right);
    arena_release(&test.scratch);
    free(test.allowed);
    printf("Tier 1 selected-use liveness: %" PRIu64 " checks, %" PRIu64 " failures, seed=%u; generated IR only\n", test.checks, test.failures, test.seed);
    return valid && test.failures == 0 ? 0 : 1;
}
