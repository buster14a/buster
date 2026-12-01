/* Offline reader for the versioned stage 1 build receipts (#2040).
 * BMF verifies every resource before this reader checks the build controls.
 * A complete pair is descriptive: no timing calibration or promotion occurs.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 */
#include <inttypes.h>
#include <math.h>
#include <dirent.h>
#define main buster_manifest_cli
#include "main.c"
#undef main

enum
{
    BUILD_WORK_EDGES,
    BUILD_WORK_INVOCATIONS,
    BUILD_WORK_COMPILES,
    BUILD_WORK_COMPILE_LINKS,
    BUILD_WORK_LINKS,
    BUILD_WORK_POST_LINKS,
    BUILD_WORK_BAKES,
    BUILD_WORK_DIRTY,
    BUILD_WORK_COUNTS,
    BUILD_WORK_PATH_LIMIT = 16384
};

static const char* const build_work_counts[] =
{
    "edges",
    "compiler_invocations",
    "compiles",
    "compile_and_links",
    "links",
    "post_links",
    "bakes",
    "dirty_reasons"
};

static const char* const build_work_outputs[] =
{
    "compile_output",
    "compile_and_link_output",
    "link_output"
};

static const char* const build_work_scenarios[] =
{
    "clean-unity",
    "no-op",
    "leaf",
    "shared-header",
    "checker-private",
    "checker-shared",
    "generated-input",
    "build-option",
    "link-input"
};

typedef enum BuildWorkStatus BuildWorkStatus;
enum BuildWorkStatus
{
    BUILD_WORK_INVALID,
    BUILD_WORK_PLANNED,
    BUILD_WORK_COMPLETE
};

typedef struct BuildWorkUsage BuildWorkUsage;
struct BuildWorkUsage
{
    double seconds[3];
    uint64_t rss;
};

typedef struct BuildWorkCommands BuildWorkCommands;
struct BuildWorkCommands
{
    uint64_t counts[BUILD_WORK_COUNTS];
    PerfBytes rows;
};

typedef struct BuildWorkSide BuildWorkSide;
struct BuildWorkSide
{
    BuildWorkUsage usage;
    BuildWorkCommands commands;
    uint64_t dirty_reasons;
    uint64_t cache_hits;
    PerfBytes objects;
    size_t object_count;
    PerfBytes products[4];
};

typedef struct BuildWorkReport BuildWorkReport;
struct BuildWorkReport
{
    PerfDataset dataset;
    uint32_t identity;
    BuildWorkStatus status;
    const char* reason;
    size_t scenario;
    uint64_t jobs;
    uint64_t budget;
    bool warm_cache;
    bool identified;
    BuildWorkUsage locked;
    double occupation;
    BuildWorkSide sides[2];
};

static bool build_work_line(PerfBytes* remaining, PerfBytes* line)
{
    const unsigned char* end = remaining->size == 0 ? NULL : memchr(remaining->data, '\n', remaining->size);
    bool valid = end != NULL;
    if (valid)
    {
        line->data = remaining->data;
        line->size = (size_t)(end - remaining->data);
        remaining->data = end + 1;
        remaining->size -= line->size + 1;
    }
    return valid;
}

static bool build_work_fields(PerfBytes line, PerfBytes* fields, size_t count)
{
    bool valid = count > 0;
    for (size_t i = 0; valid && i < count; ++i)
    {
        const unsigned char* tab = memchr(line.data, '\t', line.size);
        valid = i + 1 == count ? tab == NULL : tab != NULL;
        if (valid)
        {
            fields[i].data = line.data;
            fields[i].size = tab == NULL ? line.size : (size_t)(tab - line.data);
            line.data += fields[i].size + (tab != NULL);
            line.size -= fields[i].size + (tab != NULL);
        }
    }
    return valid;
}

static bool build_work_hex(PerfBytes bytes, size_t length)
{
    bool valid = bytes.size == length;
    bool nonzero = false;
    for (size_t i = 0; valid && i < length; ++i)
    {
        const unsigned char byte = bytes.data[i];
        valid = (byte >= '0' && byte <= '9') || (byte >= 'a' && byte <= 'f');
        nonzero = nonzero || byte != '0';
    }
    return valid && nonzero;
}

static PerfBytes build_work_field(const PerfJson* json, uint32_t object, const char* name)
{
    return perf_json_text(json, perf_json_find(json, object, name));
}

