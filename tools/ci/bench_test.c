// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Private fixture checks of bench.c's public trust and identity contract.

#define BUSTER_BENCH_TEST_SHA_A "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
#define BUSTER_BENCH_TEST_SHA_B "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb"
#define BUSTER_BENCH_TEST_HASH "1111111111111111111111111111111111111111111111111111111111111111"
#define BUSTER_BENCH_TEST_OTHER_HASH "2222222222222222222222222222222222222222222222222222222222222222"

static const char bench_test_facts_text[] =
    "repository_id\t1421805693\n"
    "pr\t1432\n"
    "comment_id\t100\n"
    "requester_id\t1\n"
    "requester_permission\tadmin\n"
    "author_id\t1\n"
    "state\topen\n"
    "draft\tfalse\n"
    "head_repository_id\t1421805693\n"
    "base_repository_id\t1421805693\n"
    "base_ref\tmain\n"
    "head\t" BUSTER_BENCH_TEST_SHA_A "\n"
    "head_tree\t" BUSTER_BENCH_TEST_SHA_A "\n"
    "base\t" BUSTER_BENCH_TEST_SHA_B "\n"
    "base_tree\t" BUSTER_BENCH_TEST_SHA_B "\n"
    "controller\t" BUSTER_BENCH_TEST_SHA_B "\n"
    "recipe\t" BUSTER_BENCH_TEST_HASH "\n"
    "corpus\t" BUSTER_BENCH_TEST_HASH "\n"
    "selection\t" BUSTER_BENCH_TEST_HASH "\n"
    "mode\tselected\n"
    "selector\t-\n"
    "requested_at\t1000000\n"
    "key\t" BUSTER_BENCH_TEST_HASH "\n";

static const char bench_test_review_text[] = "1\t2\tAPPROVED\t" BUSTER_BENCH_TEST_SHA_A "\twrite\t999999\tfalse\n";

typedef struct BenchTest BenchTest;
struct BenchTest
{
    unsigned checks;
    unsigned failures;
};

static void bench_expect(BenchTest* test, bool condition, const char* message)
{
    test->checks += 1;
    if (!condition)
    {
        test->failures += 1;
        fprintf(stderr, "FAIL bench: %s\n", message);
    }
}

static Text bench_test_serialize(const BenchFacts* facts)
{
    char* bytes = arena_push(BUSTER_BENCH_FACT_BYTES);
    size_t used = 0;
    for (size_t i = 0; i < BENCH_FIELD_COUNT; i += 1)
    {
        int written = snprintf(bytes + used, BUSTER_BENCH_FACT_BYTES - used, "%s\t%.*s\n", bench_fields[i], (int)facts->values[i].length, facts->values[i].data);
        if (written < 0 || (size_t)written >= BUSTER_BENCH_FACT_BYTES - used)
        {
            changes_fatal("test fixture too large", NULL);
        }
        used += (size_t)written;
    }
    Text result = { .data = bytes, .length = used };
    return result;
}

