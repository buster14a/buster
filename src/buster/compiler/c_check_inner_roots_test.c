// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// #2995: statement expressions' inner-root ownership, stable order, stopping boundaries and bounded work. The
// hand-built graphs have frozen semantic expectations, not a second implementation of the traversal. Include in
// c_check_implicit_driver_test.c after its diagnostic helpers; the common-warning driver runs these checks.

typedef struct CheckTestInnerRoots CheckTestInnerRoots;
struct CheckTestInnerRoots
{
    Parser parser;
    CheckInput input;
    CheckStream stream;
    uint32_t* parents;
    uint8_t* evaluated;
    uint8_t* reach;
    uint8_t* emitted;
    uint64_t* items;
    uint64_t* temporary;
};

static bool check_test_inner_roots_prepare(CheckTestInnerRoots* fixture, Arena* storage, uint32_t nodes, uint32_t tokens, uint32_t regions)
{
    memset(fixture, 0, sizeof(*fixture));
    fixture->parser.tokens.count = tokens;
    fixture->parser.tree.roles = BUSTER_ARENA_PUSH_ARRAY(storage, uint8_t, tokens);
    fixture->parser.tree.depths = BUSTER_ARENA_PUSH_ARRAY(storage, uint32_t, tokens);
    fixture->parser.tree.parents = BUSTER_ARENA_PUSH_ARRAY(storage, uint32_t, tokens);
    fixture->input.token_count = tokens;
    fixture->input.token_nodes = BUSTER_ARENA_PUSH_ARRAY(storage, uint32_t, tokens);
    fixture->input.region_count = regions;
    fixture->input.regions = BUSTER_ARENA_PUSH_ARRAY(storage, CheckInputRegion, regions);
    fixture->input.graph.count = nodes;
    fixture->input.graph.ops = BUSTER_ARENA_PUSH_ARRAY(storage, CheckOp, nodes);
    fixture->input.graph.tokens = BUSTER_ARENA_PUSH_ARRAY(storage, uint32_t, nodes);
    fixture->input.graph.operand0 = BUSTER_ARENA_PUSH_ARRAY(storage, uint32_t, nodes);
    fixture->stream.diagnostics = BUSTER_ARENA_PUSH_ARRAY(storage, CheckDiagnostic, nodes);
    fixture->parents = BUSTER_ARENA_PUSH_ARRAY(storage, uint32_t, nodes);
    fixture->evaluated = BUSTER_ARENA_PUSH_ARRAY(storage, uint8_t, nodes);
    fixture->reach = BUSTER_ARENA_PUSH_ARRAY(storage, uint8_t, nodes);
    fixture->emitted = BUSTER_ARENA_PUSH_ARRAY(storage, uint8_t, nodes);
    fixture->items = BUSTER_ARENA_PUSH_ARRAY(storage, uint64_t, (uint64_t)nodes + 1);
    fixture->temporary = BUSTER_ARENA_PUSH_ARRAY(storage, uint64_t, (uint64_t)nodes + 1);
    const bool ready = fixture->parser.tree.roles != NULL && fixture->parser.tree.depths != NULL && fixture->parser.tree.parents != NULL &&
                       fixture->input.token_nodes != NULL && fixture->input.regions != NULL && fixture->input.graph.ops != NULL &&
                       fixture->input.graph.tokens != NULL && fixture->input.graph.operand0 != NULL && fixture->stream.diagnostics != NULL &&
                       fixture->parents != NULL && fixture->evaluated != NULL && fixture->reach != NULL && fixture->emitted != NULL &&
                       fixture->items != NULL && fixture->temporary != NULL;
    if (ready)
    {
        memset(fixture->parser.tree.roles, 0, tokens);
        memset(fixture->parser.tree.depths, 0, (uint64_t)tokens * sizeof(uint32_t));
        memset(fixture->parser.tree.parents, 0xff, (uint64_t)tokens * sizeof(uint32_t));
        memset(fixture->input.token_nodes, 0xff, (uint64_t)tokens * sizeof(uint32_t));
        memset(fixture->input.regions, 0, (uint64_t)regions * sizeof(CheckInputRegion));
        memset(fixture->input.graph.ops, 0, (uint64_t)nodes * sizeof(CheckOp));
        memset(fixture->input.graph.tokens, 0, (uint64_t)nodes * sizeof(uint32_t));
        memset(fixture->input.graph.operand0, 0xff, (uint64_t)nodes * sizeof(uint32_t));
        memset(fixture->stream.diagnostics, 0, (uint64_t)nodes * sizeof(CheckDiagnostic));
        memset(fixture->parents, 0xff, (uint64_t)nodes * sizeof(uint32_t));
        memset(fixture->evaluated, 1, nodes);
        memset(fixture->reach, 0, nodes);
        memset(fixture->emitted, 0, nodes);
        fixture->items[nodes] = UINT64_C(0x739ca458bd1062ef);
        fixture->temporary[nodes] = UINT64_C(0xd61e04a9378bc25f);
    }
    return ready;
}

