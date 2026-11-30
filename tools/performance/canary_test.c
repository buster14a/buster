/* Deterministic #2042 reader probes. These generated time-runs fixtures are
 * synthetic evidence, never calibration of the native measurement host.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 */
typedef enum CanaryTestMutation CanaryTestMutation;
enum CanaryTestMutation
{
    CANARY_TEST_NONE,
    CANARY_TEST_MISSING_CANDIDATE,
    CANARY_TEST_MISSING_RESULT,
    CANARY_TEST_BAD_TREE,
    CANARY_TEST_BAD_SOURCE,
    CANARY_TEST_BAD_HOST,
    CANARY_TEST_BAD_RECEIPT_PLAN,
    CANARY_TEST_NO_RECEIPT,
    CANARY_TEST_BAD_OUTPUT,
    CANARY_TEST_ON_HOST_BUILD,
    CANARY_TEST_DIRTY_HOST,
    CANARY_TEST_BAD_EVIDENCE_KIND,
    CANARY_TEST_CORRUPT_RESOURCE,
    CANARY_TEST_MISSING_ROWS,
    CANARY_TEST_LEGACY,
    CANARY_TEST_NOISY_CONTROL,
    CANARY_TEST_REGRESSION,
    CANARY_TEST_MEASUREMENT_BUDGET,
    CANARY_TEST_LEASE_BUDGET,
    CANARY_TEST_INTERRUPTED,
    CANARY_TEST_CONTAMINATED,
    CANARY_TEST_DUPLICATE_SLOT,
    CANARY_TEST_DUPLICATE_LEASE,
    CANARY_TEST_DUPLICATE_RAW,
    CANARY_TEST_BAD_MANIFEST_DIGEST,
    CANARY_TEST_MISSING_AA,
    CANARY_TEST_MISSED_SLOWDOWN,
    CANARY_TEST_BAD_CAMPAIGN_PLAN,
    CANARY_TEST_AA_NOISE,
    CANARY_TEST_INVALID_AA,
    CANARY_TEST_BAD_ELAPSED_SUM,
    CANARY_TEST_UNKNOWN_MEASUREMENT,
    CANARY_TEST_UNKNOWN_LEASE,
    CANARY_TEST_UNKNOWN_QUEUE,
    CANARY_TEST_UNKNOWN_ELAPSED,
    CANARY_TEST_STRING_TRUE,
    CANARY_TEST_FAMILY_UNCERTAINTY,
    CANARY_TEST_BAD_RECEIPT_LEASE,
    CANARY_TEST_IMPOSSIBLE_ELAPSED,
    CANARY_TEST_RELABELED_RAW,
    CANARY_TEST_MISSING_MANIFEST
};

typedef struct CanaryTestFixture CanaryTestFixture;
struct CanaryTestFixture
{
    char directory[64];
    char pair_path[120];
    char plan_path[120];
    char campaign_path[120];
    PairPlan pair;
    char plan_digest[65];
    size_t sentinels;
};

static const char *const canary_test_categories[] = {
    "compile_latency",
    "compile_throughput",
    "generated_runtime"
};

static bool canary_test_replace(const char *path, const char *from, const char *to);

static bool canary_test_relabel_raw(const char *manifest)
{
    char path[128];
    snprintf(path, sizeof(path), "%s.log", manifest);
    PerfBuffer bytes = {0};
    char original_digest[65] = "";
    char changed_digest[65] = "";
    bool valid = perf_read_file(path, &bytes) && perf_sha256(perf_buffer_bytes(&bytes), original_digest);
    size_t original_size = bytes.size;
    FILE *file = valid ? fopen(path, "a") : NULL;
    valid = file != NULL;
    if (valid)
    {
        valid = fputc('\n', file) != EOF;
        valid = fclose(file) == 0 && valid && perf_buffer_byte(&bytes, '\n') && perf_sha256(perf_buffer_bytes(&bytes), changed_digest);
    }
    char from[128];
    char to[128];
    snprintf(from, sizeof(from), "\"sha256\":\"%s\"", original_digest);
    snprintf(to, sizeof(to), "\"sha256\":\"%s\"", changed_digest);
    valid = valid && canary_test_replace(manifest, from, to);
    snprintf(from, sizeof(from), "\"bytes\":\"%zu\"", original_size);
    snprintf(to, sizeof(to), "\"bytes\":\"%zu\"", bytes.size);
    valid = valid && canary_test_replace(manifest, from, to);
    free(bytes.data);
    return valid;
}

static void canary_test_revision(FILE *out, unsigned revision)
{
    fprintf(out, "{\"source\":\"%040x\",\"tree\":\"%040x\",\"bundle_sha256\":\"%064x\"}", revision, revision + 100, revision + 1000);
}