static bool build_work_string(const PerfJson* json, uint32_t object, const char* name)
{
    const uint32_t node = perf_json_find(json, object, name);
    return node < json->node_count && json->nodes[node].kind == PERF_JSON_STRING;
}

static bool build_work_number(const PerfJson* json, uint32_t object, const char* name, uint64_t maximum, uint64_t* value)
{
    const uint32_t node = perf_json_find(json, object, name);
    return node < json->node_count && json->nodes[node].kind == PERF_JSON_NUMBER &&
           perf_uint64(perf_json_text(json, node), value) && *value > 0 && *value <= maximum;
}

static bool build_work_identity(BuildWorkReport* report)
{
    const PerfJson* json = &report->dataset.document;
    report->identity = perf_json_find(json, perf_json_find(json, 0, "extensions"), "build_work");
    const uint32_t id = report->identity;
    uint64_t version = 0;
    const uint32_t producer = perf_json_find(json, 0, "producer");
    bool valid = perf_json_is(json, perf_json_find(json, producer, "name"), "build-scenarios") &&
                 perf_json_is(json, perf_json_find(json, producer, "version"), "2") &&
                 build_work_number(json, id, "version", 2, &version) && version == 2 &&
                 build_work_number(json, id, "jobs", 99, &report->jobs) &&
                 build_work_number(json, id, "budget_s", 540, &report->budget);
    const char* const strings[] =
    {
        "scenario", "profile", "base", "candidate", "base_tree", "candidate_tree", "cpus",
        "order", "cache", "configuration", "architecture", "linker"
    };
    for (size_t i = 0; valid && i < sizeof(strings) / sizeof(*strings); ++i)
    {
        valid = build_work_string(json, id, strings[i]);
    }
    const char* const sources[] = { "base", "candidate", "base_tree", "candidate_tree" };
    for (size_t i = 0; valid && i < sizeof(sources) / sizeof(*sources); ++i)
    {
        valid = build_work_hex(build_work_field(json, id, sources[i]), 40);
    }
    report->scenario = 0;
    while (report->scenario < sizeof(build_work_scenarios) / sizeof(*build_work_scenarios) &&
           !perf_bytes_equal(build_work_field(json, id, "scenario"), perf_literal(build_work_scenarios[report->scenario])))
    {
        ++report->scenario;
    }
    const bool author = perf_json_is(json, perf_json_find(json, id, "profile"), "author");
    const bool nightly = perf_json_is(json, perf_json_find(json, id, "profile"), "nightly");
    const bool author_case = report->scenario == 0 || report->scenario == 1 || report->scenario == 2 || report->scenario == 4;
    report->warm_cache = perf_json_is(json, perf_json_find(json, id, "cache"), "warm-ccache");
    valid = valid && report->scenario < sizeof(build_work_scenarios) / sizeof(*build_work_scenarios) &&
            (nightly || (author && author_case)) &&
            (perf_json_is(json, perf_json_find(json, id, "cache"), "disabled") || (report->warm_cache && report->scenario == 0)) &&
            (perf_json_is(json, perf_json_find(json, id, "order"), "base-first") || perf_json_is(json, perf_json_find(json, id, "order"), "candidate-first")) &&
            perf_json_is(json, perf_json_find(json, id, "configuration"), "Release") &&
            perf_json_is(json, perf_json_find(json, id, "architecture"), "znver5") &&
            perf_json_is(json, perf_json_find(json, id, "linker"), "lld");
    PerfBytes cpus = build_work_field(json, id, "cpus");
    uint64_t allocation[99];
    size_t count = 0;
    while (valid && cpus.size > 0)
    {
        const unsigned char* comma = memchr(cpus.data, ',', cpus.size);
        PerfBytes cpu = { .data = cpus.data, .size = comma == NULL ? cpus.size : (size_t)(comma - cpus.data) };
        valid = count < report->jobs && perf_uint64(cpu, &allocation[count]) && allocation[count] <= UINT32_MAX;
        for (size_t i = 0; valid && i < count; ++i)
        {
            valid = allocation[i] != allocation[count];
        }
        if (valid)
        {
            ++count;
            cpus.data += cpu.size + (comma != NULL);
            cpus.size -= cpu.size + (comma != NULL);
            valid = comma == NULL || cpus.size > 0;
        }
    }
    return valid && count == report->jobs;
}