static void bench_test_commands(BenchTest* test)
{
    const char* const commands[] = { "/bench", "/bench\n", "/bench\r\n", "/bench lexer", "/bench compare", "/bench full" };
    const BenchMode modes[] = { BENCH_SELECTED, BENCH_SELECTED, BENCH_SELECTED, BENCH_NAMED, BENCH_COMPARE, BENCH_FULL };
    for (size_t i = 0; i < sizeof(commands) / sizeof(commands[0]); i += 1)
    {
        BenchCommand command = bench_command(text_c(commands[i]));
        bench_expect(test, command.mode == modes[i] && strcmp(command.decision, "command") == 0, commands[i]);
    }
    const char* const invalid[] = {
        "",
        "Please /bench",
        " /bench",
        "/bench ",
        "/bench\tlexer",
        "/bench  lexer",
        "/bench full compare",
        "/bench lexer;date",
        "/bench $(id)",
        "/bench `id`",
        "/bench lexer\r",
        "/bench full\n\n",
        "/bench full\n/bench",
        "/bench ALL",
        "/bench ../../lexer",
        "/bench lexer,parser",
        "/bench unknown-selector",
        "/bench performance",
        "/bench sqlite_stable",
    };
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i += 1)
    {
        BenchCommand command = bench_command(text_c(invalid[i]));
        bench_expect(test, command.mode == BENCH_MODE_INVALID, invalid[i]);
    }
    for (size_t i = 0; i < BUSTER_CHANGES_BENCHMARK_COUNT; i += 1)
    {
        char body[128];
        snprintf(body, sizeof(body), "/bench %s", changes_benchmarks[i].name);
        BenchCommand command = bench_command(text_c(body));
        bench_expect(test, command.mode == BENCH_NAMED, "all existing plain names are accepted");
    }
    ChangesResult lexer = bench_named_selection(text_c("lexer"));
    size_t selected = 0;
    for (size_t i = 0; i < BUSTER_CHANGES_BENCHMARK_COUNT; i += 1)
    {
        selected += lexer.benchmarks[i];
    }
    bench_expect(test, selected == 1 && lexer.benchmarks[changes_benchmark_index(text_c("lexer"))] && !lexer.all, "lexer runs only its plain benchmark");
    ChangesInput empty = { 0 };
    ChangesResult full = bench_selection(BENCH_FULL, text_c("-"), &empty);
    bench_expect(test, full.all && full.code, "full selects all plain benchmarks");
    for (size_t i = 0; i < BUSTER_CHANGES_MODULE_COUNT; i += 1)
    {
        bench_expect(test, full.modules[i], "full selects every conditioned group");
    }
    for (size_t i = 0; i < CHANGES_FIXED_COUNT; i += 1)
    {
        bench_expect(test, full.fixed[i], "full selects every fixed gate");
    }
    ChangesResult grouped = bench_named_selection(text_c("ir_lowering"));
    bench_expect(test, grouped.modules[changes_module_index(text_c("ir_lowering"))] && grouped.benchmarks[changes_benchmark_index(text_c("ir-lowering"))], "group spelling preserves its plain benchmark");
}

