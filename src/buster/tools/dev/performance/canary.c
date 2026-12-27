/* Disabled integration-canary evaluation (#2042), included by paired.c.
 * Read a frozen experiment and raw BMF comparisons; never capture, schedule,
 * promote a baseline, or enable a check. Counts are whole-suite trials, not
 * layouts or inner repetitions. Producer attestations remain review inputs.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 */
#define BUSTER_CANARY_SENTINELS 3
#define BUSTER_CANARY_TRIALS 256
#define BUSTER_CANARY_GROUPS (BUSTER_CANARY_SENTINELS + 2)
#define BUSTER_CANARY_ATTEMPTS (1 + BUSTER_CANARY_TRIALS * (BUSTER_CANARY_SENTINELS + 1))
#define BUSTER_CANARY_RESULTS (BUSTER_CANARY_ATTEMPTS * BUSTER_CANARY_SENTINELS)
#define BUSTER_CANARY_PLAN_BYTES 65536u
#define BUSTER_CANARY_REPORT_BYTES (16u * 1024u * 1024u)

static const char *const canary_identity_fields[] = {
    "host",
    "toolchain",
    "corpus",
    "harness",
    "recipe"
};

typedef struct CanarySentinel CanarySentinel;
struct CanarySentinel
{
    uint32_t node;
    PairPlan paired;
    size_t slowdown_ppm;
};

typedef struct CanaryPlan CanaryPlan;
struct CanaryPlan
{
    PerfJson json;
    char digest[65];
    CanarySentinel sentinels[BUSTER_CANARY_SENTINELS];
    size_t count;
    size_t aa_trials;
    size_t slowdown_trials;
    size_t measurement_budget_ms;
    size_t lease_budget_ms;
    size_t max_false_alarm_ppm;
    size_t min_detection_ppm;
    bool scope_complete;
};

typedef struct CanaryCounts CanaryCounts;
struct CanaryCounts
{
    size_t planned;
    size_t present;
    size_t valid;
    size_t acceptable;
    size_t regressions;
    size_t inconclusive;
    size_t invalid;
    size_t detections;
};

typedef struct CanaryState CanaryState;
struct CanaryState
{
    CanaryCounts counts[BUSTER_CANARY_GROUPS];
    bool slots[BUSTER_CANARY_GROUPS][BUSTER_CANARY_TRIALS + 1];
    PerfBytes leases[BUSTER_CANARY_ATTEMPTS];
    char observations[BUSTER_CANARY_RESULTS][65];
    char samples[BUSTER_CANARY_RESULTS][65];
    size_t attempts;
    size_t resources;
    size_t known_costs;
    size_t known_queues;
    double measurement_ms;
    double lease_ms;
    double queue_ms;
    double max_lease_ms;
    double max_queue_ms;
    size_t sentinel_costs[BUSTER_CANARY_SENTINELS];
    double sentinel_ms[BUSTER_CANARY_SENTINELS];
    double sentinel_max_ms[BUSTER_CANARY_SENTINELS];
    PairStatus candidate;
};

static bool canary_type(const PerfJson *json, uint32_t node, PerfJsonKind kind)
{
    return node < json->node_count && json->nodes[node].kind == kind;
}

static bool canary_true(const PerfJson *json, uint32_t parent, const char *name)
{
    uint32_t node = perf_json_find(json, parent, name);
    return canary_type(json, node, PERF_JSON_BOOLEAN) && json->nodes[node].boolean;
}

static bool canary_string(const PerfJson *json, uint32_t node, char *out, size_t capacity)
{
    PerfBytes bytes = perf_json_text(json, node);
    bool valid = canary_type(json, node, PERF_JSON_STRING) && bytes.size > 0 && bytes.size < capacity && memchr(bytes.data, 0, bytes.size) == NULL;
    if (valid)
    {
        memcpy(out, bytes.data, bytes.size);
        out[bytes.size] = 0;
    }
    return valid;
}

static bool canary_digest(const PerfJson *json, uint32_t parent, const char *name, size_t width)
{
    uint32_t node = perf_json_find(json, parent, name);
    return canary_type(json, node, PERF_JSON_STRING) && paired_hex(perf_json_text(json, node), width);
}

static bool canary_build(const PerfJson *json, uint32_t node)
{
    return canary_type(json, node, PERF_JSON_OBJECT) && canary_digest(json, node, "source", 40) && canary_digest(json, node, "tree", 40) && canary_digest(json, node, "bundle_sha256", 64);
}