static PerfResource* build_work_resource(BuildWorkReport* report, const char* name)
{
    PerfResource* resource = perf_resource_find(&report->dataset, perf_literal(name));
    const PerfJson* json = &report->dataset.document;
    if (resource != NULL && !perf_json_is(json, perf_json_find(json, resource->definition, "format"), "build-scenarios-v2"))
    {
        resource = NULL;
    }
    return resource;
}

static bool build_work_bytes(BuildWorkReport* report, const char* side, const char* suffix, PerfBytes* bytes)
{
    char name[128];
    const int length = snprintf(name, sizeof(name), "%s%s%s", side, side[0] == 0 ? "" : "-", suffix);
    PerfResource* resource = length > 0 && (size_t)length < sizeof(name) ? build_work_resource(report, name) : NULL;
    if (resource != NULL)
    {
        *bytes = perf_buffer_bytes(&resource->bytes);
    }
    return resource != NULL;
}

static bool build_work_decimal(PerfBytes bytes, double* number)
{
    char text[64];
    bool valid = bytes.size < sizeof(text) && perf_number_syntax(bytes, true) && bytes.data[0] != '-';
    if (valid)
    {
        memcpy(text, bytes.data, bytes.size);
        text[bytes.size] = 0;
        errno = 0;
        char* end;
        *number = strtod(text, &end);
        valid = errno == 0 && *end == 0 && isfinite(*number) && *number >= 0 && *number <= 1e12;
    }
    return valid;
}

static bool build_work_usage(PerfBytes bytes, BuildWorkUsage* usage)
{
    PerfBytes line;
    PerfBytes fields[5];
    bool valid = build_work_line(&bytes, &line) &&
                 perf_bytes_equal(line, perf_literal("exit\twall_s\tuser_s\tsystem_s\tmax_process_rss_kib")) &&
                 build_work_line(&bytes, &line) && bytes.size == 0 && build_work_fields(line, fields, 5) &&
                 perf_bytes_equal(fields[0], perf_literal("0"));
    for (size_t i = 0; valid && i < 3; ++i)
    {
        valid = build_work_decimal(fields[i + 1], &usage->seconds[i]);
    }
    return valid && perf_uint64(fields[4], &usage->rss) && usage->rss <= INT64_MAX;
}

static int build_work_path_order(const void* left, const void* right)
{
    const PerfBytes a = *(const PerfBytes*)left;
    const PerfBytes b = *(const PerfBytes*)right;
    const size_t size = a.size < b.size ? a.size : b.size;
    const int compared = memcmp(a.data, b.data, size);
    return compared != 0 ? compared : a.size < b.size ? -1 : a.size != b.size;
}

static bool build_work_path(PerfBytes path)
{
    bool valid = path.size > 0 && path.size <= 4096 && perf_utf8(path);
    for (size_t i = 0; valid && i < path.size; ++i)
    {
        valid = path.data[i] >= 32 && path.data[i] != 127;
    }
    return valid;
}

static bool build_work_commands(PerfBytes bytes, BuildWorkCommands* commands)
{
    commands->rows = bytes;
    PerfBytes* paths = calloc(BUILD_WORK_PATH_LIMIT, sizeof(*paths));
    size_t path_count = 0;
    uint64_t outputs[3] = { 0 };
    unsigned seen = 0;
    bool valid = paths != NULL;
    while (valid && bytes.size > 0)
    {
        PerfBytes line;
        PerfBytes fields[2];
        valid = build_work_line(&bytes, &line) && build_work_fields(line, fields, 2);
        size_t key = 0;
        while (valid && key < BUILD_WORK_COUNTS && !perf_bytes_equal(fields[0], perf_literal(build_work_counts[key])))
        {
            ++key;
        }
        if (valid && key < BUILD_WORK_COUNTS)
        {
            valid = (seen & (1u << key)) == 0 && perf_uint64(fields[1], &commands->counts[key]) && commands->counts[key] <= 1000000;
            seen |= 1u << key;
        }
        else if (valid)
        {
            key = 0;
            while (key < 3 && !perf_bytes_equal(fields[0], perf_literal(build_work_outputs[key])))
            {
                ++key;
            }
            valid = key < 3 && path_count < BUILD_WORK_PATH_LIMIT && build_work_path(fields[1]);
            if (valid)
            {
                paths[path_count++] = fields[1];
                ++outputs[key];
            }
        }
    }
    if (valid)
    {
        qsort(paths, path_count, sizeof(*paths), build_work_path_order);
        for (size_t i = 1; valid && i < path_count; ++i)
        {
            valid = !perf_bytes_equal(paths[i - 1], paths[i]);
        }
    }
    const uint64_t* counts = commands->counts;
    valid = valid && seen == (1u << BUILD_WORK_COUNTS) - 1 && outputs[0] == counts[BUILD_WORK_COMPILES] &&
            outputs[1] == counts[BUILD_WORK_COMPILE_LINKS] && outputs[2] == counts[BUILD_WORK_LINKS] &&
            counts[BUILD_WORK_INVOCATIONS] >= outputs[0] + outputs[1] + outputs[2] && counts[BUILD_WORK_BAKES] <= counts[BUILD_WORK_POST_LINKS];
    free(paths);
    return valid;
}