static void bench_test_trust(BenchTest* test, const BenchFacts* facts)
{
    struct ReviewCase
    {
        const char* reviews;
        bool admitted;
        const char* explanation;
    };
    const struct ReviewCase cases[] = {
        { bench_test_review_text, true, "exact-head distinct collaborator approval" },
        { "", false, "authorization alone does not establish code trust" },
        { "1\t1\tAPPROVED\t" BUSTER_BENCH_TEST_SHA_A "\tadmin\t999999\tfalse\n", false, "ordinary self approval is not trust" },
        { "1\t1\tCOMMENTED\t" BUSTER_BENCH_TEST_SHA_A "\tadmin\t999999\ttrue\n", true, "explicit exact-head code safety review permits maintainer self-attestation" },
        { "1\t1\tCOMMENTED\t" BUSTER_BENCH_TEST_SHA_A "\tadmin\t999999\tfalse\n", false, "ordinary review comment does not attest" },
        { "1\t2\tAPPROVED\t" BUSTER_BENCH_TEST_SHA_A "\tread\t999999\tfalse\n", false, "reviewer must still have write permission" },
        { "1\t2\tAPPROVED\t" BUSTER_BENCH_TEST_SHA_B "\twrite\t999999\tfalse\n", false, "approval of another commit does not qualify" },
        { "1\t2\tDISMISSED\t" BUSTER_BENCH_TEST_SHA_A "\twrite\t999999\tfalse\n", false, "dismissed approval does not qualify" },
        { "1\t2\tAPPROVED\t" BUSTER_BENCH_TEST_SHA_A "\twrite\t1000001\tfalse\n", false, "later approval requires a new request" },
        { "1\t2\tAPPROVED\t" BUSTER_BENCH_TEST_SHA_A "\twrite\t999997\tfalse\n2\t2\tCOMMENTED\t" BUSTER_BENCH_TEST_SHA_A "\twrite\t999999\tfalse\n", true, "ordinary comment does not erase approval" },
        { "1\t2\tAPPROVED\t" BUSTER_BENCH_TEST_SHA_A "\twrite\t999997\tfalse\n2\t2\tCHANGES_REQUESTED\t" BUSTER_BENCH_TEST_SHA_A "\twrite\t999999\tfalse\n", false, "later changes requested revoke approval" },
        { "1\t2\tCHANGES_REQUESTED\t" BUSTER_BENCH_TEST_SHA_A "\twrite\t999997\tfalse\n2\t2\tAPPROVED\t" BUSTER_BENCH_TEST_SHA_A "\twrite\t999999\tfalse\n", true, "later approval replaces resolved changes requested" },
        { "1\t2\tCHANGES_REQUESTED\t" BUSTER_BENCH_TEST_SHA_A "\twrite\t999999\tfalse\n2\t2\tAPPROVED\t" BUSTER_BENCH_TEST_SHA_A "\twrite\t999997\tfalse\n", false, "submission time orders reviews created as pending" },
        { "1\t2\tAPPROVED\t" BUSTER_BENCH_TEST_SHA_A "\twrite\t999997\tfalse\n2\t3\tCHANGES_REQUESTED\t" BUSTER_BENCH_TEST_SHA_B "\twrite\t999999\tfalse\n", false, "another trusted review blocks even at an older commit" },
        { "1\t1\tCOMMENTED\t" BUSTER_BENCH_TEST_SHA_A "\tadmin\t999997\ttrue\n2\t2\tCHANGES_REQUESTED\t" BUSTER_BENCH_TEST_SHA_A "\twrite\t999999\tfalse\n", false, "self-attestation cannot override someone else's requested changes" },
        { "1\t2\tAPPROVED\t" BUSTER_BENCH_TEST_SHA_A "\twrite\t999997\tfalse\n2\t3\tCHANGES_REQUESTED\t" BUSTER_BENCH_TEST_SHA_A "\tread\t999999\tfalse\n", true, "read-only review cannot block trusted approval" },
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i += 1)
    {
        BenchReviews reviews;
        bool parsed = bench_reviews_parse(text_c(cases[i].reviews), &reviews);
        bench_expect(test, parsed, "review fixture parses");
        if (parsed)
        {
            BenchDecision decision = bench_snapshot(facts, &reviews, 1000100);
            bench_expect(test, decision.admitted == cases[i].admitted, cases[i].explanation);
        }
    }
    const char* const malformed[] = {
        "1\t2\tAPPROVED\t" BUSTER_BENCH_TEST_SHA_A "\twrite\t999999\ttrue\n",
        "1\t2\tAPPROVED\tshort\twrite\t999999\tfalse\n",
        "1\t2\tAPPROVED\t" BUSTER_BENCH_TEST_SHA_A "\twrite\t-1\tfalse\n",
        "1\t2\tAPPROVED\t" BUSTER_BENCH_TEST_SHA_A "\twrite\t999999\tfalse\n1\t3\tAPPROVED\t" BUSTER_BENCH_TEST_SHA_A "\twrite\t999999\tfalse\n",
        "1\t2\tAPPROVED\t" BUSTER_BENCH_TEST_SHA_A "\twrite\t999999\tfalse\n2\t2\tCOMMENTED\t" BUSTER_BENCH_TEST_SHA_A "\tread\t999999\tfalse\n",
        "1\t2\tAPPROVED\t" BUSTER_BENCH_TEST_SHA_A "\twrite\t999999\tfalse\n\n",
    };
    for (size_t i = 0; i < sizeof(malformed) / sizeof(malformed[0]); i += 1)
    {
        BenchReviews reviews;
        bench_expect(test, !bench_reviews_parse(text_c(malformed[i]), &reviews), "malformed or inconsistent review facts fail closed");
    }
}