static bool canary_test_plan(CanaryTestFixture *f)
{
    FILE *file = fopen(f->plan_path, "w");
    bool valid = file != NULL;
    if (valid)
    {
        fputs("{\"version\":1,\"policy\":\"disabled\",\"evidence_kind\":\"synthetic\",\"measurement_budget_ms\":180000,\"lease_budget_ms\":200000,"
              "\"aa_trials\":1,\"slowdown_trials\":1,\"max_false_alarm_ppm\":999999,\"min_detection_ppm\":1,\"base\":", file);
        canary_test_revision(file, 1);
        fputs(",\"candidate\":", file);
        canary_test_revision(file, 2);
        fputs(",\"sentinels\":[", file);
        for (size_t s = 0; s < f->sentinels; ++s)
        {
            fprintf(file, "%s{\"id\":\"s%zu\",\"category\":\"%s\",\"paired_plan\":\"%s\",\"paired_plan_sha256\":\"%s\",\"slowdown_ppm\":50000,\"slowdown\":",
                    s ? "," : "", s, canary_test_categories[s], f->pair_path, f->pair.digest);
            canary_test_revision(file, 3);
            fprintf(file, ",\"identity\":{\"host\":\"%064x\",\"toolchain\":\"%064x\",\"corpus\":\"%064x\",\"harness\":\"%064x\",\"recipe\":\"%064x\"},"
                          "\"base_binaries\":[\"%064x\"],\"candidate_binaries\":[\"%064x\"],\"slowdown_binaries\":[\"%064x\"]}",
                    1, 3, 2, 5, 4, 1, 2, 3);
        }
        fputs("]}", file);
        valid = fclose(file) == 0;
    }
    PerfJson json = {0};
    valid = valid && paired_load_json(f->plan_path, &json, f->plan_digest);
    perf_json_free(&json);
    return valid;
}

static bool canary_test_receipt(const CanaryTestFixture *f, const char *manifest, const char *kind, size_t sentinel, size_t target, size_t attempt, unsigned head, CanaryTestMutation mutation)
{
    PerfBuffer bytes = {0};
    bool valid = perf_read_file(manifest, &bytes) && bytes.size >= 3;
    FILE *file = valid ? fopen(manifest, "w") : NULL;
    valid = valid && file != NULL;
    if (valid)
    {
        valid = fwrite(bytes.data, 1, bytes.size - 2, file) == bytes.size - 2;
        fprintf(file, ",\"canary\":{\"plan_sha256\":\"%s\",\"kind\":\"%s\",\"trial\":1,\"sentinel\":\"s%zu\",\"lease_id\":\"lease-%zu\",\"evidence_kind\":\"%s\","
                      "\"base_tree\":\"%040x\",\"head_tree\":\"%040x\",\"base_bundle_sha256\":\"%064x\",\"head_bundle_sha256\":\"%064x\","
                      "\"output_validated\":%s,\"prepared_off_host\":%s,\"host_clean\":%s,\"slowdown_ppm\":%u",
                mutation == CANARY_TEST_BAD_RECEIPT_PLAN ? "1111111111111111111111111111111111111111111111111111111111111111" : f->plan_digest,
                kind, sentinel, mutation == CANARY_TEST_BAD_RECEIPT_LEASE ? 999 : attempt, mutation == CANARY_TEST_BAD_EVIDENCE_KIND ? "native" : "synthetic", 101,
                mutation == CANARY_TEST_BAD_TREE ? 999 : head + 100, 1001, head + 1000,
                mutation == CANARY_TEST_BAD_OUTPUT ? "false" : mutation == CANARY_TEST_STRING_TRUE ? "\"true\"" : "true", mutation == CANARY_TEST_ON_HOST_BUILD ? "false" : "true",
                mutation == CANARY_TEST_DIRTY_HOST ? "false" : "true", strcmp(kind, "slowdown") == 0 && target == sentinel ? 50000u : 0u);
        if (strcmp(kind, "slowdown") == 0)
        {
            fprintf(file, ",\"target\":\"s%zu\"", target);
        }
        fputs("}}}", file);
        valid = fclose(file) == 0 && valid;
    }
    free(bytes.data);
    return valid;
}