static bool build_work_noop(BuildWorkReport* report, const char* side, const char* name)
{
    PerfBytes bytes;
    BuildWorkCommands commands = { 0 };
    bool valid = build_work_bytes(report, side, name, &bytes) && build_work_commands(bytes, &commands);
    for (size_t i = 0; valid && i < BUILD_WORK_COUNTS; ++i)
    {
        valid = commands.counts[i] == 0;
    }
    return valid;
}

static bool build_work_objects(PerfBytes bytes, size_t* count)
{
    PerfBytes previous = { 0 };
    bool valid = true;
    *count = 0;
    while (valid && bytes.size > 0)
    {
        PerfBytes line;
        valid = build_work_line(&bytes, &line) && build_work_path(line) && line.size > 2 &&
                memcmp(line.data + line.size - 2, ".o", 2) == 0 &&
                (*count == 0 || build_work_path_order(&previous, &line) < 0) && *count < BUILD_WORK_PATH_LIMIT;
        if (valid)
        {
            previous = line;
            ++*count;
        }
    }
    return valid;
}

static bool build_work_products(PerfBytes bytes, BuildWorkReport* report, BuildWorkSide* side)
{
    const char* const keys[] = { "baseline", "measured", "clean_reference", "restored" };
    unsigned seen = 0;
    bool valid = true;
    while (valid && bytes.size > 0)
    {
        PerfBytes line;
        PerfBytes fields[2];
        valid = build_work_line(&bytes, &line) && build_work_fields(line, fields, 2);
        size_t key = 0;
        while (valid && key < 4 && !perf_bytes_equal(fields[0], perf_literal(keys[key])))
        {
            ++key;
        }
        valid = valid && key < 4 && (seen & (1u << key)) == 0;
        if (valid)
        {
            side->products[key] = fields[1];
            seen |= 1u << key;
        }
    }
    const bool reference = report->scenario > 1 || report->warm_cache;
    valid = valid && seen == 15 && build_work_hex(side->products[1], 64) && build_work_hex(side->products[3], 64) &&
            (report->scenario == 0 ? side->products[0].size == 0 && perf_bytes_equal(side->products[1], side->products[3]) :
             build_work_hex(side->products[0], 64) && perf_bytes_equal(side->products[0], side->products[3])) &&
            (reference ? build_work_hex(side->products[2], 64) && perf_bytes_equal(side->products[1], side->products[2]) : side->products[2].size == 0);
    if (valid && report->scenario == 1)
    {
        valid = perf_bytes_equal(side->products[0], side->products[1]);
    }
    if (valid && report->scenario > 1)
    {
        valid = !perf_bytes_equal(side->products[0], side->products[1]);
    }
    return valid;
}

static bool build_work_controls(PerfBytes bytes)
{
    const char* const keys[] = { "output_check", "product_test", "source_restoration" };
    unsigned seen = 0;
    bool valid = true;
    while (valid && bytes.size > 0)
    {
        PerfBytes line;
        PerfBytes fields[2];
        valid = build_work_line(&bytes, &line) && build_work_fields(line, fields, 2);
        size_t key = 0;
        while (valid && key < 3 && !perf_bytes_equal(fields[0], perf_literal(keys[key])))
        {
            ++key;
        }
        valid = valid && key < 3 && (seen & (1u << key)) == 0 && perf_bytes_equal(fields[1], perf_literal("passed"));
        if (valid)
        {
            seen |= 1u << key;
        }
    }
    return valid && seen == 7;
}

