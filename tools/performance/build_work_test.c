/* Synthetic sealed receipts exercise the same offline reader as native records.
 * These tests verify reporting and rejection, never benchmark qualification.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 */
typedef enum BuildWorkMutation BuildWorkMutation;
enum BuildWorkMutation
{
    BUILD_WORK_TEST_NONE,
    BUILD_WORK_TEST_CORRUPT,
    BUILD_WORK_TEST_MISSING_CANDIDATE,
    BUILD_WORK_TEST_SOURCE,
    BUILD_WORK_TEST_TREE,
    BUILD_WORK_TEST_CPUS,
    BUILD_WORK_TEST_CACHE,
    BUILD_WORK_TEST_NOOP,
    BUILD_WORK_TEST_RESTORED,
    BUILD_WORK_TEST_REFERENCE,
    BUILD_WORK_TEST_CONTROL,
    BUILD_WORK_TEST_EXIT,
    BUILD_WORK_TEST_DUPLICATE_COUNT,
    BUILD_WORK_TEST_DUPLICATE_OBJECT,
    BUILD_WORK_TEST_TRUNCATED_USAGE,
    BUILD_WORK_TEST_NEGATIVE,
    BUILD_WORK_TEST_VERSION,
    BUILD_WORK_TEST_BUDGET,
    BUILD_WORK_TEST_LOCK_SCOPE,
    BUILD_WORK_TEST_NO_CACHE_HIT,
    BUILD_WORK_TEST_NONINCREASING_CACHE
};

typedef struct BuildWorkFixture BuildWorkFixture;
struct BuildWorkFixture
{
    const char* status;
    size_t scenario;
    BuildWorkMutation mutation;
    bool warm_cache;
    double base_wall;
    double candidate_wall;
};

static bool build_work_test_resource(FILE* manifest, const char* directory, const char* name, const char* text, bool* comma)
{
    char path[512];
    const int length = snprintf(path, sizeof(path), "%s/%s", directory, name);
    FILE* file = length > 0 && (size_t)length < sizeof(path) ? fopen(path, "w") : NULL;
    bool valid = file != NULL;
    if (valid)
    {
        valid = fputs(text, file) >= 0;
        valid = fclose(file) == 0 && valid;
    }
    char digest[65];
    valid = valid && perf_sha256(perf_literal(text), digest);
    if (valid)
    {
        fprintf(manifest, "%s{\"id\":\"%s\",\"format\":\"build-scenarios-v3\",\"path\":\"%s\",\"sha256\":\"%s\",\"bytes\":\"%zu\"}", *comma ? "," : "", name, name, digest, strlen(text));
        *comma = true;
    }
    return valid;
}