static bool canary_binaries(const PerfJson *json, uint32_t node, size_t count)
{
    bool valid = canary_type(json, node, PERF_JSON_ARRAY) && perf_json_count(json, node) == count;
    for (size_t i = 0; valid && i < count; ++i)
    {
        PerfBytes binary = perf_json_text(json, node + 1 + i);
        valid = canary_type(json, node + 1 + i, PERF_JSON_STRING) && paired_hex(binary, 64);
        for (size_t j = 0; valid && j < i; ++j)
        {
            valid = !perf_bytes_equal(binary, perf_json_text(json, node + 1 + j));
        }
    }
    return valid;
}

static bool canary_plan_load(const char *path, CanaryPlan *plan)
{
    PerfJson *json = &plan->json;
    size_t version = 0;
    bool valid = paired_load_json(path, json, plan->digest) && json->source.size <= BUSTER_CANARY_PLAN_BYTES && paired_count(json, 0, "version", 1, &version) && perf_json_is(json, perf_json_find(json, 0, "policy"), "disabled");
    uint32_t kind = perf_json_find(json, 0, "evidence_kind");
    valid = valid && (perf_json_is(json, kind, "native") || perf_json_is(json, kind, "synthetic") || perf_json_is(json, kind, "historical")) &&
            canary_build(json, perf_json_find(json, 0, "base")) && canary_build(json, perf_json_find(json, 0, "candidate")) &&
            paired_count(json, 0, "measurement_budget_ms", 180000, &plan->measurement_budget_ms) && plan->measurement_budget_ms >= 90000 &&
            paired_count(json, 0, "lease_budget_ms", 86400000, &plan->lease_budget_ms) && plan->lease_budget_ms >= plan->measurement_budget_ms &&
            paired_count(json, 0, "aa_trials", BUSTER_CANARY_TRIALS, &plan->aa_trials) &&
            paired_count(json, 0, "slowdown_trials", BUSTER_CANARY_TRIALS, &plan->slowdown_trials) &&
            paired_count(json, 0, "max_false_alarm_ppm", 999999, &plan->max_false_alarm_ppm) &&
            paired_count(json, 0, "min_detection_ppm", 999999, &plan->min_detection_ppm);
    uint32_t list = perf_json_find(json, 0, "sentinels");
    plan->count = perf_json_count(json, list);
    valid = valid && canary_type(json, list, PERF_JSON_ARRAY) && plan->count > 0 && plan->count <= BUSTER_CANARY_SENTINELS;
    size_t index = 0;
    unsigned categories = 0;
    for (uint32_t node = perf_json_first(json, list); valid && node != UINT32_MAX; node = perf_json_after(json, list, node))
    {
        CanarySentinel *sentinel = &plan->sentinels[index];
        sentinel->node = node;
        char path_text[4096];
        PerfBytes id = paired_field(json, node, "id");
        uint32_t category = perf_json_find(json, node, "category");
        unsigned bit = perf_json_is(json, category, "compile_latency") ? 1 : perf_json_is(json, category, "compile_throughput") ? 2 : perf_json_is(json, category, "generated_runtime") ? 4 : 0;
        valid = canary_type(json, node, PERF_JSON_OBJECT) && canary_type(json, perf_json_find(json, node, "id"), PERF_JSON_STRING) && perf_identifier(id) && bit &&
                canary_string(json, perf_json_find(json, node, "paired_plan"), path_text, sizeof(path_text)) &&
                paired_plan(path_text, &sentinel->paired) && sentinel->paired.json.source.size <= BUSTER_CANARY_PLAN_BYTES && sentinel->paired.primary_count == 1 && sentinel->paired.primary[0] &&
                canary_digest(json, node, "paired_plan_sha256", 64) && perf_json_is(json, perf_json_find(json, node, "paired_plan_sha256"), sentinel->paired.digest) &&
                canary_build(json, perf_json_find(json, node, "slowdown")) &&
                paired_count(json, node, "slowdown_ppm", 1000000, &sentinel->slowdown_ppm) && (double)sentinel->slowdown_ppm > sentinel->paired.budget[0] * 1000000 &&
                canary_binaries(json, perf_json_find(json, node, "base_binaries"), sentinel->paired.layouts) &&
                canary_binaries(json, perf_json_find(json, node, "candidate_binaries"), sentinel->paired.layouts) &&
                canary_binaries(json, perf_json_find(json, node, "slowdown_binaries"), sentinel->paired.layouts);
        uint32_t identity = perf_json_find(json, node, "identity");
        for (size_t i = 0; valid && i < sizeof(canary_identity_fields) / sizeof(*canary_identity_fields); ++i)
        {
            valid = canary_digest(json, identity, canary_identity_fields[i], 64);
        }
        for (size_t i = 0; valid && i < index; ++i)
        {
            valid = !perf_bytes_equal(id, paired_field(json, plan->sentinels[i].node, "id"));
        }
        // The existing table supports up to three primary comparisons. Use
        // the suite's family size, including both references, for every case.
        sentinel->paired.primary_count = plan->count;
        categories |= bit;
        ++index;
    }
    plan->scope_complete = categories == 7;
    return valid;
}