static bool build_work_cache_counts(PerfBytes bytes, uint64_t counts[2])
{
    const char* const names[] = { "direct_cache_hit", "preprocessed_cache_hit" };
    unsigned seen = 0;
    bool valid = true;
    while (valid && bytes.size > 0)
    {
        PerfBytes line;
        PerfBytes fields[2];
        valid = build_work_line(&bytes, &line) && build_work_fields(line, fields, 2);
        for (size_t i = 0; valid && i < 2; ++i)
        {
            if (perf_bytes_equal(fields[0], perf_literal(names[i])))
            {
                valid = (seen & (1u << i)) == 0 && perf_uint64(fields[1], &counts[i]) && counts[i] <= INT64_MAX;
                seen |= 1u << i;
            }
        }
    }
    return valid && seen == 3;
}

static bool build_work_occupation(PerfBytes bytes, BuildWorkReport* report)
{
    const char* const keys[] = { "wall_s", "budget_s", "scope", "excludes" };
    unsigned seen = 0;
    bool valid = true;
    while (valid && bytes.size > 0)
    {
        PerfBytes line;
        PerfBytes fields[2];
        valid = build_work_line(&bytes, &line) && build_work_fields(line, fields, 2);
        size_t key = 0;
        while (valid && key < 4 && !perf_bytes_equal(fields[0], perf_literal(keys[key])))
        {
            ++key;
        }
        valid = valid && key < 4 && (seen & (1u << key)) == 0;
        if (valid)
        {
            seen |= 1u << key;
            if (key == 0)
            {
                valid = build_work_decimal(fields[1], &report->occupation) && report->occupation <= (double)report->budget;
            }
            else if (key == 1)
            {
                uint64_t budget = 0;
                valid = perf_uint64(fields[1], &budget) && budget == report->budget;
            }
            else
            {
                valid = perf_bytes_equal(fields[1], perf_literal(key == 2 ? "harness entry through first final evidence seal" : "final manifest refresh, lock wait and caller cleanup"));
            }
        }
    }
    return valid && seen == 15;
}

static bool build_work_shared(BuildWorkReport* report)
{
    const PerfJson* json = &report->dataset.document;
    PerfBytes bytes;
    PerfBytes line;
    PerfBytes fields[3];
    bool valid = build_work_bytes(report, "", "scenario-tsv", &bytes) && build_work_line(&bytes, &line) && bytes.size == 0 &&
                 build_work_fields(line, fields, 3) && perf_bytes_equal(fields[0], perf_literal("2")) &&
                 perf_bytes_equal(fields[1], build_work_field(json, report->identity, "profile")) &&
                 perf_bytes_equal(fields[2], build_work_field(json, report->identity, "scenario"));
    const char* const keys[] = { "cpus", "jobs", "budget_s", "order", "cache", "configuration", "architecture", "linker" };
    unsigned seen = 0;
    valid = valid && build_work_bytes(report, "", "block-tsv", &bytes);
    while (valid && bytes.size > 0)
    {
        valid = build_work_line(&bytes, &line) && build_work_fields(line, fields, 2);
        size_t key = 0;
        while (valid && key < sizeof(keys) / sizeof(*keys) && !perf_bytes_equal(fields[0], perf_literal(keys[key])))
        {
            ++key;
        }
        valid = valid && key < sizeof(keys) / sizeof(*keys) && (seen & (1u << key)) == 0 &&
                perf_bytes_equal(fields[1], build_work_field(json, report->identity, keys[key]));
        if (valid)
        {
            seen |= 1u << key;
        }
    }
    valid = valid && seen == 255 && build_work_bytes(report, "", "locked-block-usage-tsv", &bytes) && build_work_usage(bytes, &report->locked) &&
            build_work_bytes(report, "", "lock-occupation-tsv", &bytes) && build_work_occupation(bytes, report) &&
            report->locked.seconds[0] <= report->occupation + 0.02;
    const char* const receipts[] = { "toolchain-txt", "harness-txt", "host-before-txt", "host-after-txt", "lock-owner-txt" };
    for (size_t i = 0; valid && i < sizeof(receipts) / sizeof(*receipts); ++i)
    {
        valid = build_work_bytes(report, "", receipts[i], &bytes) && bytes.size > 0;
    }
    return valid;
}