static bool build_work_test_side(FILE* manifest, const char* directory, size_t index, BuildWorkFixture fixture, bool* comma)
{
    const char* side = index == 0 ? "base" : "candidate";
    const bool mutate = index == 1;
    char name[128];
    char text[4096];
    bool valid = true;
    // A source edit, and build-option's debug information, recompile; no-op, generated-input and link-input don't.
    const bool source_edit = fixture.scenario == 0 || (fixture.scenario >= 2 && fixture.scenario <= 5) || fixture.scenario == 7;
    const unsigned compiles = source_edit ? (unsigned)index + 1 : 0;
    const unsigned links = fixture.scenario == 1 ? 0 : 1;
    const unsigned post = fixture.scenario == 1 ? 0 : 1;
    snprintf(name, sizeof(name), "%s-source-tsv", side);
    snprintf(text, sizeof(text), "%040x\t%040x\n", (unsigned)index + 1 + (mutate && fixture.mutation == BUILD_WORK_TEST_SOURCE),
             (unsigned)index + 3 + (mutate && fixture.mutation == BUILD_WORK_TEST_TREE));
    valid = build_work_test_resource(manifest, directory, name, text, comma);
    snprintf(name, sizeof(name), "%s-measured-usage-tsv", side);
    const double wall = index == 0 ? fixture.base_wall : fixture.candidate_wall;
    snprintf(text, sizeof(text), "exit\twall_s\tuser_s\tsystem_s\tmax_process_rss_kib\n%u\t%.9f\t2.000000\t0.000000\t1024\n",
             mutate && fixture.mutation == BUILD_WORK_TEST_EXIT ? 7u : 0u,
             mutate && fixture.mutation == BUILD_WORK_TEST_NEGATIVE ? -1.0 : wall);
    if (mutate && fixture.mutation == BUILD_WORK_TEST_TRUNCATED_USAGE)
    {
        text[strlen(text) - 1] = 0;
    }
    valid = valid && build_work_test_resource(manifest, directory, name, text, comma);
    snprintf(name, sizeof(name), "%s-measured-work-tsv", side);
    char* commands = NULL;
    size_t command_size = 0;
    FILE* work = open_memstream(&commands, &command_size);
    valid = valid && work != NULL;
    if (work != NULL)
    {
        for (unsigned i = 0; i < compiles; ++i)
        {
            fprintf(work, "compile_output\tparts/%s-%u.o\n", side, i);
        }
        if (links != 0)
        {
            fputs("link_output\tRelease/compiler.link\n", work);
        }
        fprintf(work, "edges\t%u\ncompiler_invocations\t%u\ncompiles\t%u\ncompile_and_links\t0\nlinks\t%u\npost_links\t%u\ndirty_reasons\t0\n", compiles + links + post, compiles + links, compiles, links, post);
        if (mutate && fixture.mutation == BUILD_WORK_TEST_DUPLICATE_COUNT)
        {
            fprintf(work, "compiles\t%u\n", compiles);
        }
        valid = fclose(work) == 0 && valid;
    }
    valid = valid && build_work_test_resource(manifest, directory, name, commands, comma);
    snprintf(name, sizeof(name), "%s-plan-work-tsv", side);
    valid = valid && build_work_test_resource(manifest, directory, name, commands, comma);
    free(commands);
    snprintf(name, sizeof(name), "%s-rebuilt-objects-txt", side);
    text[0] = 0;
    if (compiles > 0)
    {
        snprintf(text, sizeof(text), "parts/%s-0.o\n", side);
        if (compiles > 1)
        {
            snprintf(text + strlen(text), sizeof(text) - strlen(text), "parts/%s-%u.o\n", side, fixture.mutation == BUILD_WORK_TEST_DUPLICATE_OBJECT ? 0u : 1u);
        }
    }
    valid = valid && build_work_test_resource(manifest, directory, name, text, comma);
    const char* const noops[] = { "baseline-no-op-work-tsv", "edited-no-op-work-tsv", "restored-no-op-work-tsv" };
    for (size_t i = fixture.scenario == 0 ? 1 : 0; valid && i < 3; ++i)
    {
        snprintf(name, sizeof(name), "%s-%s", side, noops[i]);
        snprintf(text, sizeof(text), "edges\t%u\ncompiler_invocations\t0\ncompiles\t0\ncompile_and_links\t0\nlinks\t0\npost_links\t0\ndirty_reasons\t0\n", mutate && i == 1 && fixture.mutation == BUILD_WORK_TEST_NOOP ? 1u : 0u);
        valid = build_work_test_resource(manifest, directory, name, text, comma);
    }
    const unsigned baseline = (unsigned)index + 1;
    const unsigned measured = fixture.scenario == 1 ? baseline : baseline + 10;
    char initial[65] = "";
    char reference[65] = "";
    if (fixture.scenario != 0)
    {
        snprintf(initial, sizeof(initial), "%064x", baseline);
    }
    if (fixture.scenario > 1 || fixture.warm_cache)
    {
        snprintf(reference, sizeof(reference), "%064x", measured + (mutate && fixture.mutation == BUILD_WORK_TEST_REFERENCE));
    }
    snprintf(name, sizeof(name), "%s-product-tsv", side);
    snprintf(text, sizeof(text), "baseline\t%s\nmeasured\t%064x\nclean_reference\t%s\nrestored\t%064x\n", initial, measured, reference,
             (fixture.scenario == 0 ? measured : baseline) + (mutate && fixture.mutation == BUILD_WORK_TEST_RESTORED));
    valid = valid && build_work_test_resource(manifest, directory, name, text, comma);
    snprintf(name, sizeof(name), "%s-controls-tsv", side);
    snprintf(text, sizeof(text), "output_check\tpassed\nproduct_test\t%s\nsource_restoration\tpassed\n", mutate && fixture.mutation == BUILD_WORK_TEST_CONTROL ? "failed" : "passed");
    valid = valid && build_work_test_resource(manifest, directory, name, text, comma);
    snprintf(name, sizeof(name), "%s-complete", side);
    valid = valid && build_work_test_resource(manifest, directory, name, "", comma);
    if (valid && fixture.warm_cache)
    {
        snprintf(name, sizeof(name), "%s-cache-before-tsv", side);
        valid = build_work_test_resource(manifest, directory, name, "direct_cache_hit\t2\npreprocessed_cache_hit\t0\ncache_miss\t2\n", comma);
        snprintf(name, sizeof(name), "%s-cache-after-tsv", side);
        snprintf(text, sizeof(text), "direct_cache_hit\t%u\npreprocessed_cache_hit\t0\ncache_miss\t2\n", mutate && fixture.mutation == BUILD_WORK_TEST_NO_CACHE_HIT ? 2u : mutate && fixture.mutation == BUILD_WORK_TEST_NONINCREASING_CACHE ? 1u : 3u);
        valid = valid && build_work_test_resource(manifest, directory, name, text, comma);
    }
    return valid;
}