static bool canary_equal(const PerfJson *left, uint32_t parent_left, const char *name_left, const PerfJson *right, uint32_t parent_right, const char *name_right)
{
    uint32_t a = perf_json_find(left, parent_left, name_left);
    uint32_t b = perf_json_find(right, parent_right, name_right);
    return canary_type(left, a, PERF_JSON_STRING) && canary_type(right, b, PERF_JSON_STRING) && perf_bytes_equal(perf_json_text(left, a), perf_json_text(right, b));
}

static bool canary_same_binaries(const PerfJson *expected, uint32_t wanted, const PerfJson *observed, uint32_t actual)
{
    size_t count = perf_json_count(expected, wanted);
    bool valid = canary_type(observed, actual, PERF_JSON_ARRAY) && perf_json_count(observed, actual) == count;
    for (size_t i = 0; valid && i < count; ++i)
    {
        valid = perf_bytes_equal(perf_json_text(expected, wanted + 1 + i), perf_json_text(observed, actual + 1 + i));
    }
    return valid;
}

static bool canary_identity(const CanaryPlan *plan, size_t index, size_t group, size_t trial, PerfBytes lease, const PairReport *report)
{
    const CanarySentinel *sentinel = &plan->sentinels[index];
    const PerfJson *expected = &plan->json;
    const PerfJson *observed = &report->dataset.document;
    uint32_t receipt = perf_json_find(observed, perf_json_find(observed, 0, "extensions"), "canary");
    uint32_t base = perf_json_find(expected, 0, "base");
    bool candidate = group == plan->count + 1;
    bool slowed = group == index + 1;
    uint32_t head = candidate ? perf_json_find(expected, 0, "candidate") : slowed ? perf_json_find(expected, sentinel->node, "slowdown") : base;
    const char *kind = candidate ? "candidate" : group ? "slowdown" : "aa";
    size_t receipt_trial = 0;
    size_t ppm = 0;
    uint64_t raw_ppm = 0;
    uint32_t ppm_node = perf_json_find(observed, receipt, "slowdown_ppm");
    uint32_t lease_node = perf_json_find(observed, receipt, "lease_id");
    bool valid = canary_type(observed, receipt, PERF_JSON_OBJECT) &&
                 canary_digest(observed, receipt, "plan_sha256", 64) && perf_json_is(observed, perf_json_find(observed, receipt, "plan_sha256"), plan->digest) &&
                 perf_json_is(observed, perf_json_find(observed, receipt, "kind"), kind) &&
                 canary_equal(expected, sentinel->node, "id", observed, receipt, "sentinel") &&
                 canary_equal(expected, 0, "evidence_kind", observed, receipt, "evidence_kind") &&
                 canary_type(observed, lease_node, PERF_JSON_STRING) && perf_bytes_equal(perf_json_text(observed, lease_node), lease) &&
                 paired_count(observed, receipt, "trial", BUSTER_CANARY_TRIALS, &receipt_trial) && receipt_trial == trial &&
                 canary_equal(expected, base, "tree", observed, receipt, "base_tree") &&
                 canary_equal(expected, head, "tree", observed, receipt, "head_tree") &&
                 canary_equal(expected, base, "bundle_sha256", observed, receipt, "base_bundle_sha256") &&
                 canary_equal(expected, head, "bundle_sha256", observed, receipt, "head_bundle_sha256") &&
                 canary_true(observed, receipt, "output_validated") && canary_true(observed, receipt, "prepared_off_host") && canary_true(observed, receipt, "host_clean") &&
                 canary_type(observed, ppm_node, PERF_JSON_NUMBER) && perf_uint64(perf_json_text(observed, ppm_node), &raw_ppm) && raw_ppm <= 1000000;
    ppm = (size_t)raw_ppm;
    valid = valid && ppm == (slowed ? sentinel->slowdown_ppm : 0);
    if (group > 0 && !candidate)
    {
        valid = valid && canary_equal(expected, plan->sentinels[group - 1].node, "id", observed, receipt, "target");
    }
    uint32_t identity = perf_json_find(expected, sentinel->node, "identity");
    for (size_t i = 0; valid && i < sizeof(canary_identity_fields) / sizeof(*canary_identity_fields); ++i)
    {
        valid = canary_equal(expected, identity, canary_identity_fields[i], observed, report->identity, canary_identity_fields[i]);
    }
    for (size_t side = 0; valid && side < PAIRED_ROLES; ++side)
    {
        uint32_t build = perf_json_find(observed, report->identity, paired_roles[side]);
        uint32_t source = side == 1 ? head : base;
        const char *binaries = side != 1 ? "base_binaries" : candidate ? "candidate_binaries" : slowed ? "slowdown_binaries" : "base_binaries";
        valid = canary_equal(expected, source, "source", observed, build, "source") &&
                canary_same_binaries(expected, perf_json_find(expected, sentinel->node, binaries), observed, perf_json_find(observed, build, "binaries"));
    }
    if (perf_json_is(expected, perf_json_find(expected, 0, "evidence_kind"), "native"))
    {
        valid = valid && perf_json_is(observed, perf_json_find(observed, 0, "kind"), "measured") && report->warmups_verified;
    }
    return valid;
}