static bool build_work_side(BuildWorkReport* report, size_t index)
{
    const char* name = index == 0 ? "base" : "candidate";
    const char* tree = index == 0 ? "base_tree" : "candidate_tree";
    const PerfJson* json = &report->dataset.document;
    BuildWorkSide* side = &report->sides[index];
    BuildWorkCommands plan = { 0 };
    PerfBytes bytes;
    PerfBytes line;
    PerfBytes fields[2];
    bool valid = build_work_bytes(report, name, "source-tsv", &bytes) && build_work_line(&bytes, &line) && bytes.size == 0 &&
                 build_work_fields(line, fields, 2) && perf_bytes_equal(fields[0], build_work_field(json, report->identity, name)) &&
                 perf_bytes_equal(fields[1], build_work_field(json, report->identity, tree)) &&
                 build_work_bytes(report, name, "measured-usage-tsv", &bytes) && build_work_usage(bytes, &side->usage) &&
                 build_work_bytes(report, name, "measured-work-tsv", &bytes) && build_work_commands(bytes, &side->commands) &&
                 build_work_bytes(report, name, "plan-work-tsv", &bytes) && build_work_commands(bytes, &plan) &&
                 build_work_bytes(report, name, "rebuilt-objects-txt", &side->objects) && build_work_objects(side->objects, &side->object_count) &&
                 build_work_bytes(report, name, "product-tsv", &bytes) && build_work_products(bytes, report, side) &&
                 build_work_bytes(report, name, "controls-tsv", &bytes) && build_work_controls(bytes) &&
                 build_work_bytes(report, name, "complete", &bytes) && bytes.size == 0 &&
                 build_work_noop(report, name, "edited-no-op-work-tsv") && build_work_noop(report, name, "restored-no-op-work-tsv") &&
                 (report->scenario == 0 || build_work_noop(report, name, "baseline-no-op-work-tsv"));
    side->dirty_reasons = plan.counts[BUILD_WORK_DIRTY];
    if (valid && report->warm_cache)
    {
        uint64_t before[2];
        uint64_t after[2];
        valid = build_work_bytes(report, name, "cache-before-tsv", &bytes) && build_work_cache_counts(bytes, before) &&
                build_work_bytes(report, name, "cache-after-tsv", &bytes) && build_work_cache_counts(bytes, after) &&
                after[0] >= before[0] && after[1] >= before[1];
        if (valid)
        {
            side->cache_hits = after[0] - before[0] + after[1] - before[1];
            valid = side->cache_hits > 0;
        }
    }
    const uint64_t* counts = side->commands.counts;
    if (valid && report->scenario == 1)
    {
        valid = side->object_count == 0;
        for (size_t i = 0; valid && i < BUILD_WORK_COUNTS; ++i)
        {
            valid = counts[i] == 0;
        }
    }
    else if (valid && report->scenario == 7)
    {
        valid = counts[BUILD_WORK_INVOCATIONS] == 0 && counts[BUILD_WORK_LINKS] == 0 &&
                counts[BUILD_WORK_POST_LINKS] == 1 && counts[BUILD_WORK_BAKES] == 0 && side->object_count == 0;
    }
    else if (valid)
    {
        valid = counts[BUILD_WORK_LINKS] == 1 && counts[BUILD_WORK_POST_LINKS] == 1 && counts[BUILD_WORK_BAKES] == 1;
        if (report->scenario == 6 || report->scenario == 8)
        {
            valid = valid && counts[BUILD_WORK_INVOCATIONS] == 1 && counts[BUILD_WORK_COMPILES] == 0 &&
                    counts[BUILD_WORK_COMPILE_LINKS] == 0 && side->object_count == 0;
        }
        else
        {
            valid = valid && counts[BUILD_WORK_COMPILES] > 0 && side->object_count > 0;
        }
    }
    return valid;
}

static void build_work_json_value(FILE* output, const PerfJson* json, uint32_t node)
{
    if (node < json->node_count)
    {
        const PerfJsonNode value = json->nodes[node];
        fwrite(json->source.data + value.raw_offset, 1, value.raw_size, output);
    }
    else
    {
        fputs("null", output);
    }
}