static bool build_work_test_fixture(const char* directory, const char* manifest_path, BuildWorkFixture fixture)
{
    FILE* manifest = fopen(manifest_path, "w");
    bool valid = manifest != NULL;
    bool comma = false;
    const char* cache = fixture.warm_cache ? "warm-ccache" : "disabled";
    if (valid)
    {
        fprintf(manifest, "{\"format\":\"buster-benchmark\",\"version\":1,\"id\":\"build-fixture\",\"kind\":\"synthetic_example\",\"status\":\"%s\",\"recorded_at\":\"2026-11-30T00:00:00Z\",\"producer\":{\"name\":\"build-scenarios\",\"version\":\"3\"},\"limitations\":[],\"resources\":[", fixture.status);
    }
    if (valid && strcmp(fixture.status, "planned") != 0)
    {
        char text[1024];
        snprintf(text, sizeof(text), "3\tnightly\t%s\n", build_work_scenarios[fixture.scenario]);
        valid = build_work_test_resource(manifest, directory, "scenario-tsv", text, &comma);
        snprintf(text, sizeof(text), "cpus\t2,3\njobs\t2\nbudget_s\t480\norder\tbase-first\ncache\t%s\nconfiguration\tRelease\narchitecture\tznver5\nlinker\tlld\n", cache);
        valid = valid && build_work_test_resource(manifest, directory, "block-tsv", text, &comma) &&
                build_work_test_resource(manifest, directory, "locked-block-usage-tsv", "exit\twall_s\tuser_s\tsystem_s\tmax_process_rss_kib\n0\t50.000000000\t40.000000\t0.000000\t2048\n", &comma);
        snprintf(text, sizeof(text), "wall_s\t%s\nbudget_s\t480\nscope\t%s\nexcludes\tfinal manifest refresh, lock wait and caller cleanup\n", fixture.mutation == BUILD_WORK_TEST_BUDGET ? "481.01" : "50.10", fixture.mutation == BUILD_WORK_TEST_LOCK_SCOPE ? "entire lock hold" : "harness entry through first final evidence seal");
        valid = valid && build_work_test_resource(manifest, directory, "lock-occupation-tsv", text, &comma);
        const char* const shared[] = { "harness-txt", "toolchain-txt", "host-before-txt", "host-after-txt", "lock-owner-txt" };
        for (size_t i = 0; valid && i < sizeof(shared) / sizeof(*shared); ++i)
        {
            valid = build_work_test_resource(manifest, directory, shared[i], "synthetic identity receipt\n", &comma);
        }
        valid = valid && build_work_test_side(manifest, directory, 0, fixture, &comma);
        if (valid && fixture.mutation != BUILD_WORK_TEST_MISSING_CANDIDATE)
        {
            valid = build_work_test_side(manifest, directory, 1, fixture, &comma);
        }
    }
    if (manifest != NULL)
    {
        fprintf(manifest, "],\"extensions\":{\"build_work\":{\"version\":%u,\"scenario\":\"%s\",\"profile\":\"nightly\",\"base\":\"%040x\",\"candidate\":\"%040x\",\"base_tree\":\"%040x\",\"candidate_tree\":\"%040x\",\"cpus\":\"%s\",\"jobs\":2,\"budget_s\":480,\"order\":\"base-first\",\"cache\":\"%s\",\"configuration\":\"Release\",\"architecture\":\"znver5\",\"linker\":\"lld\"}}}\n",
                fixture.mutation == BUILD_WORK_TEST_VERSION ? 2u : 3u, build_work_scenarios[fixture.scenario], 1, 2, 3, 4,
                fixture.mutation == BUILD_WORK_TEST_CPUS ? "2,2" : "2,3", fixture.mutation == BUILD_WORK_TEST_CACHE ? "warm-ccache" : cache);
        valid = fclose(manifest) == 0 && valid;
    }
    if (valid && fixture.mutation == BUILD_WORK_TEST_CORRUPT)
    {
        char path[512];
        snprintf(path, sizeof(path), "%s/candidate-measured-usage-tsv", directory);
        FILE* file = fopen(path, "a");
        valid = file != NULL;
        if (valid)
        {
            valid = fputs("unsealed\n", file) >= 0;
            valid = fclose(file) == 0 && valid;
        }
    }
    return valid;
}