static bool canary_test_campaign(CanaryTestFixture *f, CanaryTestMutation mutation)
{
    FILE *file = fopen(f->campaign_path, "w");
    bool valid = file != NULL;
    if (valid)
    {
        fprintf(file, "{\"version\":1,\"plan_sha256\":\"%s\",\"attempts\":[",
                mutation == CANARY_TEST_BAD_CAMPAIGN_PLAN ? "1111111111111111111111111111111111111111111111111111111111111111" : f->plan_digest);
        const size_t count = f->sentinels + 2 + (mutation == CANARY_TEST_DUPLICATE_SLOT);
        bool comma = false;
        for (size_t a = 0; a < count; ++a)
        {
            const bool candidate = a == f->sentinels + 1;
            const bool aa = a == 0 || a == f->sentinels + 2;
            const char *kind = candidate ? "candidate" : aa ? "aa" : "slowdown";
            const size_t target = aa || candidate ? 0 : a - 1;
            if ((candidate && mutation == CANARY_TEST_MISSING_CANDIDATE) || (aa && mutation == CANARY_TEST_MISSING_AA))
            {
                continue;
            }
            unsigned measurement_ms = candidate && mutation == CANARY_TEST_MEASUREMENT_BUDGET ? 180001 : candidate && mutation == CANARY_TEST_BAD_ELAPSED_SUM ? 29999 : 60000;
            unsigned lease_ms = candidate && mutation == CANARY_TEST_MEASUREMENT_BUDGET ? 180002 : candidate && mutation == CANARY_TEST_LEASE_BUDGET ? 200001 : 70000;
            fprintf(file, "%s{\"kind\":\"%s\",\"trial\":1,\"lease_id\":\"lease-%zu\",\"measurement_ms\":",
                    comma ? "," : "", kind, candidate && mutation == CANARY_TEST_DUPLICATE_LEASE ? 0 : a);
            if (candidate && mutation == CANARY_TEST_UNKNOWN_MEASUREMENT)
            {
                fputs("null", file);
            }
            else
            {
                fprintf(file, "%u", measurement_ms);
            }
            fputs(",\"lease_ms\":", file);
            if (candidate && mutation == CANARY_TEST_UNKNOWN_LEASE)
            {
                fputs("null", file);
            }
            else
            {
                fprintf(file, "%u", lease_ms);
            }
            fprintf(file, ",\"queue_ms\":%s,\"completed\":%s,\"contaminated\":%s", candidate && mutation == CANARY_TEST_UNKNOWN_QUEUE ? "null" : "10",
                    candidate && mutation == CANARY_TEST_INTERRUPTED ? "false" : "true", candidate && mutation == CANARY_TEST_CONTAMINATED ? "true" : "false");
            if (strcmp(kind, "slowdown") == 0)
            {
                fprintf(file, ",\"target\":\"s%zu\"", target);
            }
            fputs(",\"results\":[", file);
            comma = true;
            const size_t result_count = f->sentinels - (candidate && mutation == CANARY_TEST_MISSING_RESULT);
            for (size_t s = 0; s < result_count; ++s)
            {
                char manifest[120];
                snprintf(manifest, sizeof(manifest), "%s/a%zu-s%zu", f->directory, a, s);
                const bool changed = candidate && s == 0;
                PairFixture pair = {
                    .base = 1,
                    .head = candidate ? 2 : !aa && target == s ? 3 : 1,
                    .ratio = !candidate && !aa && target == s ? 1.05 : 1,
                    .control = 1,
                    .status = "complete",
                    .wall = 100 + 10 * a + s
                };
                unsigned expected_head = pair.head;
                if (changed)
                {
                    pair.head = mutation == CANARY_TEST_BAD_SOURCE ? 9 : pair.head;
                    pair.host = mutation == CANARY_TEST_BAD_HOST ? 7 : 0;
                    pair.corrupt = mutation == CANARY_TEST_CORRUPT_RESOURCE;
                    pair.missing = mutation == CANARY_TEST_MISSING_ROWS;
                    pair.legacy = mutation == CANARY_TEST_LEGACY;
                    pair.control = mutation == CANARY_TEST_NOISY_CONTROL ? 1.1 : 1;
                    pair.ratio = mutation == CANARY_TEST_REGRESSION ? 1.1 : pair.ratio;
                    pair.wall = mutation == CANARY_TEST_DUPLICATE_RAW || mutation == CANARY_TEST_RELABELED_RAW ? 100 : pair.wall;
                    pair.noise = mutation == CANARY_TEST_FAMILY_UNCERTAINTY ? 0.006 : 0;
                }
                if (mutation == CANARY_TEST_MISSED_SLOWDOWN && !aa && !candidate && target == s)
                {
                    pair.ratio = 1;
                }
                if (aa && s == 0)
                {
                    pair.control = mutation == CANARY_TEST_AA_NOISE ? 1.1 : pair.control;
                    pair.missing = mutation == CANARY_TEST_INVALID_AA;
                }
                paired_fixture(manifest, &f->pair, pair);
                if (changed && mutation == CANARY_TEST_RELABELED_RAW)
                {
                    valid = canary_test_relabel_raw(manifest) && valid;
                }
                if (!(changed && mutation == CANARY_TEST_NO_RECEIPT))
                {
                    valid = canary_test_receipt(f, manifest, kind, s, target, a, expected_head, changed ? mutation : CANARY_TEST_NONE) && valid;
                }
                PerfJson json = {0};
                char digest[65] = "";
                valid = paired_load_json(manifest, &json, digest) && valid;
                perf_json_free(&json);
                if (changed && mutation == CANARY_TEST_MISSING_MANIFEST)
                {
                    valid = unlink(manifest) == 0 && valid;
                }
                fprintf(file, "%s{\"sentinel\":\"s%zu\",\"manifest\":\"%s\",\"manifest_sha256\":\"%s\",\"elapsed_ms\":%s}", s ? "," : "", s, manifest,
                        changed && mutation == CANARY_TEST_BAD_MANIFEST_DIGEST ? "1111111111111111111111111111111111111111111111111111111111111111" : digest,
                        changed && mutation == CANARY_TEST_UNKNOWN_ELAPSED ? "null" : changed && mutation == CANARY_TEST_IMPOSSIBLE_ELAPSED ? "1" : "10000");
            }
            fputs("]}", file);
        }
        fputs("]}", file);
        valid = fclose(file) == 0 && valid;
    }
    return valid;
}