static void build_work_json_string(FILE* output, PerfBytes text)
{
    // Paths were checked as UTF-8 before reporting. Stream their JSON spelling
    // without an allocation that could silently replace an identity with null.
    fputc('"', output);
    for (size_t i = 0; i < text.size; ++i)
    {
        const unsigned char byte = text.data[i];
        if (byte == '"' || byte == '\\')
        {
            fputc('\\', output);
            fputc(byte, output);
        }
        else if (byte < 32)
        {
            fprintf(output, "\\u%04x", byte);
        }
        else
        {
            fputc(byte, output);
        }
    }
    fputc('"', output);
}

static void build_work_json_paths(FILE* output, PerfBytes bytes, const char* key)
{
    bool comma = false;
    fputc('[', output);
    while (bytes.size > 0)
    {
        PerfBytes line;
        PerfBytes fields[2];
        bool valid = build_work_line(&bytes, &line);
        if (valid && key != NULL)
        {
            valid = build_work_fields(line, fields, 2) && perf_bytes_equal(fields[0], perf_literal(key));
            if (valid)
            {
                line = fields[1];
            }
        }
        if (valid)
        {
            if (comma)
            {
                fputc(',', output);
            }
            build_work_json_string(output, line);
            comma = true;
        }
    }
    fputc(']', output);
}

static void build_work_effect(FILE* output, const char* name, double base, double candidate, bool comma)
{
    fprintf(output, "%s\"%s\":{\"base\":%.12g,\"candidate\":%.12g,\"delta\":%.12g,\"delta_percent\":", comma ? "," : "", name, base, candidate, candidate - base);
    if (base > 0)
    {
        fprintf(output, "%.12g", 100 * (candidate / base - 1));
    }
    else
    {
        fputs("null", output);
    }
    fputc('}', output);
}