static uint32_t check_test_inner_roots_run(CheckTest* test, CheckTestInnerRoots* fixture, uint64_t** sorted, CheckCommonInnerWork* work)
{
    const uint32_t nodes = fixture->input.graph.count;
    const uint32_t count = check_common_inner_roots(&fixture->parser, &fixture->input, &fixture->stream, fixture->parents,
                                                   fixture->evaluated, fixture->reach, fixture->emitted, fixture->items,
                                                   fixture->temporary, sorted, work);
    check_test_expect(test, fixture->items[nodes] == UINT64_C(0x739ca458bd1062ef) &&
                           fixture->temporary[nodes] == UINT64_C(0xd61e04a9378bc25f), "inner roots: both scratch tails stay intact");
    return count;
}

// Each layer has two independent statement roots and a value read by the next layer. The innermost two roots stay
// its own, each outer pair belongs to that layer, and equal-owner roots keep descending graph order. The parser
// parent chain and the graph parent chain both grow with depth, exposing either repeated climb independently.
static void check_test_inner_roots_nested(CheckTest* test)
{
    static const uint32_t depths[] = { 1, 2, 63, 64, 65, 255, 256, 257, 1024, 4096 };
    for (uint32_t d = 0; d < BUSTER_ARRAY_LENGTH(depths); d += 1)
    {
        const uint32_t layers = depths[d];
        const uint32_t nodes = layers * 3 + 1;
        Arena storage = arena_reserve(UINT64_C(1) << 22);
        CheckTestInnerRoots fixture;
        const bool ready = check_test_inner_roots_prepare(&fixture, &storage, nodes, layers * 4 + 1, layers);
        check_test_expect(test, ready, "inner roots: nested graph storage");
        if (ready)
        {
            for (uint32_t layer = 0; layer < layers; layer += 1)
            {
                const uint32_t first = layer * 3;
                const uint32_t brace = layer * 4 + 3;
                const uint32_t close = brace + 1;
                const uint32_t depth = (layers - layer) * 2 - 1;
                fixture.parser.tree.roles[brace] = PARSE_ROLE_CLOSE_BLOCK;
                fixture.parser.tree.parents[brace - 2] = brace;
                fixture.parser.tree.parents[brace - 1] = brace;
                fixture.parser.tree.parents[brace] = close;
                fixture.parser.tree.parents[close] = layer + 1 < layers ? brace + 4 : BUSTER_CHECK_NONE;
                fixture.parser.tree.depths[brace - 2] = depth + 1;
                fixture.parser.tree.depths[brace - 1] = depth + 1;
                fixture.parser.tree.depths[brace] = depth;
                fixture.parser.tree.depths[close] = depth - 1;
                fixture.input.regions[layers - layer - 1].closing = close;
                fixture.input.token_nodes[close] = first + 2;
                fixture.input.graph.tokens[first] = brace - 2;
                fixture.input.graph.tokens[first + 1] = brace - 1;
                fixture.input.graph.tokens[first + 2] = close;
                fixture.input.graph.ops[first + 2] = CHECK_OP_STATEMENT_VALUE;
                fixture.parents[first + 2] = layer + 1 < layers ? first + 5 : nodes - 1;
            }
            uint64_t* sorted = NULL;
            CheckCommonInnerWork work = { 0 };
            const uint32_t count = check_test_inner_roots_run(test, &fixture, &sorted, &work);
            bool same = count == layers * 2;
            bool marks = (fixture.reach[nodes - 1] & BUSTER_CHECK_REACH_ARITHMETIC) != 0;
            for (uint32_t layer = 0; same && layer < layers; layer += 1)
            {
                const uint32_t first = layer * 3;
                const uint64_t owner = (uint64_t)(first + 2) << 32;
                same = sorted[layer * 2] == (owner | (first + 1)) && sorted[layer * 2 + 1] == (owner | first);
                marks &= fixture.emitted[first] == BUSTER_CHECK_EMITTED_DISPLACED && fixture.emitted[first + 1] == BUSTER_CHECK_EMITTED_DISPLACED &&
                         fixture.emitted[first + 2] == 0 && fixture.reach[first] == 0 && fixture.reach[first + 1] == 0 &&
                         fixture.reach[first + 2] == BUSTER_CHECK_REACH_ARITHMETIC;
            }
            char description[256];
            snprintf(description, sizeof(description), "inner roots: %u nested regions preserve every owner, stable tie and reach mark", layers);
            check_test_expect(test, same && marks, description);
            snprintf(description, sizeof(description), "inner roots: %u regions bound parent/token/node/compression work (%llu/%llu/%llu/%llu)", layers,
                     (unsigned long long)work.parents, (unsigned long long)work.tokens, (unsigned long long)work.nodes, (unsigned long long)work.compressions);
            check_test_expect(test, work.parents <= (uint64_t)layers * 2 + 1 && work.tokens <= (uint64_t)layers * 10 &&
                                   work.nodes <= (uint64_t)layers * 4 && work.compressions <= (uint64_t)layers * 4 && work.skips == layers - 1, description);
        }
        arena_release(&storage);
    }
}