// Exact binomial-tail inversion. Trial counts are at most 256; log terms avoid
// overflow and underflow from starting the recurrence in an extreme tail.
static double canary_binomial_cdf(size_t successes, size_t trials, double probability)
{
    double sum = 0;
    for (size_t i = 0; i <= successes; ++i)
    {
        double term = lgamma((double)trials + 1) - lgamma((double)i + 1) - lgamma((double)(trials - i) + 1) + (double)i * log(probability) + (double)(trials - i) * log1p(-probability);
        sum += exp(term);
    }
    return fmin(1, sum);
}

static double canary_binomial_bound(size_t successes, size_t trials, double tail, bool upper)
{
    double low = 0;
    double high = 1;
    if (trials > 0 && (upper ? successes < trials : successes > 0))
    {
        size_t k = upper ? successes : successes - 1;
        double target = upper ? tail : 1 - tail;
        for (size_t i = 0; i < 64; ++i)
        {
            double middle = (low + high) / 2;
            if (canary_binomial_cdf(k, trials, middle) > target)
            {
                low = middle;
            }
            else
            {
                high = middle;
            }
        }
    }
    else
    {
        low = high = upper ? 1 : 0;
    }
    return upper ? high : low;
}

static size_t canary_find_sentinel(const CanaryPlan *plan, PerfBytes id)
{
    size_t index = 0;
    while (index < plan->count && !perf_bytes_equal(id, paired_field(&plan->json, plan->sentinels[index].node, "id")))
    {
        ++index;
    }
    return index;
}

static bool canary_milliseconds(const PerfJson *json, uint32_t parent, const char *name, double *value, bool *known)
{
    uint32_t node = perf_json_find(json, parent, name);
    bool valid = canary_type(json, node, PERF_JSON_NULL);
    *known = false;
    *value = 0;
    if (canary_type(json, node, PERF_JSON_NUMBER))
    {
        PerfBytes bytes = perf_json_text(json, node);
        char text[64];
        valid = bytes.size > 0 && bytes.size < sizeof(text);
        if (valid)
        {
            memcpy(text, bytes.data, bytes.size);
            text[bytes.size] = 0;
            char *end = NULL;
            *value = strtod(text, &end);
            valid = end == text + bytes.size && isfinite(*value) && *value >= 0 && *value <= 86400000;
            *known = valid;
        }
    }
    return valid;
}

static bool canary_boolean(const PerfJson *json, uint32_t parent, const char *name, bool *value)
{
    uint32_t node = perf_json_find(json, parent, name);
    *value = perf_json_is(json, node, "true");
    return canary_type(json, node, PERF_JSON_BOOLEAN);
}

static const char *canary_verdict(PairStatus status)
{
    return status == PAIR_PASS ? "acceptable" : status == PAIR_REGRESSION ? "confirmed_regression" : "inconclusive";
}

static bool canary_output_bounded(FILE *out)
{
    long bytes = ftell(out);
    return bytes >= 0 && (unsigned long)bytes <= BUSTER_CANARY_REPORT_BYTES && !ferror(out);
}