static void build_work_test_report(const char* manifest, BuildWorkStatus expected, double delta)
{
    char* text = NULL;
    size_t length = 0;
    FILE* file = open_memstream(&text, &length);
    BuildWorkReport report = { 0 };
    bool valid = file != NULL;
    if (valid)
    {
        build_work_report(file, manifest, &report);
        valid = fclose(file) == 0;
    }
    PerfJson json = { 0 };
    valid = valid && perf_json_parse(&json, (PerfBytes){ .data = (const unsigned char*)text, .size = length });
    perf_expect(valid && report.status == expected, "build-work semantic status and valid JSON");
    perf_expect(valid && perf_json_is(&json, perf_json_find(&json, 0, "promotable"), "false"), "a build-work block never promotes a baseline");
    if (valid && expected == BUILD_WORK_COMPLETE)
    {
        const uint32_t effects = perf_json_find(&json, 0, "effects");
        const uint32_t wall = perf_json_find(&json, effects, "wall_s");
        char number[64];
        snprintf(number, sizeof(number), "%.12g", delta);
        perf_expect(perf_json_is(&json, perf_json_find(&json, wall, "delta"), number), "signed candidate-minus-base effect");
        perf_expect(perf_json_is(&json, perf_json_find(&json, 0, "verdict"), "inconclusive"), "gains and regressions are descriptive without calibration");
        const uint32_t system = perf_json_find(&json, effects, "system_s");
        perf_expect(perf_json_is(&json, perf_json_find(&json, system, "delta_percent"), "null"), "zero base has no invented percentage effect");
        const uint32_t outputs = perf_json_find(&json, 0, "outputs");
        const uint32_t candidate = perf_json_find(&json, outputs, "candidate");
        perf_expect(perf_json_count(&json, perf_json_find(&json, candidate, "rebuilt_objects")) == report.sides[1].object_count, "full rebuilt object identities survive the report");
    }
    else if (valid)
    {
        perf_expect(perf_json_is(&json, perf_json_find(&json, 0, "effects"), "null"), "invalid or unmeasured coverage has no timing effect");
    }
    perf_json_free(&json);
    perf_dataset_free(&report.dataset);
    free(text);
}