static void check_test_inner_roots_gates(CheckTest* test)
{
    for (uint32_t gate = 0; gate < 8; gate += 1)
    {
        Arena storage = arena_reserve(UINT64_C(1) << 16);
        CheckTestInnerRoots fixture;
        const bool ready = check_test_inner_roots_prepare(&fixture, &storage, 7, 10, 1);
        check_test_expect(test, ready, "inner roots: gate graph storage");
        if (ready)
        {
            fixture.input.regions[0].closing = 9;
            fixture.input.token_nodes[9] = 5;
            fixture.parser.tree.roles[8] = PARSE_ROLE_CLOSE_BLOCK;
            fixture.parser.tree.depths[8] = 1;
            for (uint32_t token = 1; token < 8; token += 1)
            {
                fixture.parser.tree.parents[token] = 8;
                fixture.parser.tree.depths[token] = 2;
            }
            for (uint32_t node = 0; node < 5; node += 1)
            {
                fixture.input.graph.tokens[node] = node + 1;
            }
            fixture.input.graph.ops[3] = CHECK_OP_CONDITION;
            fixture.input.graph.operand0[3] = 1;
            fixture.parents[1] = 3;
            fixture.emitted[4] = BUSTER_CHECK_EMITTED_DISPLACED | BUSTER_CHECK_EMITTED_TREE;
            fixture.input.graph.ops[5] = CHECK_OP_STATEMENT_VALUE;
            fixture.input.graph.tokens[5] = 9;
            fixture.parents[5] = 6;
            fixture.evaluated[5] = gate != 1;
            fixture.evaluated[6] = gate != 2;
            fixture.stream.diagnostics[6] = gate == 3 ? CHECK_DIAG_INVALID_TYPE : CHECK_DIAG_NONE;
            fixture.parser.tree.depths = gate == 4 ? NULL : fixture.parser.tree.depths;
            fixture.input.token_nodes = gate == 5 ? NULL : fixture.input.token_nodes;
            fixture.parser.tree.roles[8] = gate == 6 ? PARSE_ROLE_OPERAND : PARSE_ROLE_CLOSE_BLOCK;
            fixture.input.graph.ops[5] = gate == 7 ? CHECK_OP_VALUE : CHECK_OP_STATEMENT_VALUE;
            uint64_t* sorted = NULL;
            CheckCommonInnerWork work = { 0 };
            const uint32_t count = check_test_inner_roots_run(test, &fixture, &sorted, &work);
            const uint64_t owner = UINT64_C(5) << 32;
            const bool roots = gate == 0 ? count == 3 && sorted[0] == (owner | 1) && sorted[1] == (owner | 2) && sorted[2] == owner : count == 0;
            const uint8_t reach = gate == 0 ? BUSTER_CHECK_REACH_ARITHMETIC : 0;
            const uint8_t moved = gate == 0 ? BUSTER_CHECK_EMITTED_DISPLACED : 0;
            check_test_expect(test, roots && fixture.reach[5] == reach && fixture.reach[6] == reach &&
                                   fixture.emitted[0] == moved && fixture.emitted[2] == moved && fixture.emitted[3] == moved &&
                                   fixture.emitted[4] == (BUSTER_CHECK_EMITTED_DISPLACED | BUSTER_CHECK_EMITTED_TREE),
                              "inner roots: evaluated and diagnostic gates, displaced condition order and existing marks");
        }
        arena_release(&storage);
    }
    const Parser parser = { 0 };
    const CheckInput input = { 0 };
    const CheckStream stream = { 0 };
    uint64_t untouched = 0;
    uint64_t* sorted = &untouched;
    CheckCommonInnerWork work = { 0 };
    const uint32_t count = check_common_inner_roots(&parser, &input, &stream, NULL, NULL, NULL, NULL, NULL, NULL, &sorted, &work);
    check_test_expect(test, count == 0 && sorted == NULL && work.nodes == 0 && work.parents == 0 && work.tokens == 0,
                      "inner roots: an empty unit reads no optional columns or scratch");
}