static void build_work_report(FILE* output, const char* manifest, BuildWorkReport* report)
{
    const bool loaded = perf_dataset_load(&report->dataset, manifest, "docs/performance/buster-manifest-v1.schema.json");
    if (!report->dataset.manifest_validated)
    {
        perf_json_free(&report->dataset.document);
    }
    const PerfJson* json = &report->dataset.document;
    report->status = BUILD_WORK_INVALID;
    report->reason = "invalid resource, unsupported build-work version, identity or control";
    report->identity = UINT32_MAX;
    report->identified = report->dataset.manifest_validated && build_work_identity(report);
    const bool planned = perf_json_is(json, perf_json_find(json, 0, "status"), "planned");
    if (loaded && report->identified && planned && report->dataset.resource_count == 0)
    {
        report->status = BUILD_WORK_PLANNED;
        report->reason = "no build observations";
    }
    else if (loaded && report->identified && perf_json_is(json, perf_json_find(json, 0, "status"), "complete") &&
             build_work_shared(report) && build_work_side(report, 0) && build_work_side(report, 1) &&
             report->sides[0].usage.seconds[0] + report->sides[1].usage.seconds[0] <= report->locked.seconds[0])
    {
        report->status = BUILD_WORK_COMPLETE;
        report->reason = "one complete base/candidate block; build timing calibration is not supplied";
    }
    const char* verdict = report->status == BUILD_WORK_COMPLETE ? "inconclusive" : report->status == BUILD_WORK_PLANNED ? "not_measured" : "invalid_incomplete";
    fprintf(output, "{\"format\":\"buster-build-work-report\",\"version\":1,\"verdict\":\"%s\",\"reason\":\"%s\",\"promotable\":false,\"independent_units\":%u,\"identity\":", verdict, report->reason, report->status == BUILD_WORK_COMPLETE ? 1u : 0u);
    build_work_json_value(output, json, report->identified ? report->identity : UINT32_MAX);
    fputs(",\"kind\":", output);
    build_work_json_value(output, json, perf_json_find(json, 0, "kind"));
    fputs(",\"dataset\":", output);
    build_work_json_value(output, json, perf_json_find(json, 0, "id"));
    char manifest_digest[65];
    fputs(",\"manifest_sha256\":", output);
    if (report->dataset.manifest_validated && perf_sha256(perf_buffer_bytes(&json->source), manifest_digest))
    {
        build_work_json_string(output, perf_literal(manifest_digest));
    }
    else
    {
        fputs("null", output);
    }
    fputs(",\"effects\":", output);
    if (report->status == BUILD_WORK_COMPLETE)
    {
        const BuildWorkSide* base = &report->sides[0];
        const BuildWorkSide* candidate = &report->sides[1];
        fputc('{', output);
        const char* const metrics[] = { "wall_s", "user_s", "system_s" };
        for (size_t i = 0; i < 3; ++i)
        {
            build_work_effect(output, metrics[i], base->usage.seconds[i], candidate->usage.seconds[i], i != 0);
        }
        build_work_effect(output, "total_cpu_s", base->usage.seconds[1] + base->usage.seconds[2], candidate->usage.seconds[1] + candidate->usage.seconds[2], true);
        fprintf(output, ",\"max_process_rss_kib\":{\"base\":%" PRIu64 ",\"candidate\":%" PRIu64 ",\"delta\":%" PRId64 "}", base->usage.rss, candidate->usage.rss, (int64_t)candidate->usage.rss - (int64_t)base->usage.rss);
        for (size_t i = 0; i < BUILD_WORK_COUNTS; ++i)
        {
            fprintf(output, ",\"%s\":{\"base\":%" PRIu64 ",\"candidate\":%" PRIu64 ",\"delta\":%" PRId64 "}", build_work_counts[i], base->commands.counts[i], candidate->commands.counts[i], (int64_t)candidate->commands.counts[i] - (int64_t)base->commands.counts[i]);
        }
        fprintf(output, ",\"plan_dirty_reasons\":{\"base\":%" PRIu64 ",\"candidate\":%" PRIu64 ",\"delta\":%" PRId64 "}", base->dirty_reasons, candidate->dirty_reasons, (int64_t)candidate->dirty_reasons - (int64_t)base->dirty_reasons);
        fputc('}', output);
        fprintf(output, ",\"lock_occupation\":{\"wall_s\":%.12g,\"budget_s\":%" PRIu64 ",\"scope\":\"harness entry through first final evidence seal\",\"excludes\":\"final manifest refresh, lock wait and caller cleanup\"},\"locked_worker\":{\"wall_s\":%.12g,\"user_s\":%.12g,\"system_s\":%.12g,\"max_process_rss_kib\":%" PRIu64 "},\"outputs\":{", report->occupation, report->budget, report->locked.seconds[0], report->locked.seconds[1], report->locked.seconds[2], report->locked.rss);
        for (size_t side = 0; side < 2; ++side)
        {
            fprintf(output, "%s\"%s\":{", side == 0 ? "" : ",", side == 0 ? "base" : "candidate");
            for (size_t kind = 0; kind < 3; ++kind)
            {
                fprintf(output, "%s\"%s\":", kind == 0 ? "" : ",", build_work_outputs[kind]);
                build_work_json_paths(output, report->sides[side].commands.rows, build_work_outputs[kind]);
            }
            fputs(",\"rebuilt_objects\":", output);
            build_work_json_paths(output, report->sides[side].objects, NULL);
            fputs(",\"executable_sha256\":", output);
            build_work_json_string(output, report->sides[side].products[1]);
            if (report->warm_cache)
            {
                fprintf(output, ",\"compiler_cache_hits\":%" PRIu64, report->sides[side].cache_hits);
            }
            fputc('}', output);
        }
        fputc('}', output);
    }
    else
    {
        fputs("null,\"outputs\":null", output);
    }
    fputs(",\"limitations\":[\"Deltas are candidate minus base; lower time and memory values cost less.\",\"One descriptive block is not a calibrated timing verdict.\",\"RSS is the largest individual process; kernel page-cache state is uncontrolled.\",\"Reported lock occupation is a lower bound on the caller's full lock hold; its exclusions are explicit.\"]}\n", output);
}

#include "build_work_test.c"

int main(int argc, char** argv)
{
    bool valid = false;
    if (argc == 2 && strcmp(argv[1], "--self-test") == 0)
    {
        valid = build_work_self_test();
    }
    else if ((argc == 3 || (argc == 5 && strcmp(argv[3], "--evidence-root") == 0)) && strcmp(argv[1], "report") == 0)
    {
        BuildWorkReport report = { 0 };
        report.dataset.evidence_root = argc == 5 ? argv[4] : NULL;
        build_work_report(stdout, argv[2], &report);
        valid = report.status != BUILD_WORK_INVALID && !ferror(stdout);
        perf_dataset_free(&report.dataset);
    }
    else
    {
        fputs("usage: build-work --self-test | build-work report MANIFEST [--evidence-root DIR]\n", stderr);
    }
    return valid ? 0 : 1;
}