static bool canary_test_read(CanaryTestFixture *f, PerfJson *json)
{
    char *bytes = NULL;
    size_t size = 0;
    FILE *file = open_memstream(&bytes, &size);
    bool valid = file != NULL && canary_report(file, f->plan_path, f->campaign_path, NULL);
    if (file)
    {
        valid = fclose(file) == 0 && valid;
    }
    if (valid)
    {
        valid = perf_json_parse(json, (PerfBytes){.data = (unsigned char *)bytes, .size = size});
        perf_expect(valid, "canary report is JSON");
    }
    free(bytes);
    return valid;
}

static bool canary_test_result(CanaryTestFixture *f, CanaryTestMutation mutation, PerfJson *json)
{
    bool written = canary_test_campaign(f, mutation);
    perf_expect(written, "write canary fixture registry and observations");
    bool valid = written && canary_test_read(f, json);
    return valid;
}

static bool canary_test_replace(const char *path, const char *from, const char *to)
{
    PerfBuffer bytes = {0};
    bool valid = perf_read_file(path, &bytes);
    size_t position = SIZE_MAX;
    const size_t length = strlen(from);
    for (size_t i = 0; valid && i + length <= bytes.size; ++i)
    {
        if (memcmp(bytes.data + i, from, length) == 0)
        {
            valid = position == SIZE_MAX;
            position = i;
        }
    }
    valid = valid && position != SIZE_MAX;
    FILE *file = valid ? fopen(path, "w") : NULL;
    valid = valid && file != NULL;
    if (valid)
    {
        const size_t after = position + length;
        valid = fwrite(bytes.data, 1, position, file) == position && fputs(to, file) >= 0 &&
                fwrite(bytes.data + after, 1, bytes.size - after, file) == bytes.size - after;
        valid = fclose(file) == 0 && valid;
    }
    free(bytes.data);
    return valid;
}

static bool canary_test_pad(const char *path, size_t size)
{
    FILE *file = fopen(path, "a");
    bool valid = file != NULL && fseek(file, 0, SEEK_END) == 0;
    long position = valid ? ftell(file) : -1;
    valid = valid && position >= 0 && (unsigned long)position <= size;
    char spaces[4096];
    memset(spaces, ' ', sizeof(spaces));
    size_t remaining = valid ? size - (size_t)position : 0;
    while (valid && remaining > 0)
    {
        size_t count = remaining < sizeof(spaces) ? remaining : sizeof(spaces);
        valid = fwrite(spaces, 1, count, file) == count;
        remaining -= count;
    }
    if (file)
    {
        valid = fclose(file) == 0 && valid;
    }
    return valid;
}

static void canary_test_inconclusive(CanaryTestFixture *f, CanaryTestMutation mutation, const char *name)
{
    PerfJson json = {0};
    bool valid = canary_test_result(f, mutation, &json);
    perf_expect(valid && perf_json_is(&json, perf_json_find(&json, 0, "verdict"), "inconclusive"), name);
    perf_expect(valid && perf_json_is(&json, perf_json_find(&json, 0, "decision"), "informational_only") &&
                perf_json_is(&json, perf_json_find(&json, 0, "required_check_enabled"), "false"), "incomplete evidence cannot enable a policy");
    const char *reason = mutation == CANARY_TEST_BAD_TREE ? "identity_or_receipt_mismatch" :
                         mutation == CANARY_TEST_BAD_MANIFEST_DIGEST ? "manifest_digest_mismatch" :
                         mutation == CANARY_TEST_IMPOSSIBLE_ELAPSED ? "impossible_elapsed_cost" :
                         mutation == CANARY_TEST_MISSING_MANIFEST ? "manifest_unavailable_or_invalid" : NULL;
    if (reason)
    {
        uint32_t attempts = perf_json_find(&json, 0, "attempts");
        uint32_t first_result = UINT32_MAX;
        for (uint32_t item = perf_json_first(&json, attempts); item != UINT32_MAX; item = perf_json_after(&json, attempts, item))
        {
            if (perf_json_is(&json, perf_json_find(&json, item, "kind"), "candidate"))
            {
                first_result = perf_json_first(&json, perf_json_find(&json, item, "results"));
            }
        }
        perf_expect(valid && perf_json_is(&json, perf_json_find(&json, first_result, "reason"), reason), "per-result reasons distinguish missing, stale, digest and impossible-cost evidence");
    }
    perf_json_free(&json);
}