static bool canary_result(FILE *out, const CanaryPlan *plan, const PerfJson *campaign, uint32_t node, size_t index, size_t group, size_t trial, PerfBytes lease, double elapsed, const char *evidence_root, CanaryState *state, PairStatus *status)
{
    char path[4096];
    bool valid = canary_string(campaign, perf_json_find(campaign, node, "manifest"), path, sizeof(path)) && canary_digest(campaign, node, "manifest_sha256", 64);
    *status = PAIR_INVALID;
    PairReport report = {0};
    report.dataset.evidence_root = evidence_root;
    char hash[65];
    fputs("{\"sentinel\":", out);
    paired_json_value(out, &plan->json, perf_json_find(&plan->json, plan->sentinels[index].node, "id"));
    fputs(",\"elapsed_ms\":", out);
    paired_json_value(out, campaign, perf_json_find(campaign, node, "elapsed_ms"));
    fputs(",\"paired\":", out);
    bool eligible = false;
    const char *reason = "invalid_result_descriptor";
    if (valid)
    {
        paired_report(out, &plan->sentinels[index].paired, path, &report);
        // Bind the bytes actually parsed, not an earlier read of the path.
        bool integrity = perf_sha256(perf_buffer_bytes(&report.dataset.document.source), hash) && perf_json_is(campaign, perf_json_find(campaign, node, "manifest_sha256"), hash);
        const PairPlan *pair = &plan->sentinels[index].paired;
        double rounding = 0.0005 * (double)(pair->units * pair->inner * PAIRED_ROLES) + 0.000001;
        bool plausible_cost = elapsed + rounding >= report.measured_wall_ms;
        bool identity = canary_identity(plan, index, group, trial, lease, &report);
        eligible = integrity && plausible_cost && report.status != PAIR_INVALID && report.status != PAIR_NONE && identity;
        reason = !report.dataset.document.source.size ? "manifest_unavailable_or_invalid" : !integrity ? "manifest_digest_mismatch" : report.status == PAIR_NONE ? "not_measured" : report.status == PAIR_INVALID ? "invalid_or_incomplete_comparison" : !plausible_cost ? "impossible_elapsed_cost" : !identity ? "identity_or_receipt_mismatch" : "eligible_comparison";
        PerfResource *raw = perf_resource_find(&report.dataset, perf_literal("observations"));
        PerfBytes digest = raw ? paired_field(&report.dataset.document, raw->definition, "sha256") : (PerfBytes){0};
        if (paired_hex(digest, 64))
        {
            for (size_t i = 0; valid && i < state->resources; ++i)
            {
                valid = memcmp(state->observations[i], digest.data, 64) != 0 && (!report.samples_sha256[0] || strcmp(state->samples[i], report.samples_sha256) != 0);
            }
            valid = valid && state->resources < BUSTER_CANARY_RESULTS;
            if (valid)
            {
                memcpy(state->samples[state->resources], report.samples_sha256, 65);
                memcpy(state->observations[state->resources++], digest.data, 64);
            }
        }
    }
    else
    {
        fputs("null", out);
    }
    *status = eligible ? report.status : PAIR_INVALID;
    fprintf(out, ",\"family_primary_count\":%zu,\"measured_wall_ms\":%.12g,\"samples_sha256\":\"%s\",\"evidence_valid\":%s,\"status\":\"%s\",\"reason\":\"%s\"}", plan->count, report.measured_wall_ms, report.samples_sha256, eligible ? "true" : "false", paired_status[*status], reason);
    perf_dataset_free(&report.dataset);
    return valid && canary_output_bounded(out);
}