static void bench_test_identity(BenchTest* test, const BenchFacts* facts, const BenchReviews* reviews)
{
    BenchFacts parsed;
    Text duplicate = text_concat(text_c(bench_test_facts_text), text_c("pr\t2\n"));
    bench_expect(test, !bench_facts_parse(duplicate, &parsed), "duplicate field is not last-one-wins");
    Text unknown = text_concat(text_c(bench_test_facts_text), text_c("unknown\t1\n"));
    bench_expect(test, !bench_facts_parse(unknown, &parsed), "unknown field fails");
    Text missing = text_c(bench_test_facts_text);
    missing.length -= 69;
    bench_expect(test, !bench_facts_parse(missing, &parsed), "missing identity field fails");
    const BenchField hashes[] = { BENCH_HEAD, BENCH_HEAD_TREE, BENCH_BASE, BENCH_BASE_TREE, BENCH_CONTROLLER, BENCH_RECIPE, BENCH_CORPUS, BENCH_SELECTION, BENCH_KEY };
    for (size_t i = 0; i < sizeof(hashes) / sizeof(hashes[0]); i += 1)
    {
        BenchFacts changed = *facts;
        changed.values[hashes[i]].length -= 1;
        bench_expect(test, !bench_facts_parse(bench_test_serialize(&changed), &parsed), "truncated commit/tree/content identity fails");
        changed = *facts;
        const char* replacement = hashes[i] <= BENCH_CONTROLLER ? BUSTER_BENCH_TEST_SHA_A : BUSTER_BENCH_TEST_OTHER_HASH;
        if (text_equal_c(changed.values[hashes[i]], replacement))
        {
            replacement = BUSTER_BENCH_TEST_SHA_B;
        }
        changed.values[hashes[i]] = text_c(replacement);
        BenchDecision decision = bench_current(facts, &changed, reviews, 1000100);
        bench_expect(test, !decision.admitted, "current facts cannot silently change any pinned identity");
    }
    struct Denial
    {
        BenchField field;
        const char* value;
    };
    const struct Denial denials[] = {
        { BENCH_REPOSITORY, "1071732997" },
        { BENCH_PERMISSION, "read" },
        { BENCH_PERMISSION, "none" },
        { BENCH_STATE, "closed" },
        { BENCH_DRAFT, "true" },
        { BENCH_HEAD_REPOSITORY, "7" },
        { BENCH_HEAD_REPOSITORY, "0" },
        { BENCH_BASE_REPOSITORY, "7" },
        { BENCH_BASE_REF, "release" },
    };
    for (size_t i = 0; i < sizeof(denials) / sizeof(denials[0]); i += 1)
    {
        BenchFacts changed = *facts;
        changed.values[denials[i].field] = text_c(denials[i].value);
        bool valid = bench_facts_parse(bench_test_serialize(&changed), &parsed);
        bench_expect(test, valid, "valid API denial facts parse");
        if (valid)
        {
            BenchDecision decision = bench_snapshot(&parsed, reviews, 1000100);
            bench_expect(test, !decision.admitted, "closed/draft/fork/retargeted/unauthorized are not admitted");
        }
    }
    bench_expect(test, !bench_snapshot(facts, reviews, 999999).admitted, "future timestamps do not admit");
    bench_expect(test, bench_snapshot(facts, reviews, 1007200).admitted, "request allowed at two-hour limit");
    bench_expect(test, !bench_snapshot(facts, reviews, 1007201).admitted, "request expires after two hours");
    bench_expect(test, bench_current(facts, facts, reviews, 1000100).admitted, "unchanged reviewed request remains admissible");
}