static void canary_test_cleanup(CanaryTestFixture *f)
{
    for (size_t a = 0; a < 6; ++a)
    {
        for (size_t s = 0; s < 3; ++s)
        {
            char path[128];
            snprintf(path, sizeof(path), "%s/a%zu-s%zu.log", f->directory, a, s);
            unlink(path);
            snprintf(path, sizeof(path), "%s/a%zu-s%zu", f->directory, a, s);
            unlink(path);
        }
    }
    unlink(f->pair_path);
    unlink(f->plan_path);
    unlink(f->campaign_path);
    rmdir(f->directory);
    perf_json_free(&f->pair.json);
}

static bool canary_self_test(void)
{
    const unsigned start = perf_checks;
    const unsigned failures = perf_failures;
    const double tail = 0.05;
    perf_expect(canary_binomial_bound(0, 3, tail, false) == 0, "zero successes have an exact zero lower bound");
    perf_expect(fabs(canary_binomial_bound(0, 3, tail, true) - (1 - cbrt(tail))) < 1e-12, "zero-of-three upper bound solves (1-p)^3=alpha");
    perf_expect(fabs(canary_binomial_bound(3, 3, tail, false) - cbrt(tail)) < 1e-12, "three-of-three lower bound solves p^3=alpha");
    perf_expect(canary_binomial_bound(3, 3, tail, true) == 1, "all successes have an exact one upper bound");
    perf_expect(canary_binomial_bound(0, 0, tail, false) == 0 && canary_binomial_bound(0, 0, tail, true) == 1,
                "zero trials yield no precision");
    perf_expect(canary_binomial_bound(0, 58, tail, true) > 0.05 && canary_binomial_bound(0, 59, tail, true) < 0.05,
                "fewer than 59 clean trials cannot establish a five-percent false-alarm ceiling");
    perf_expect(canary_binomial_bound(28, 28, tail, false) < 0.90 && canary_binomial_bound(29, 29, tail, false) > 0.90,
                "fewer than 29 detections cannot establish a ninety-percent detection floor");
    perf_expect(fabs(canary_binomial_bound(2, 5, tail, false) + canary_binomial_bound(3, 5, tail, true) - 1) < 1e-12,
                "complementary binomial outcomes have mirrored bounds");
    // Frozen roots from an independent direct evaluation of binomial sums
    // (Python's integer math.comb), including the protocol's largest sample.
    perf_expect(fabs(canary_binomial_bound(2, 5, tail, false) - 0.07644039141232889) < 1e-12 &&
                fabs(canary_binomial_bound(2, 5, tail, true) - 0.8107446225622292) < 1e-12, "interior binomial roots match direct polynomial sums");
    perf_expect(fabs(canary_binomial_bound(128, 256, tail, false) - 0.44684714511338397) < 1e-12 &&
                fabs(canary_binomial_bound(1, 256, tail, true) - 0.018395769886273616) < 1e-12, "bounded binomial tails remain stable at 256 trials");
    perf_expect(canary_binomial_bound(0, 85, 0.0125, true) > 0.05 && canary_binomial_bound(0, 86, 0.0125, true) < 0.05 &&
                canary_binomial_bound(41, 41, 0.0125, false) < 0.90 && canary_binomial_bound(42, 42, 0.0125, false) > 0.90,
                "the whole experiment's simultaneous bounds need more calibration than one unadjusted rate");
    FILE *bounded = tmpfile();
    bool report_limit = bounded && fseek(bounded, BUSTER_CANARY_REPORT_BYTES, SEEK_SET) == 0 && canary_output_bounded(bounded) &&
                        fseek(bounded, BUSTER_CANARY_REPORT_BYTES + 1, SEEK_SET) == 0 && !canary_output_bounded(bounded);
    perf_expect(report_limit, "report output accepts its exact byte ceiling and rejects one byte more");
    if (bounded)
    {
        fclose(bounded);
    }

    CanaryTestFixture f = {
        .directory = "/tmp/buster-canary-XXXXXX",
        .sentinels = 3
    };
    bool valid = mkdtemp(f.directory) != NULL;
    snprintf(f.pair_path, sizeof(f.pair_path), "%s/paired-plan", f.directory);
    snprintf(f.plan_path, sizeof(f.plan_path), "%s/canary-plan", f.directory);
    snprintf(f.campaign_path, sizeof(f.campaign_path), "%s/campaign", f.directory);
    FILE *file = valid ? fopen(f.pair_path, "w") : NULL;
    valid = file != NULL;
    if (valid)
    {
        fputs("{\"version\":1,\"case\":\"canary-fixture\",\"unit\":\"block\",\"layouts\":[\"single\"],\"sessions\":1,\"rounds\":12,\"rounds_per_block\":2,\"copies\":1,\"warmups\":1,"
              "\"metrics\":[{\"name\":\"wall_ms\",\"role\":\"primary\",\"budget_ppm\":10000}]}", file);
        valid = fclose(file) == 0 && paired_plan(f.pair_path, &f.pair) && canary_test_plan(&f);
    }
    perf_expect(valid, "canary test inputs are bounded and readable");
    if (valid)
    {
        PerfJson json = {0};
        bool reported = canary_test_result(&f, CANARY_TEST_NONE, &json);
        perf_expect(reported && perf_json_is(&json, perf_json_find(&json, 0, "decision"), "informational_only") &&
                    perf_json_is(&json, perf_json_find(&json, 0, "required_check_enabled"), "false"), "a complete synthetic campaign never enables gating");
        perf_expect(reported && perf_json_is(&json, perf_json_find(&json, 0, "scope_complete"), "true"), "three distinct domains complete only the declared scope");
        perf_expect(reported && perf_json_is(&json, perf_json_find(&json, 0, "verdict"), "acceptable") &&
                    perf_json_is(&json, perf_json_find(&json, 0, "calibration_complete"), "true") &&
                    perf_json_is(&json, perf_json_find(&json, 0, "statistical_targets_met"), "true"), "a complete synthetic protocol meets its explicitly permissive targets");
        perf_expect(reported && perf_json_is(&json, perf_json_find(&json, 0, "native_acceptance_established"), "false") &&
                    perf_json_is(&json, perf_json_find(&json, 0, "evidence_kind"), "synthetic"), "successful synthetic replay establishes no native acceptance");
        perf_expect(reported && perf_json_is(&json, perf_json_find(&json, 0, "max_false_alarm_ppm"), "999999") &&
                    perf_json_is(&json, perf_json_find(&json, 0, "min_detection_ppm"), "1") &&
                    perf_json_is(&json, perf_json_find(&json, 0, "measurement_budget_ms"), "180000") &&
                    perf_json_is(&json, perf_json_find(&json, 0, "lease_budget_ms"), "200000"), "synthetic success exposes its permissive declared thresholds and time budgets");
        perf_json_free(&json);
        PerfJson regression = {0};
        reported = canary_test_result(&f, CANARY_TEST_REGRESSION, &regression);
        perf_expect(reported && perf_json_is(&regression, perf_json_find(&regression, 0, "verdict"), "confirmed_regression") &&
                    perf_json_is(&regression, perf_json_find(&regression, 0, "required_check_enabled"), "false"), "a complete controlled regression is distinct from inconclusive and cannot enable gating");
        perf_json_free(&regression);

        const struct
        {
            CanaryTestMutation mutation;
            const char *name;
        } uncertain[] = {
            { CANARY_TEST_MISSING_CANDIDATE, "missing candidate coverage stays inconclusive" },
            { CANARY_TEST_MISSING_RESULT, "one absent sentinel cannot be hidden by other passes" },
            { CANARY_TEST_BAD_TREE, "a different integration tree invalidates evidence" },
            { CANARY_TEST_BAD_SOURCE, "a different candidate commit invalidates evidence" },
            { CANARY_TEST_BAD_HOST, "a changed host identity invalidates evidence" },
            { CANARY_TEST_BAD_RECEIPT_PLAN, "a stale canary plan receipt invalidates evidence" },
            { CANARY_TEST_NO_RECEIPT, "old unbound evidence is not current canary coverage" },
            { CANARY_TEST_BAD_OUTPUT, "unvalidated output cannot pass" },
            { CANARY_TEST_ON_HOST_BUILD, "preparation on the measurement host cannot qualify" },
            { CANARY_TEST_DIRTY_HOST, "a failed host-health receipt cannot pass" },
            { CANARY_TEST_BAD_EVIDENCE_KIND, "synthetic and native provenance cannot be relabeled" },
            { CANARY_TEST_CORRUPT_RESOURCE, "changed observation bytes invalidate their digest" },
            { CANARY_TEST_MISSING_ROWS, "interrupted process coverage is incomplete" },
            { CANARY_TEST_LEGACY, "missing v2 warmup receipts cannot pass" },
            { CANARY_TEST_NOISY_CONTROL, "a failed same-base control makes the candidate inconclusive" },
            { CANARY_TEST_MEASUREMENT_BUDGET, "a total measurement-budget overrun cannot pass" },
            { CANARY_TEST_LEASE_BUDGET, "a lease-budget overrun cannot pass" },
            { CANARY_TEST_INTERRUPTED, "an interrupted lease cannot pass" },
            { CANARY_TEST_CONTAMINATED, "a contaminated lease cannot pass" },
            { CANARY_TEST_BAD_MANIFEST_DIGEST, "the registry cannot silently swap a manifest" },
            { CANARY_TEST_MISSING_AA, "missing prespecified calibration cannot be dropped" },
            { CANARY_TEST_MISSED_SLOWDOWN, "undetected declared slowdowns cannot establish sensitivity" },
            { CANARY_TEST_AA_NOISE, "inconclusive A/A calibration is not a clean false-alarm trial" },
            { CANARY_TEST_INVALID_AA, "invalid A/A calibration is neither a pass nor an observed valid trial" },
            { CANARY_TEST_BAD_ELAPSED_SUM, "individual durations cannot exceed their whole-suite measurement span" },
            { CANARY_TEST_UNKNOWN_MEASUREMENT, "unknown measurement cost cannot establish a bounded experiment" },
            { CANARY_TEST_UNKNOWN_LEASE, "unknown lock hold cannot establish a bounded experiment" },
            { CANARY_TEST_UNKNOWN_QUEUE, "unknown queue delay cannot establish complete experiment costs" },
            { CANARY_TEST_UNKNOWN_ELAPSED, "unknown sentinel cost cannot establish complete measurement duration" },
            { CANARY_TEST_STRING_TRUE, "a string spelling true is not a validated-output receipt" },
            { CANARY_TEST_FAMILY_UNCERTAINTY, "whole-suite uncertainty cannot use a single-sentinel confidence budget" },
            { CANARY_TEST_BAD_RECEIPT_LEASE, "a capture from another lease cannot be transplanted into this trial" },
            { CANARY_TEST_IMPOSSIBLE_ELAPSED, "reported capture cost cannot be shorter than its measured process wall times" },
            { CANARY_TEST_MISSING_MANIFEST, "a missing manifest stays incomplete with a specific reason" }
        };
        for (size_t i = 0; i < sizeof(uncertain) / sizeof(*uncertain); ++i)
        {
            canary_test_inconclusive(&f, uncertain[i].mutation, uncertain[i].name);
        }
        PerfJson missing = {0};
        reported = canary_test_result(&f, CANARY_TEST_MISSING_AA, &missing);
        uint32_t calibration = perf_json_find(&missing, 0, "calibration");
        uint32_t aa = perf_json_find(&missing, calibration, "aa");
        perf_expect(reported && perf_json_is(&missing, perf_json_find(&missing, aa, "planned"), "1") &&
                    perf_json_is(&missing, perf_json_find(&missing, aa, "observed"), "0") &&
                    perf_json_is(&missing, perf_json_find(&missing, aa, "missing"), "1") &&
                    perf_json_is(&missing, perf_json_find(&missing, aa, "rate"), "null") &&
                    perf_json_is(&missing, perf_json_find(&missing, aa, "bound"), "null") &&
                    perf_json_is(&missing, perf_json_find(&missing, 0, "calibration_complete"), "false"), "missing fixed slots remain explicit without invented zero-percent false alarms");
        perf_expect(reported && perf_json_is(&missing, perf_json_find(&missing, 0, "candidate_verdict"), "acceptable"), "missing calibration preserves the separate candidate finding");
        perf_json_free(&missing);
        PerfJson invalid_aa = {0};
        reported = canary_test_result(&f, CANARY_TEST_INVALID_AA, &invalid_aa);
        calibration = perf_json_find(&invalid_aa, 0, "calibration");
        aa = perf_json_find(&invalid_aa, calibration, "aa");
        perf_expect(reported && perf_json_is(&invalid_aa, perf_json_find(&invalid_aa, aa, "observed"), "1") &&
                    perf_json_is(&invalid_aa, perf_json_find(&invalid_aa, aa, "valid"), "0") &&
                    perf_json_is(&invalid_aa, perf_json_find(&invalid_aa, aa, "invalid"), "1") &&
                    perf_json_is(&invalid_aa, perf_json_find(&invalid_aa, aa, "missing"), "0"), "invalid observations remain distinct from absent calibration slots");
        perf_json_free(&invalid_aa);
        PerfJson unknown_queue = {0};
        reported = canary_test_result(&f, CANARY_TEST_UNKNOWN_QUEUE, &unknown_queue);
        perf_expect(reported && perf_json_is(&unknown_queue, perf_json_find(&unknown_queue, 0, "costs_complete"), "false") &&
                    perf_json_is(&unknown_queue, perf_json_find(&unknown_queue, 0, "candidate_verdict"), "acceptable"), "unknown queue cost blocks the experiment without discarding its statistical comparison");
        perf_json_free(&unknown_queue);
        const CanaryTestMutation invalid[] = {
            CANARY_TEST_DUPLICATE_SLOT,
            CANARY_TEST_DUPLICATE_LEASE,
            CANARY_TEST_DUPLICATE_RAW,
            CANARY_TEST_RELABELED_RAW,
            CANARY_TEST_BAD_CAMPAIGN_PLAN
        };
        for (size_t i = 0; i < sizeof(invalid) / sizeof(*invalid); ++i)
        {
            PerfJson bad = {0};
            perf_expect(!canary_test_result(&f, invalid[i], &bad), "duplicate or mismatched experiment registries are rejected");
            perf_json_free(&bad);
        }
        const struct
        {
            const char *from;
            const char *to;
        } malformed_plans[] = {
            { "\"policy\":\"disabled\"", "\"policy\":\"enabled\"" },
            { "\"evidence_kind\":\"synthetic\"", "\"evidence_kind\":\"unknown\"" },
            { "\"measurement_budget_ms\":180000", "\"measurement_budget_ms\":89999" },
            { "\"lease_budget_ms\":200000", "\"lease_budget_ms\":179999" },
            { "\"aa_trials\":1", "\"aa_trials\":0" },
            { "\"slowdown_trials\":1", "\"slowdown_trials\":257" },
            { "\"max_false_alarm_ppm\":999999", "\"max_false_alarm_ppm\":1000000" },
            { "\"id\":\"s1\"", "\"id\":\"s0\"" }
        };
        for (size_t i = 0; i < sizeof(malformed_plans) / sizeof(*malformed_plans); ++i)
        {
            PerfJson bad = {0};
            bool prepared = canary_test_plan(&f) && canary_test_replace(f.plan_path, malformed_plans[i].from, malformed_plans[i].to);
            // Rebind the campaign and receipts to the malformed plan, so a
            // stale envelope digest cannot accidentally make this test pass.
            PerfJson changed = {0};
            prepared = prepared && paired_load_json(f.plan_path, &changed, f.plan_digest) && canary_test_campaign(&f, CANARY_TEST_NONE);
            perf_json_free(&changed);
            perf_expect(prepared && !canary_test_read(&f, &bad), "malformed or enabled experiment plans are refused before reporting");
            perf_json_free(&bad);
        }
        for (size_t paired = 0; paired < 2; ++paired)
        {
            for (size_t extra = 0; extra < 2; ++extra)
            {
                PerfJson padded = {0};
                PerfJson report = {0};
                const char *path = paired ? f.pair_path : f.plan_path;
                bool prepared = paired || canary_test_plan(&f);
                prepared = prepared && canary_test_pad(path, BUSTER_CANARY_PLAN_BYTES + extra) &&
                           paired_load_json(path, &padded, paired ? f.pair.digest : f.plan_digest);
                prepared = prepared && (!paired || canary_test_plan(&f)) && canary_test_campaign(&f, CANARY_TEST_NONE);
                bool accepted = prepared && canary_test_read(&f, &report);
                perf_expect(prepared && accepted == (extra == 0), "otherwise-valid experiment and paired plans obey the exact byte ceiling after digest rebinding");
                perf_json_free(&padded);
                perf_json_free(&report);
            }
        }
        FILE *restore = fopen(f.pair_path, "w");
        bool restored = restore != NULL;
        if (restored)
        {
            restored = fwrite(f.pair.json.source.data, 1, f.pair.json.source.size, restore) == f.pair.json.source.size;
            restored = fclose(restore) == 0 && restored && perf_sha256(perf_buffer_bytes(&f.pair.json.source), f.pair.digest);
        }
        perf_expect(restored, "restore the unpadded paired fixture plan");
        f.sentinels = 1;
        valid = canary_test_plan(&f);
        perf_expect(valid, "write a partial-scope plan");
        PerfJson partial = {0};
        reported = canary_test_result(&f, CANARY_TEST_NONE, &partial);
        perf_expect(reported && perf_json_is(&partial, perf_json_find(&partial, 0, "scope_complete"), "false") &&
                    perf_json_is(&partial, perf_json_find(&partial, 0, "verdict"), "inconclusive"), "one checker sentinel cannot certify all three domains");
        perf_json_free(&partial);
    }
    canary_test_cleanup(&f);
    fprintf(stderr, "canary checks: %u, failures: %u\n", perf_checks - start, perf_failures - failures);
    return valid && perf_failures == failures;
}