static bool canary_attempt(FILE *out, const CanaryPlan *plan, const PerfJson *campaign, uint32_t node, const char *evidence_root, CanaryState *state)
{
    uint32_t kind = perf_json_find(campaign, node, "kind");
    bool candidate = perf_json_is(campaign, kind, "candidate");
    bool aa = perf_json_is(campaign, kind, "aa");
    uint32_t target_node = perf_json_find(campaign, node, "target");
    size_t target = canary_type(campaign, target_node, PERF_JSON_STRING) ? canary_find_sentinel(plan, perf_json_text(campaign, target_node)) : plan->count;
    size_t group = candidate ? plan->count + 1 : aa ? 0 : target + 1;
    size_t trial = 0;
    size_t maximum = candidate ? 1 : aa ? plan->aa_trials : plan->slowdown_trials;
    bool valid = canary_type(campaign, node, PERF_JSON_OBJECT) && (candidate || aa || (perf_json_is(campaign, kind, "slowdown") && target < plan->count)) &&
                 paired_count(campaign, node, "trial", maximum, &trial) && state->attempts < BUSTER_CANARY_ATTEMPTS;
    PerfBytes lease = paired_field(campaign, node, "lease_id");
    valid = valid && canary_type(campaign, perf_json_find(campaign, node, "lease_id"), PERF_JSON_STRING) && perf_identifier(lease);
    for (size_t i = 0; valid && i < state->attempts; ++i)
    {
        valid = !perf_bytes_equal(lease, state->leases[i]);
    }
    if (valid)
    {
        valid = !state->slots[group][trial];
    }
    if (valid)
    {
        state->slots[group][trial] = true;
        state->leases[state->attempts++] = lease;
        ++state->counts[group].present;
    }
    double measurement = 0;
    double hold = 0;
    double queue = 0;
    bool measured = false;
    bool held = false;
    bool queued = false;
    bool completed = false;
    bool contaminated = false;
    valid = valid && canary_milliseconds(campaign, node, "measurement_ms", &measurement, &measured) &&
            canary_milliseconds(campaign, node, "lease_ms", &hold, &held) && canary_milliseconds(campaign, node, "queue_ms", &queue, &queued) &&
            canary_boolean(campaign, node, "completed", &completed) && canary_boolean(campaign, node, "contaminated", &contaminated);
    uint32_t results = perf_json_find(campaign, node, "results");
    valid = valid && canary_type(campaign, results, PERF_JSON_ARRAY) && perf_json_count(campaign, results) <= plan->count;
    bool seen[BUSTER_CANARY_SENTINELS] = {0};
    PairStatus statuses[BUSTER_CANARY_SENTINELS] = {PAIR_INVALID, PAIR_INVALID, PAIR_INVALID};
    bool times_known = true;
    double sum = 0;
    fputs("{\"kind\":", out);
    paired_json_value(out, campaign, kind);
    fprintf(out, ",\"trial\":%zu,\"target\":", trial);
    paired_json_value(out, campaign, perf_json_find(campaign, node, "target"));
    fputs(",\"lease_id\":", out);
    paired_json_value(out, campaign, perf_json_find(campaign, node, "lease_id"));
    fputs(",\"results\":[", out);
    size_t count = 0;
    for (uint32_t item = perf_json_first(campaign, results); valid && item != UINT32_MAX; item = perf_json_after(campaign, results, item))
    {
        size_t index = canary_find_sentinel(plan, paired_field(campaign, item, "sentinel"));
        double elapsed = 0;
        bool known = false;
        valid = canary_type(campaign, perf_json_find(campaign, item, "sentinel"), PERF_JSON_STRING) && index < plan->count && !seen[index] && canary_milliseconds(campaign, item, "elapsed_ms", &elapsed, &known);
        if (valid)
        {
            seen[index] = true;
            times_known = times_known && known && elapsed > 0;
            sum += elapsed;
            state->sentinel_costs[index] += known;
            state->sentinel_ms[index] += known ? elapsed : 0;
            state->sentinel_max_ms[index] = fmax(state->sentinel_max_ms[index], known ? elapsed : 0);
            if (count++)
            {
                fputc(',', out);
            }
            valid = canary_result(out, plan, campaign, item, index, group, trial, lease, elapsed, evidence_root, state, &statuses[index]);
        }
    }
    bool evidence_valid = count == plan->count;
    bool regression = false;
    bool uncertain = false;
    for (size_t i = 0; i < plan->count; ++i)
    {
        evidence_valid = evidence_valid && seen[i] && statuses[i] != PAIR_INVALID;
        regression = regression || statuses[i] == PAIR_REGRESSION;
        uncertain = uncertain || statuses[i] == PAIR_UNCERTAIN;
    }
    bool costs_valid = measured && held && times_known && measurement > 0 && hold > 0 && sum <= measurement && measurement <= hold;
    bool budget = costs_valid && measurement <= plan->measurement_budget_ms && hold <= plan->lease_budget_ms;
    bool usable = evidence_valid && completed && !contaminated && budget;
    PairStatus status = !usable ? PAIR_INVALID : regression ? PAIR_REGRESSION : uncertain ? PAIR_UNCERTAIN : PAIR_PASS;
    const char *reason = !evidence_valid ? "missing_or_ineligible_sentinel" : !completed ? "attempt_incomplete" : contaminated ? "contaminated" : !costs_valid ? "unknown_or_inconsistent_cost" : !budget ? "budget_exhausted" : regression ? "primary_regression" : uncertain ? "insufficient_precision" : "all_primaries_acceptable";
    fprintf(out, "],\"complete_evidence\":%s,\"within_budget\":%s,\"completed\":%s,\"contaminated\":%s,\"status\":\"%s\",\"reason\":\"%s\",\"detected_regressions\":[", evidence_valid ? "true" : "false", budget ? "true" : "false", completed ? "true" : "false", contaminated ? "true" : "false", paired_status[status], reason);
    size_t findings = 0;
    for (size_t i = 0; i < plan->count; ++i)
    {
        if (statuses[i] == PAIR_REGRESSION)
        {
            if (findings++)
            {
                fputc(',', out);
            }
            paired_json_value(out, &plan->json, perf_json_find(&plan->json, plan->sentinels[i].node, "id"));
        }
    }
    fputs("],\"measurement_ms\":", out);
    paired_json_value(out, campaign, perf_json_find(campaign, node, "measurement_ms"));
    fputs(",\"lease_ms\":", out);
    paired_json_value(out, campaign, perf_json_find(campaign, node, "lease_ms"));
    fputs(",\"queue_ms\":", out);
    paired_json_value(out, campaign, perf_json_find(campaign, node, "queue_ms"));
    fputs("}", out);
    if (valid)
    {
        CanaryCounts *counts = &state->counts[group];
        counts->valid += usable;
        counts->acceptable += status == PAIR_PASS;
        counts->regressions += status == PAIR_REGRESSION;
        counts->inconclusive += status == PAIR_UNCERTAIN;
        counts->invalid += status == PAIR_INVALID;
        counts->detections += usable && !aa && !candidate && statuses[target] == PAIR_REGRESSION;
        state->measurement_ms += measured ? measurement : 0;
        state->lease_ms += held ? hold : 0;
        state->queue_ms += queued ? queue : 0;
        state->known_costs += measured && held;
        state->known_queues += queued;
        state->max_lease_ms = fmax(state->max_lease_ms, held ? hold : 0);
        state->max_queue_ms = fmax(state->max_queue_ms, queued ? queue : 0);
        if (candidate)
        {
            state->candidate = status;
        }
    }
    return valid && canary_output_bounded(out);
}