static bool build_work_self_test(void)
{
    char directory[] = "/tmp/buster-build-work-XXXXXX";
    bool valid = mkdtemp(directory) != NULL;
    char manifest[512];
    snprintf(manifest, sizeof(manifest), "%s/manifest.bmf.json", directory);
    BuildWorkFixture fixture =
    {
        .status = "complete",
        .scenario = 2,
        .base_wall = 10,
        .candidate_wall = 8
    };
    for (size_t scenario = 0; valid && scenario < 9; ++scenario)
    {
        fixture.scenario = scenario;
        valid = build_work_test_fixture(directory, manifest, fixture);
        build_work_test_report(manifest, BUILD_WORK_COMPLETE, -2);
    }
    fixture.scenario = 0;
    fixture.warm_cache = true;
    valid = valid && build_work_test_fixture(directory, manifest, fixture);
    build_work_test_report(manifest, BUILD_WORK_COMPLETE, -2);
    fixture.warm_cache = false;
    fixture.scenario = 2;
    for (size_t i = 0; valid && i < 3; ++i)
    {
        fixture.candidate_wall = i == 0 ? 10 : i == 1 ? 12 : 0;
        fixture.base_wall = i == 2 ? 0 : 10;
        valid = build_work_test_fixture(directory, manifest, fixture);
        build_work_test_report(manifest, BUILD_WORK_COMPLETE, fixture.candidate_wall - fixture.base_wall);
    }
    for (BuildWorkMutation mutation = BUILD_WORK_TEST_CORRUPT; valid && mutation <= BUILD_WORK_TEST_NONINCREASING_CACHE; ++mutation)
    {
        fixture.mutation = mutation;
        fixture.warm_cache = mutation == BUILD_WORK_TEST_NO_CACHE_HIT || mutation == BUILD_WORK_TEST_NONINCREASING_CACHE;
        fixture.scenario = fixture.warm_cache ? 0 : 2;
        valid = build_work_test_fixture(directory, manifest, fixture);
        build_work_test_report(manifest, BUILD_WORK_INVALID, 0);
    }
    fixture.mutation = BUILD_WORK_TEST_NONE;
    fixture.warm_cache = false;
    fixture.scenario = 2;
    fixture.status = "partial";
    valid = valid && build_work_test_fixture(directory, manifest, fixture);
    build_work_test_report(manifest, BUILD_WORK_INVALID, 0);
    fixture.status = "planned";
    valid = valid && build_work_test_fixture(directory, manifest, fixture);
    build_work_test_report(manifest, BUILD_WORK_PLANNED, 0);
    perf_expect(valid, "write original build-work fixtures");
    // The test owns this one temporary directory; enumerate its flat resources.
    if (valid)
    {
        DIR* entries = opendir(directory);
        struct dirent* entry;
        while (entries != NULL && (entry = readdir(entries)) != NULL)
        {
            if (strcmp(entry->d_name, ".") != 0 && strcmp(entry->d_name, "..") != 0)
            {
                char path[512];
                const int length = snprintf(path, sizeof(path), "%s/%s", directory, entry->d_name);
                if (length > 0 && (size_t)length < sizeof(path))
                {
                    unlink(path);
                }
            }
        }
        if (entries != NULL)
        {
            closedir(entries);
        }
        rmdir(directory);
    }
    printf("{\"build_work\":true,\"checks\":%u,\"failures\":%u}\n", perf_checks, perf_failures);
    return valid && perf_failures == 0;
}