// The source-token column is deliberately discontiguous: B's scan consumes the node before A's value, but that node
// lies outside A. A predecessor map which skips consumed nodes before checking their owning region incorrectly
// reaches node 0 and assigns it to A. No token monotonicity or value-token equality is part of this walk's contract.
static void check_test_inner_roots_sibling_boundary(CheckTest* test)
{
    Arena storage = arena_reserve(UINT64_C(1) << 16);
    CheckTestInnerRoots fixture;
    const bool ready = check_test_inner_roots_prepare(&fixture, &storage, 5, 7, 2);
    check_test_expect(test, ready, "inner roots: discontiguous sibling graph storage");
    if (ready)
    {
        fixture.input.regions[0].closing = 3;
        fixture.input.regions[1].closing = 6;
        fixture.input.token_nodes[3] = 2;
        fixture.input.token_nodes[6] = 3;
        fixture.parser.tree.roles[2] = PARSE_ROLE_CLOSE_BLOCK;
        fixture.parser.tree.roles[5] = PARSE_ROLE_CLOSE_BLOCK;
        fixture.parser.tree.depths[1] = 2;
        fixture.parser.tree.depths[2] = 1;
        fixture.parser.tree.depths[4] = 2;
        fixture.parser.tree.depths[5] = 1;
        fixture.parser.tree.parents[1] = 2;
        fixture.parser.tree.parents[2] = 3;
        fixture.parser.tree.parents[4] = 5;
        fixture.parser.tree.parents[5] = 6;
        fixture.input.graph.tokens[0] = 1;
        fixture.input.graph.tokens[1] = 4;
        fixture.input.graph.tokens[2] = 4;
        fixture.input.graph.tokens[3] = 6;
        fixture.input.graph.ops[2] = CHECK_OP_STATEMENT_VALUE;
        fixture.input.graph.ops[3] = CHECK_OP_STATEMENT_VALUE;
        fixture.parents[2] = 4;
        fixture.parents[3] = 4;
        uint64_t* sorted = NULL;
        CheckCommonInnerWork work = { 0 };
        const uint32_t count = check_test_inner_roots_run(test, &fixture, &sorted, &work);
        check_test_expect(test, count == 1 && sorted[0] == ((UINT64_C(3) << 32) | 1) && fixture.emitted[0] == 0 &&
                               fixture.emitted[1] == BUSTER_CHECK_EMITTED_DISPLACED && work.skips == 0,
                          "inner roots: a consumed sibling remains the first outside boundary");
    }
    arena_release(&storage);
}

static void check_test_driver_inner_roots(CheckTest* test, const char* clang, const char* executable)
{
    check_test_inner_roots_nested(test);
    check_test_inner_roots_gates(test);
    check_test_inner_roots_sibling_boundary(test);
    static const char* const policies[] = { "-Wall", "-Werror", "-w" };
    static const uint32_t counts[] = { 20, 19, 0 };
    const char* compiler = executable != NULL ? executable : "/proc/self/exe";
    char path[PATH_MAX];
    const bool present = check_test_fixture_path(path, sizeof(path), "driver/warnings/inner-roots/nested.c") && access(path, R_OK) == 0;
    check_test_expect(test, present, "inner roots: runtime diagnostic fixture available");
    for (uint32_t policy = 0; present && policy < BUSTER_ARRAY_LENGTH(policies); policy += 1)
    {
        char* reference[] = { (char*)clang, "-std=gnu17", "-fsyntax-only", "-fno-caret-diagnostics", "-fno-color-diagnostics", path,
                              (char*)policies[policy], NULL };
        char* arguments[] = { (char*)compiler, "-std=gnu17", "-fsyntax-only", path, (char*)policies[policy], NULL };
        char* expected = NULL;
        char* actual = NULL;
        const int oracle = check_test_driver_spawn(reference, &expected);
        const int status = check_test_driver_spawn(arguments, &actual);
        const uint32_t warnings = check_test_implicit_count(expected, ": warning: ");
        const uint32_t errors = check_test_implicit_count(expected, ": error: ");
        check_test_expect(test, oracle == (policy == 1 ? 1 : 0) && warnings == (policy == 1 ? 0 : counts[policy]) &&
                               errors == (policy == 1 ? counts[policy] : 0), "inner roots: Clang's frozen diagnostic counts and status");
        char wanted[16384];
        char got[16384];
        const bool fit = expected != NULL && actual != NULL && check_test_driver_common_output(expected, wanted, sizeof(wanted)) &&
                         check_test_driver_common_output(actual, got, sizeof(got));
        const bool same = fit && oracle >= 0 && status == oracle && strcmp(wanted, got) == 0;
        check_test_expect(test, same, "inner roots: complete nested/sibling/unevaluated diagnostics and warning policy match Clang");
        if (!same)
        {
            fprintf(stderr, "inner roots %s:\nClang:\n%s\nCheck:\n%s\n", policies[policy], expected != NULL ? expected : "", actual != NULL ? actual : "");
        }
        free(actual);
        free(expected);
    }
}