static void canary_counts_write(FILE *out, const CanaryCounts *counts, double tail, bool aa)
{
    size_t successes = aa ? counts->regressions : counts->detections;
    fprintf(out, "{\"planned\":%zu,\"observed\":%zu,\"valid\":%zu,\"missing\":%zu,\"acceptable\":%zu,\"regressions\":%zu,\"inconclusive\":%zu,\"invalid\":%zu,\"%s\":%zu,\"rate\":", counts->planned, counts->present, counts->valid, counts->planned - counts->present, counts->acceptable, counts->regressions, counts->inconclusive, counts->invalid, aa ? "false_alerts" : "detections", successes);
    if (counts->valid)
    {
        fprintf(out, "%.12g,\"bound\":%.12g", (double)successes / counts->valid, canary_binomial_bound(successes, counts->valid, tail, aa));
    }
    else
    {
        fputs("null,\"bound\":null", out);
    }
    fputs("}", out);
}

static bool canary_report(FILE *out, const char *plan_path, const char *campaign_path, const char *evidence_root)
{
    CanaryPlan plan = {0};
    PerfJson campaign = {0};
    CanaryState *state = calloc(1, sizeof(*state));
    char campaign_digest[65];
    bool valid = state && canary_plan_load(plan_path, &plan) && paired_load_json(campaign_path, &campaign, campaign_digest) && campaign.source.size <= BUSTER_CANARY_REPORT_BYTES;
    size_t version = 0;
    uint32_t attempts = perf_json_find(&campaign, 0, "attempts");
    valid = valid && paired_count(&campaign, 0, "version", 1, &version) && canary_digest(&campaign, 0, "plan_sha256", 64) && perf_json_is(&campaign, perf_json_find(&campaign, 0, "plan_sha256"), plan.digest) &&
            canary_type(&campaign, attempts, PERF_JSON_ARRAY) && perf_json_count(&campaign, attempts) <= BUSTER_CANARY_ATTEMPTS;
    char *text = NULL;
    size_t size = 0;
    FILE *buffer = valid ? open_memstream(&text, &size) : NULL;
    valid = valid && buffer != NULL;
    if (valid)
    {
        state->counts[0].planned = plan.aa_trials;
        for (size_t i = 0; i < plan.count; ++i)
        {
            state->counts[i + 1].planned = plan.slowdown_trials;
        }
        state->counts[plan.count + 1].planned = 1;
        state->candidate = PAIR_INVALID;
        fprintf(buffer, "{\"version\":1,\"input_valid\":true,\"decision\":\"informational_only\",\"required_check_enabled\":false,\"native_acceptance_established\":false,\"plan_sha256\":\"%s\",\"campaign_sha256\":\"%s\",\"evidence_kind\":", plan.digest, campaign_digest);
        paired_json_value(buffer, &plan.json, perf_json_find(&plan.json, 0, "evidence_kind"));
        fprintf(buffer, ",\"measurement_budget_ms\":%zu,\"lease_budget_ms\":%zu,\"max_false_alarm_ppm\":%zu,\"min_detection_ppm\":%zu", plan.measurement_budget_ms, plan.lease_budget_ms, plan.max_false_alarm_ppm, plan.min_detection_ppm);
        fputs(",\"base\":", buffer);
        paired_json_value(buffer, &plan.json, perf_json_find(&plan.json, 0, "base"));
        fputs(",\"candidate\":", buffer);
        paired_json_value(buffer, &plan.json, perf_json_find(&plan.json, 0, "candidate"));
        fprintf(buffer, ",\"scope_complete\":%s,\"family_primary_count\":%zu,\"attempts\":[", plan.scope_complete ? "true" : "false", plan.count);
        size_t count = 0;
        for (uint32_t node = perf_json_first(&campaign, attempts); valid && node != UINT32_MAX; node = perf_json_after(&campaign, attempts, node))
        {
            if (count++)
            {
                fputc(',', buffer);
            }
            valid = canary_attempt(buffer, &plan, &campaign, node, evidence_root, state);
        }
        double tail = 0.05 / (double)(plan.count + 1);
        bool complete = true;
        bool targets = state->counts[0].valid > 0 && state->counts[0].inconclusive == 0 &&
                       canary_binomial_bound(state->counts[0].regressions, state->counts[0].valid, tail, true) <= (double)plan.max_false_alarm_ppm / 1000000;
        for (size_t i = 0; i <= plan.count; ++i)
        {
            const CanaryCounts *counts = &state->counts[i];
            complete = complete && counts->valid == counts->planned;
            if (i)
            {
                targets = targets && counts->valid > 0 && canary_binomial_bound(counts->detections, counts->valid, tail, false) >= (double)plan.min_detection_ppm / 1000000;
            }
        }
        bool costs_complete = state->known_costs == state->attempts && state->known_queues == state->attempts;
        fprintf(buffer, "],\"calibration_complete\":%s,\"statistical_targets_met\":%s,\"costs_complete\":%s,\"candidate_verdict\":\"%s\",\"verdict\":\"%s\",\"calibration\":{\"family_confidence\":0.95,\"one_sided_tail\":%.17g,\"denominator\":\"valid observed whole-suite trials; independence is a producer assumption\",\"aa\":", complete ? "true" : "false", targets ? "true" : "false", costs_complete ? "true" : "false", canary_verdict(state->candidate), canary_verdict(complete && targets && costs_complete && plan.scope_complete ? state->candidate : PAIR_INVALID), tail);
        canary_counts_write(buffer, &state->counts[0], tail, true);
        fputs(",\"slowdowns\":[", buffer);
        for (size_t i = 0; i < plan.count; ++i)
        {
            fprintf(buffer, "%s{\"sentinel\":", i ? "," : "");
            paired_json_value(buffer, &plan.json, perf_json_find(&plan.json, plan.sentinels[i].node, "id"));
            fprintf(buffer, ",\"effect_ppm\":%zu,\"trials\":", plan.sentinels[i].slowdown_ppm);
            canary_counts_write(buffer, &state->counts[i + 1], tail, false);
            fputc('}', buffer);
        }
        fprintf(buffer, "]},\"costs\":{\"attempts\":%zu,\"known_measurement_and_lease\":%zu,\"known_queue_wait\":%zu,\"recorded_measurement_ms\":%.12g,\"recorded_lease_ms\":%.12g,\"recorded_queue_ms\":%.12g,\"max_recorded_lease_ms\":%.12g,\"max_recorded_queue_ms\":%.12g},\"sentinel_costs\":[", state->attempts, state->known_costs, state->known_queues, state->measurement_ms, state->lease_ms, state->queue_ms, state->max_lease_ms, state->max_queue_ms);
        for (size_t i = 0; i < plan.count; ++i)
        {
            fprintf(buffer, "%s{\"sentinel\":", i ? "," : "");
            paired_json_value(buffer, &plan.json, perf_json_find(&plan.json, plan.sentinels[i].node, "id"));
            fprintf(buffer, ",\"known\":%zu,\"recorded_elapsed_ms\":%.12g,\"max_recorded_elapsed_ms\":%.12g}", state->sentinel_costs[i], state->sentinel_ms[i], state->sentinel_max_ms[i]);
        }
        fputs("],\"limitations\":[\"Disabled report only; no scheduler, workflow gate, host access or baseline promotion\",\"Receipt equality does not prove commit-to-tree, executed binary, output, host or slowdown provenance\",\"Native capacity and interference require the existing nightly, author-request and timing evidence\",\"Statistical rate bounds condition on valid trials; missing and invalid attempts remain coverage failures\",\"Synthetic and historical evidence cannot establish native acceptance\"]}\n", buffer);
    }
    if (buffer)
    {
        valid = fclose(buffer) == 0 && size <= BUSTER_CANARY_REPORT_BYTES && valid;
    }
    if (valid)
    {
        valid = fwrite(text, 1, size, out) == size && !ferror(out);
    }
    else
    {
        fputs("{\"version\":1,\"input_valid\":false,\"decision\":\"informational_only\",\"required_check_enabled\":false,\"native_acceptance_established\":false,\"verdict\":\"inconclusive\",\"error\":\"invalid plan, campaign, slot, repeated evidence or report limit\"}\n", out);
    }
    free(text);
    free(state);
    for (size_t i = 0; i < BUSTER_CANARY_SENTINELS; ++i)
    {
        perf_json_free(&plan.sentinels[i].paired.json);
    }
    perf_json_free(&plan.json);
    perf_json_free(&campaign);
    return valid;
}