static void bench_test_cost(BenchTest* test, const BenchFacts* facts, const BenchReviews* reviews)
{
    BenchHistory history;
    bench_expect(test, bench_history_parse(text_c(""), &history), "empty history parses");
    bench_expect(test, bench_admit(facts, reviews, &history, 1000100).admitted, "first authorized request admitted");
    const char* const states[] = { "pending", "running", "completed", "cancelled", "failed" };
    for (size_t i = 0; i < sizeof(states) / sizeof(states[0]); i += 1)
    {
        char row[512];
        snprintf(row, sizeof(row), "%s\t1432\t100\tselected\t999999\t%s\t%s\t%s\t%s\n", BUSTER_BENCH_TEST_HASH, states[i], BUSTER_BENCH_TEST_SHA_A, BUSTER_BENCH_TEST_SHA_B, BUSTER_BENCH_TEST_HASH);
        bool valid = bench_history_parse(text_c(row), &history);
        bench_expect(test, valid, "history fixture parses");
        if (valid)
        {
            BenchDecision decision = bench_admit(facts, reviews, &history, 1000100);
            bench_expect(test, !decision.admitted && strcmp(decision.reason, "comment-already-used") == 0, "one comment never authorizes a rerun");
            history.items[0].comment = 99;
            decision = bench_admit(facts, reviews, &history, 1000100);
            bench_expect(test, decision.admitted == (i >= 2), "identical requests deduplicate only while active");
            history.items[0].key = text_c(BUSTER_BENCH_TEST_OTHER_HASH);
            decision = bench_admit(facts, reviews, &history, 1000100);
            bench_expect(test, decision.admitted && decision.supersede == (i < 2), "new selection supersedes obsolete pending/running work");
            BenchFacts full = *facts;
            full.mode = BENCH_FULL;
            full.values[BENCH_MODE] = text_c("full");
            history.items[0].mode = BENCH_FULL;
            decision = bench_admit(&full, reviews, &history, 1000100);
            bench_expect(test, !decision.admitted && strcmp(decision.reason, "full-cooldown") == 0, "full cooldown applies across every outcome");
            history.items[0].requested = 1000100 - BUSTER_BENCH_FULL_SECONDS;
            bench_expect(test, bench_admit(&full, reviews, &history, 1000100).admitted, "full can run again at six-hour limit");
            history.items[0].requested = 999999;
            history.items[0].pr = 1433;
            bench_expect(test, bench_admit(&full, reviews, &history, 1000100).admitted, "different PR does not consume this PR's cooldown");
            history.items[0].pr = 1432;
            history.items[0].requested = 1000001;
            decision = bench_admit(facts, reviews, &history, 1000100);
            bench_expect(test, !decision.admitted && strcmp(decision.reason, "superseded-request") == 0, "delayed old request cannot replace newer work in any state");
            history.items[0].requested = 1000000;
            history.items[0].comment = 101;
            decision = bench_admit(facts, reviews, &history, 1000100);
            bench_expect(test, !decision.admitted && strcmp(decision.reason, "superseded-request") == 0, "comment ID orders commands in the same timestamp second");
            history.items[0].comment = 99;
            history.items[0].key = facts->values[BENCH_KEY];
            history.items[0].mode = BENCH_SELECTED;
            history.items[0].requested = 1000100 - BUSTER_BENCH_REQUEST_SECONDS;
            decision = bench_admit(facts, reviews, &history, 1000100);
            bench_expect(test, decision.admitted == (i >= 2), "active identity still deduplicates at its authorization age boundary");
            history.items[0].requested -= 1;
            decision = bench_admit(facts, reviews, &history, 1000100);
            bench_expect(test, decision.admitted && decision.supersede == (i < 2), "fresh comment recovers expired identity after an orphaned receipt");
            history.items[0].comment = 100;
            bench_expect(test, !bench_admit(facts, reviews, &history, 1000100).admitted, "expired receipt never authorizes reuse of its consumed comment");
            history.items[0].comment = 99;
            history.items[0].mode = BENCH_FULL;
            decision = bench_admit(&full, reviews, &history, 1000100);
            bench_expect(test, !decision.admitted && strcmp(decision.reason, "full-cooldown") == 0, "expired identity does not bypass six-hour full cooldown");
        }
    }
    const char* bad = BUSTER_BENCH_TEST_HASH "\t1432\t99\tselected\t999999\tunknown\t" BUSTER_BENCH_TEST_SHA_A "\t" BUSTER_BENCH_TEST_SHA_B "\t" BUSTER_BENCH_TEST_HASH "\n";
    bench_expect(test, !bench_history_parse(text_c(bad), &history), "unknown history state fails closed");
}

static int bench_self_test(const char* root)
{
    BenchTest test = { 0 };
    bench_test_commands(&test);
    BenchFacts facts;
    BenchReviews reviews;
    bool parsed = bench_facts_parse(text_c(bench_test_facts_text), &facts) && bench_reviews_parse(text_c(bench_test_review_text), &reviews);
    bench_expect(&test, parsed, "frozen positive request and review parse");
    if (parsed)
    {
        bench_test_trust(&test, &facts);
        bench_test_identity(&test, &facts, &reviews);
        bench_test_cost(&test, &facts, &reviews);
    }
    ChangesInput input = { .root = root };
    const char* workflow = path_join(root, text_c(BUSTER_CHANGES_WORKFLOW));
    bool read = bench_read(workflow, BUSTER_BENCH_INPUT_BYTES, &input.head_workflow);
    bench_expect(&test, read, "read the real selector workflow");
    if (read)
    {
        input.base_workflow = input.head_workflow;
        list_append(&input.files, text_c("src/buster/compiler/c_lexer.c"));
        ChangesResult result = bench_selection(BENCH_SELECTED, text_c("-"), &input);
        bench_expect(&test, result.code && result.benchmarks[changes_benchmark_index(text_c("lexer"))] && !result.all, "default request selectively measures changed lexer code");
        ChangesResult comparison = bench_selection(BENCH_COMPARE, text_c("-"), &input);
        bench_expect(&test, strcmp(changes_measure(&result), changes_measure(&comparison)) == 0, "compare keeps the selected workload");
        input.files = (TextList){ 0 };
        list_append(&input.files, text_c("docs/ci.md"));
        result = bench_selection(BENCH_SELECTED, text_c("-"), &input);
        bench_expect(&test, !result.code && strcmp(changes_measure(&result), ",") == 0, "documentation-only selection stays explicitly empty");
    }
    printf("bench: %u checks, %u failures\n", test.checks, test.failures);
    return test.failures != 0;
}
