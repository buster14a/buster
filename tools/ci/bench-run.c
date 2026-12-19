// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Requested measurements reuse the trusted 9700x.yml recipes, selector vocabulary and time-runs protocol.
// `plan` extracts only the native measurement section, evaluating a deliberately small, fail-closed subset of
// Actions expressions. Scripts are always regenerated from the pinned controller checkout, never an artifact or
// the candidate. A group is one existing gate's complete recipes; each native job releases the host lock afterward.
// `report` accepts complete, zero-exit time-runs samples only. Whole-recipe wall time is descriptive, not a budget
// verdict or a claim about kernel throughput. This small CI reader is outside compiler execution paths.

#define main bench_changes_cli
#include "changes.c"
#undef main

#include <math.h>
#include <unistd.h>
#include "../../src/buster/compiler/profile_order.h"

#define BUSTER_BENCH_GROUPS 64u
#define BUSTER_BENCH_STEPS 128u
#define BUSTER_BENCH_ROUNDS 64u
#define BUSTER_BENCH_EXPRESSION_DEPTH 16u
#define BUSTER_BENCH_BLOCKS 8u

typedef struct BenchSelection BenchSelection;
struct BenchSelection
{
    ChangesResult selected;
    Text measure;
    bool full;
};

typedef struct BenchExpression BenchExpression;
struct BenchExpression
{
    Text text;
    size_t cursor;
    unsigned depth;
    const BenchSelection* selection;
    bool valid;
};

typedef struct BenchStep BenchStep;
struct BenchStep
{
    Text name;
    Text condition;
    Text script;
    Text environment;
    Text group;
    unsigned minutes;
    bool selected;
};

typedef struct BenchPlan BenchPlan;
struct BenchPlan
{
    BenchStep steps[BUSTER_BENCH_STEPS];
    Text groups[BUSTER_BENCH_GROUPS];
    uint32_t step_count;
    uint32_t group_count;
};

static Text bench_trim(Text text)
{
    while (text.length != 0 && strchr(" \t\r\n", text.data[0]) != NULL)
    {
        text.data += 1;
        text.length -= 1;
    }
    while (text.length != 0 && strchr(" \t\r\n", text.data[text.length - 1]) != NULL)
    {
        text.length -= 1;
    }
    return text;
}

static bool bench_identifier(Text name)
{
    bool valid = name.length != 0 && name.length <= 64;
    for (size_t i = 0; valid && i < name.length; i += 1)
    {
        const char c = name.data[i];
        valid = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_';
    }
    return valid;
}

static bool bench_gate(const BenchSelection* selection, Text name, bool* value)
{
    bool known = false;
    for (uint32_t i = 0; i < CHANGES_FIXED_COUNT; i += 1)
    {
        if (text_equal_c(name, changes_fixed_names[i]))
        {
            *value = selection->full || selection->selected.fixed[i];
            known = true;
        }
    }
    return known;
}

static bool bench_measure(Text measure)
{
    bool valid = text_equal_c(measure, "all") || text_equal_c(measure, ",");
    if (!valid && measure.length >= 3 && measure.data[0] == ',' && measure.data[measure.length - 1] == ',')
    {
        valid = true;
        bool seen[BUSTER_CHANGES_BENCHMARK_COUNT] = { 0 };
        size_t start = 1;
        for (size_t end = start; valid && end < measure.length; end += 1)
        {
            if (measure.data[end] == ',')
            {
                Text name = { .data = measure.data + start, .length = end - start };
                bool known = false;
                for (uint32_t i = 0; i < BUSTER_CHANGES_BENCHMARK_COUNT; i += 1)
                {
                    if (text_equal_c(name, changes_benchmarks[i].name))
                    {
                        known = !seen[i];
                        seen[i] = true;
                    }
                }
                valid = known;
                start = end + 1;
            }
        }
    }
    return valid;
}

static bool bench_selection(Text contents, bool full, BenchSelection* selection)
{
    *selection = (BenchSelection){ .full = full };
    size_t offset = 0;
    Text line;
    TextList keys = { 0 };
    bool valid = true;
    bool measure = false;
    while (valid && text_next_line(contents, &offset, &line))
    {
        const char* equal = memchr(line.data, '=', line.length);
        valid = equal != NULL && memchr(line.data, '\r', line.length) == NULL;
        if (valid)
        {
            Text key = { .data = line.data, .length = (size_t)(equal - line.data) };
            Text value = { .data = equal + 1, .length = line.length - key.length - 1 };
            valid = !list_contains(&keys, key);
            list_append(&keys, key);
            if (text_equal_c(key, "measure"))
            {
                valid = valid && bench_measure(value);
                selection->measure = value;
                measure = true;
            }
            else if (text_equal_c(key, "auxiliary"))
            {
                // Requests never start auxiliary correctness workflows. A PR selector's empty value is expected.
                valid = valid && text_equal_c(value, ",");
            }
            else
            {
                bool unused = false;
                valid = valid && (text_equal_c(key, "code") || bench_gate(selection, key, &unused));
                valid = valid && (text_equal_c(value, "true") || text_equal_c(value, "false"));
                if (valid && text_equal_c(value, "true"))
                {
                    changes_set_gate(&selection->selected, key);
                }
            }
        }
    }
    if (full)
    {
        selection->measure = text_c("all");
    }
    return valid && measure;
}

static bool bench_take(BenchExpression* expression, const char* word)
{
    while (expression->cursor < expression->text.length && expression->text.data[expression->cursor] == ' ')
    {
        expression->cursor += 1;
    }
    const size_t length = strlen(word);
    const bool match = length <= expression->text.length - expression->cursor &&
        (length == 0 || memcmp(expression->text.data + expression->cursor, word, length) == 0);
    expression->cursor += match ? length : 0;
    return match;
}

static Text bench_value(BenchExpression* expression)
{
    Text value = { 0 };
    if (bench_take(expression, "'"))
    {
        const size_t start = expression->cursor;
        while (expression->cursor < expression->text.length && expression->text.data[expression->cursor] != '\'')
        {
            expression->cursor += 1;
        }
        value = (Text){ .data = expression->text.data + start, .length = expression->cursor - start };
        expression->valid = expression->valid && bench_take(expression, "'");
    }
    else
    {
        const size_t start = expression->cursor;
        while (expression->cursor < expression->text.length)
        {
            const char c = expression->text.data[expression->cursor];
            if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '_'))
            {
                break;
            }
            expression->cursor += 1;
        }
        Text name = { .data = expression->text.data + start, .length = expression->cursor - start };
        if (text_equal_c(name, "env.MEASURE"))
        {
            value = expression->selection->measure;
        }
        else if (text_equal_c(name, "github.event.pull_request.base.sha"))
        {
            // Comparison is performed by the request worker. Never enable the workflow's PR-only extra campaign.
            value = text_c("");
        }
        else if (text_equal_c(name, "github.event_name"))
        {
            value = text_c(expression->selection->full ? "workflow_dispatch" : "bench_request");
        }
        else if (text_starts_with(name, "needs.changes.outputs."))
        {
            const size_t prefix = strlen("needs.changes.outputs.");
            Text gate = { .data = name.data + prefix, .length = name.length - prefix };
            bool selected = false;
            expression->valid = expression->valid && bench_gate(expression->selection, gate, &selected);
            value = text_c(selected ? "true" : "false");
        }
        else
        {
            expression->valid = false;
        }
    }
    return value;
}

static bool bench_or(BenchExpression* expression);

static bool bench_term(BenchExpression* expression)
{
    bool result = false;
    expression->depth += 1;
    expression->valid = expression->valid && expression->depth <= BUSTER_BENCH_EXPRESSION_DEPTH;
    if (expression->valid && bench_take(expression, "("))
    {
        result = bench_or(expression);
        expression->valid = expression->valid && bench_take(expression, ")");
    }
    else if (expression->valid && bench_take(expression, "contains("))
    {
        Text haystack = bench_value(expression);
        expression->valid = expression->valid && bench_take(expression, ",");
        Text needle = bench_value(expression);
        expression->valid = expression->valid && bench_take(expression, ")");
        for (size_t i = 0; !result && needle.length <= haystack.length && i <= haystack.length - needle.length; i += 1)
        {
            result = needle.length == 0 || memcmp(haystack.data + i, needle.data, needle.length) == 0;
        }
    }
    else if (expression->valid)
    {
        Text left = bench_value(expression);
        bool equal = bench_take(expression, "==");
        bool unequal = !equal && bench_take(expression, "!=");
        expression->valid = expression->valid && (equal || unequal);
        Text right = bench_value(expression);
        result = text_equal(left, right) != unequal;
    }
    expression->depth -= 1;
    return result;
}

static bool bench_and(BenchExpression* expression)
{
    bool result = bench_term(expression);
    while (expression->valid && bench_take(expression, "&&"))
    {
        const bool right = bench_term(expression);
        result = result && right;
    }
    return result;
}

static bool bench_or(BenchExpression* expression)
{
    bool result = bench_and(expression);
    while (expression->valid && bench_take(expression, "||"))
    {
        const bool right = bench_and(expression);
        result = result || right;
    }
    return result;
}

static bool bench_evaluate(Text condition, const BenchSelection* selection, bool* selected)
{
    condition = bench_trim(condition);
    if (text_starts_with(condition, "${{") && condition.length >= 5 &&
        memcmp(condition.data + condition.length - 2, "}}", 2) == 0)
    {
        condition.data += 3;
        condition.length -= 5;
        condition = bench_trim(condition);
    }
    BenchExpression expression = { .text = condition, .selection = selection, .valid = true };
    *selected = condition.length == 0 ? selection->full : bench_or(&expression);
    bench_take(&expression, "");
    return expression.valid && expression.cursor == condition.length;
}

static bool bench_environment(Text line, const BenchSelection* selection, Text* environment)
{
    line = bench_trim(line);
    const char* colon = memchr(line.data, ':', line.length);
    bool valid = colon != NULL;
    Text name = { 0 };
    Text value = { 0 };
    if (valid)
    {
        name = (Text){ .data = line.data, .length = (size_t)(colon - line.data) };
        value = bench_trim((Text){ .data = colon + 1, .length = line.length - name.length - 1 });
        valid = text_equal_c(name, "AB_ENABLED") || text_equal_c(name, "AB_BASE_SHA");
    }
    Text resolved = text_c("");
    if (valid && text_equal_c(name, "AB_BASE_SHA"))
    {
        valid = text_equal_c(value, "${{ github.event.pull_request.base.sha }}");
    }
    else if (valid)
    {
        bool selected = false;
        valid = bench_evaluate(value, selection, &selected);
        resolved = text_c(selected ? "true" : "false");
    }
    if (valid)
    {
        Text assignment = text_concat(text_c("export "), name);
        assignment = text_concat(assignment, text_c("='"));
        assignment = text_concat(assignment, resolved);
        assignment = text_concat(assignment, text_c("'\n"));
        *environment = text_concat(*environment, assignment);
    }
    return valid;
}

static bool bench_campaign_condition(Text condition, Text* recipe)
{
    // The nightly campaign supplies scheduling and receipts around these same recipes. Requested benchmarks
    // supply their own supervision: remove only the complete known envelope, leaving its original gate intact.
    static const char prefix[] = "${{ steps.campaign_begin.outputs.run == 'true' && matrix.block == '";
    static const char middle[] = "' && (";
    static const char suffix[] = ") }}";
    static const char* const blocks[] = {
        "machine",
        "object",
        "backend",
        "wavefront",
    };
    bool valid = text_starts_with(condition, prefix) && condition.length >= sizeof(prefix) + sizeof(middle) + sizeof(suffix) - 3;
    if (valid)
    {
        condition.data += sizeof(prefix) - 1;
        condition.length -= sizeof(prefix) - 1;
        const char* quote = memchr(condition.data, '\'', condition.length);
        valid = quote != NULL;
        if (valid)
        {
            Text block = { .data = condition.data, .length = (size_t)(quote - condition.data) };
            bool known = false;
            for (size_t i = 0; i < sizeof(blocks) / sizeof(blocks[0]); i += 1)
            {
                known = known || text_equal_c(block, blocks[i]);
            }
            condition.data += block.length;
            condition.length -= block.length;
            valid = known && text_starts_with(condition, middle) && condition.length >= sizeof(middle) + sizeof(suffix) - 2 &&
                memcmp(condition.data + condition.length - (sizeof(suffix) - 1), suffix, sizeof(suffix) - 1) == 0;
            if (valid)
            {
                condition.data += sizeof(middle) - 1;
                condition.length -= sizeof(middle) + sizeof(suffix) - 2;
                valid = bench_trim(condition).length != 0;
                *recipe = text_equal_c(condition, "true") ? text_c("") : condition;
            }
        }
    }
    return valid;
}

static bool bench_step_parse(const ChangesStep* source, const BenchSelection* selection, BenchStep* step)
{
    *step = (BenchStep){ .name = source->name, .minutes = 6 };
    bool valid = true;
    bool saw_run = false;
    bool saw_if = false;
    bool campaign_shell = false;
    Text campaign_id = { 0 };
    Text campaign_case = { 0 };
    bool block = false;
    bool environment = false;
    size_t offset = 0;
    Text line;
    while (valid && text_next_line(source->body, &offset, &line))
    {
        const size_t indent = changes_indent(line);
        const bool blank = indent == line.length;
        if (block && (blank || indent >= 10))
        {
            Text script_line = blank ? text_c("") : (Text){ .data = line.data + 10, .length = line.length - 10 };
            step->script = text_concat(step->script, text_concat(script_line, text_c("\n")));
        }
        else if (environment && !blank && indent == 10)
        {
            Text key = bench_trim(line);
            static const char prefix[] = "BUSTER_CAMPAIGN_CASE: ";
            if (text_starts_with(key, prefix))
            {
                valid = campaign_case.length == 0;
                campaign_case = (Text){ .data = key.data + sizeof(prefix) - 1, .length = key.length - (sizeof(prefix) - 1) };
            }
            else
            {
                valid = bench_environment(line, selection, &step->environment);
            }
        }
        else
        {
            block = false;
            environment = false;
            Text key = bench_trim(line);
            if (blank || text_starts_with(key, "#") || text_starts_with(key, "- name:"))
            {
                // Comments and step titles never contribute executable text.
            }
            else if (indent != 8)
            {
                valid = false;
            }
            else if (text_starts_with(key, "if:"))
            {
                valid = !saw_if;
                saw_if = true;
                step->condition = bench_trim((Text){ .data = key.data + 3, .length = key.length - 3 });
            }
            else if (text_equal_c(key, "env:"))
            {
                environment = true;
            }
            else if (text_starts_with(key, "id:"))
            {
                valid = campaign_id.length == 0;
                campaign_id = bench_trim((Text){ .data = key.data + 3, .length = key.length - 3 });
                valid = valid && campaign_id.length == 4 && campaign_id.data[0] == 'c' && !text_equal_c(campaign_id, "c000");
                for (size_t i = 1; valid && i < campaign_id.length; i += 1)
                {
                    valid = campaign_id.data[i] >= '0' && campaign_id.data[i] <= '9';
                }
            }
            else if (text_equal_c(key, "shell: campaign-step {0}"))
            {
                valid = !campaign_shell;
                campaign_shell = true;
            }
            else if (text_starts_with(key, "timeout-minutes:"))
            {
                Text value = bench_trim((Text){ .data = key.data + 16, .length = key.length - 16 });
                valid = value.length == 1 && value.data[0] >= '1' && value.data[0] <= '6';
                step->minutes = valid ? (unsigned)(value.data[0] - '0') : 6;
            }
            else if (text_starts_with(key, "run:"))
            {
                valid = !saw_run;
                saw_run = true;
                Text value = bench_trim((Text){ .data = key.data + 4, .length = key.length - 4 });
                block = text_equal_c(value, "|");
                if (!block)
                {
                    valid = valid && value.length != 0 && value.data[0] != '>' && value.data[0] != '|' &&
                        value.data[0] != '\'' && value.data[0] != '"';
                    step->script = text_concat(value, text_c("\n"));
                }
            }
            else
            {
                valid = false;
            }
        }
    }
    valid = valid && saw_run && step->script.length != 0;
    for (size_t i = 0; valid && i + 2 < step->script.length; i += 1)
    {
        valid = memcmp(step->script.data + i, "${{", 3) != 0;
    }
    if (valid && (campaign_shell || campaign_id.length != 0 || campaign_case.length != 0))
    {
        valid = campaign_shell && campaign_id.length != 0 && text_equal(campaign_id, campaign_case) &&
            bench_campaign_condition(step->condition, &step->condition);
    }
    valid = valid && bench_evaluate(step->condition, selection, &step->selected);
    return valid;
}

static Text bench_group(const BenchStep* step)
{
    TextList names = { 0 };
    changes_scan_names(step->condition, "contains(env.MEASURE, ',", true, ",')", &names);
    if (names.count == 0)
    {
        changes_scan_names(step->condition, "needs.changes.outputs.", false, "", &names);
    }
    Text result = names.count != 0 ? names.items[0] : text_c("full-extra");
    return result;
}

static bool bench_plan(Text workflow, const BenchSelection* selection, BenchPlan* plan)
{
    *plan = (BenchPlan){ 0 };
    const ChangesSteps steps = changes_split_steps(workflow);
    bool inside = false;
    bool ended = false;
    bool valid = true;
    for (uint32_t i = 0; valid && i < steps.count; i += 1)
    {
        const ChangesStep* source = &steps.items[i];
        // The block's cases: every step after its campaign begins, up to its seal.
        if (text_equal_c(source->name, "Seal-the-block-or-retain-its-incomplete-outcome"))
        {
            ended = inside;
            inside = false;
        }
        if (inside)
        {
            valid = plan->step_count < BUSTER_BENCH_STEPS;
            if (valid)
            {
                BenchStep* step = &plan->steps[plan->step_count];
                valid = bench_step_parse(source, selection, step);
                if (!valid)
                {
                    fprintf(stderr, "bench-run: unsupported native recipe: %.*s\n", (int)source->name.length, source->name.data);
                }
                step->group = bench_group(step);
                if (valid && text_equal_c(step->group, "full-extra") && !selection->full)
                {
                    // A case that no gate selects belongs only to comprehensive requests.
                    step->selected = false;
                }
                valid = valid && bench_identifier(step->group);
                bool known = false;
                for (uint32_t g = 0; g < plan->group_count; g += 1)
                {
                    known = known || text_equal(plan->groups[g], step->group);
                }
                if (valid && step->selected && !known)
                {
                    valid = plan->group_count < BUSTER_BENCH_GROUPS;
                    if (valid)
                    {
                        plan->groups[plan->group_count] = step->group;
                        plan->group_count += 1;
                    }
                }
                plan->step_count += valid ? 1 : 0;
            }
        }
        inside = inside || text_equal_c(source->name, "Verify-the-prepared-tree-and-begin-only-an-incomplete-block");
    }
    return valid && ended && plan->step_count != 0;
}

static bool bench_plan_write(const BenchPlan* plan, const BenchSelection* selection, const char* directory)
{
    bool valid = mkdir(directory, 0700) == 0;
    const char* index_path = path_join(directory, text_c("plan.tsv"));
    FILE* index = valid ? fopen(index_path, "wx") : NULL;
    valid = valid && index != NULL;
    // At most eight jobs, each a complete set of existing recipes. The conservative weights are recipe timeout
    // bounds, not claimed runtime estimates. The native job's independent wall bound covers preparation too.
    unsigned block_count = plan->group_count < BUSTER_BENCH_BLOCKS ? plan->group_count : BUSTER_BENCH_BLOCKS;
    unsigned assignment[BUSTER_BENCH_GROUPS] = { 0 };
    unsigned weights[BUSTER_BENCH_GROUPS] = { 0 };
    unsigned used[BUSTER_BENCH_BLOCKS] = { 0 };
    bool assigned[BUSTER_BENCH_GROUPS] = { 0 };
    for (uint32_t g = 0; g < plan->group_count; g += 1)
    {
        for (uint32_t s = 0; s < plan->step_count; s += 1)
        {
            const BenchStep* step = &plan->steps[s];
            weights[g] += step->selected && text_equal(step->group, plan->groups[g]) ? step->minutes : 0;
        }
    }
    for (uint32_t n = 0; n < plan->group_count; n += 1)
    {
        unsigned next = plan->group_count;
        for (uint32_t g = 0; g < plan->group_count; g += 1)
        {
            if (!assigned[g] && (next == plan->group_count || weights[g] > weights[next]))
            {
                next = g;
            }
        }
        unsigned block = 0;
        for (unsigned b = 1; b < block_count; b += 1)
        {
            block = used[b] < used[block] ? b : block;
        }
        assignment[next] = block;
        assigned[next] = true;
        used[block] += weights[next];
    }
    FILE* blocks = valid ? fopen(path_join(directory, text_c("blocks.tsv")), "wx") : NULL;
    valid = valid && blocks != NULL;
    for (uint32_t g = 0; valid && g < plan->group_count; g += 1)
    {
        fprintf(blocks, "block-%u\t%.*s\n", assignment[g], (int)plan->groups[g].length, plan->groups[g].data);
    }
    if (blocks != NULL)
    {
        valid = fclose(blocks) == 0 && valid;
    }
    for (uint32_t g = 0; valid && g < plan->group_count; g += 1)
    {
        Text group = plan->groups[g];
        const char* path = path_join(directory, text_concat(group, text_c(".sh")));
        FILE* file = fopen(path, "wx");
        valid = file != NULL;
        if (valid)
        {
            fputs("#!/usr/bin/env bash\nset -euo pipefail\n", file);
            fprintf(file, "export GITHUB_EVENT_NAME=%s\n", selection->full ? "workflow_dispatch" : "bench_request");
            for (uint32_t s = 0; s < plan->step_count; s += 1)
            {
                const BenchStep* step = &plan->steps[s];
                if (step->selected && text_equal(step->group, group))
                {
                    fprintf(index, "%.*s\t%.*s\n", (int)group.length, group.data, (int)step->name.length, step->name.data);
                    char name[64];
                    snprintf(name, sizeof(name), "step-%03u.sh", s);
                    FILE* recipe = fopen(path_join(directory, text_c(name)), "wx");
                    valid = recipe != NULL;
                    if (valid)
                    {
                        fprintf(recipe, "#!/usr/bin/env bash\nset -euo pipefail\nprintf '%%s\\n' '== %.*s'\n", (int)step->name.length, step->name.data);
                        if (step->environment.length != 0)
                        {
                            fwrite(step->environment.data, 1, step->environment.length, recipe);
                        }
                        fwrite(step->script.data, 1, step->script.length, recipe);
                        valid = fclose(recipe) == 0;
                        fprintf(file, "timeout --kill-after=5s %us bash \"${BENCH_PLAN_DIR:?}/%s\"\n", step->minutes * 60, name);
                    }
                }
            }
            valid = fclose(file) == 0 && valid;
        }
    }
    if (index != NULL)
    {
        valid = fclose(index) == 0 && valid;
    }
    if (valid)
    {
        fputs("{\"include\":[", stdout);
        for (uint32_t b = 0; b < block_count; b += 1)
        {
            fprintf(stdout, "%s{\"group\":\"block-%u\"}", b != 0 ? "," : "", b);
        }
        fputs("]}\n", stdout);
    }
    return valid;
}

static double bench_median(double* values, unsigned count)
{
    for (unsigned i = 1; i < count; i += 1)
    {
        const double value = values[i];
        unsigned j = i;
        while (j != 0 && values[j - 1] > value)
        {
            values[j] = values[j - 1];
            j -= 1;
        }
        values[j] = value;
    }
    return values[count / 2];
}

static bool bench_sample(Text line, const char* prefix, double* wall)
{
    static const char* const suffixes[] = {
        " ms wall, ",
        " ms user, ",
        " ms system, ",
        " KiB wait4 peak, ",
        " minor faults, ",
        " major, ",
        " user cycles, ",
        " instructions, status 0",
    };
    bool valid = text_starts_with(line, prefix);
    const char* cursor = text_terminated(line);
    cursor += valid ? strlen(prefix) : 0;
    for (unsigned field = 0; valid && field < sizeof(suffixes) / sizeof(suffixes[0]); field += 1)
    {
        char* end = NULL;
        errno = 0;
        valid = *cursor >= '0' && *cursor <= '9';
        if (field < 3)
        {
            double value = strtod(cursor, &end);
            valid = valid && errno == 0 && isfinite(value) && value >= 0 && (field != 0 || value > 0);
            if (field == 0)
            {
                *wall = value;
            }
        }
        else
        {
            strtoull(cursor, &end, 10);
            valid = valid && errno == 0;
        }
        valid = valid && end != cursor && strncmp(end, suffixes[field], strlen(suffixes[field])) == 0;
        cursor = valid ? end + strlen(suffixes[field]) : cursor;
    }
    return valid && *cursor == 0;
}

static bool bench_timing_report(Text text, bool compare, unsigned rounds, FILE* output)
{
    const unsigned roles = compare ? 3 : 1;
    static const char* const names[] = { "head", "main", "main-again" };
    double values[3][BUSTER_BENCH_ROUNDS] = { 0 };
    bool seen[3][BUSTER_BENCH_ROUNDS] = { 0 };
    unsigned count[3] = { 0 };
    bool complete = false;
    bool warm = false;
    unsigned samples = 0;
    bool valid = rounds != 0 && rounds <= BUSTER_BENCH_ROUNDS;
    size_t offset = 0;
    Text line;
    while (valid && text_next_line(text, &offset, &line))
    {
        if (text_starts_with(line, "run "))
        {
            double ms = 0;
            static const unsigned order[] = { 1, 0, 2 };
            const unsigned position = samples % roles;
            const unsigned round = samples / roles;
            const unsigned r = compare ? order[profile_ab_tree(round, position, roles)] : 0;
            char prefix[80];
            snprintf(prefix, sizeof(prefix), "run %u list 1%s%s: ", round + 1, compare ? " " : "", compare ? names[r] : "");
            valid = warm && !complete && round < rounds && bench_sample(line, prefix, &ms);
            if (valid)
            {
                valid = !seen[r][round];
                seen[r][round] = true;
                values[r][round] = ms;
                count[r] += 1;
                samples += 1;
            }
        }
        else if (text_starts_with(line, "warm-up "))
        {
            valid = false;
        }
        else if (text_starts_with(line, "bench-run:"))
        {
            // The observer appends a diagnostic for detected stray work or an incomplete process snapshot.
            valid = false;
        }
        else if (text_starts_with(line, "time-runs: completed warmups:"))
        {
            char expected[80];
            snprintf(expected, sizeof(expected), "time-runs: completed warmups: rounds=1 slots=%u", roles);
            valid = !warm && !complete && samples == 0 && text_equal_c(line, expected);
            warm = true;
        }
        else if (text_starts_with(line, "time-runs: done,"))
        {
            valid = warm && !complete && samples == rounds * roles && text_equal_c(line, "time-runs: done, 0 failed processes");
            complete = true;
        }
    }
    valid = valid && warm && complete;
    for (unsigned r = 0; r < roles; r += 1)
    {
        valid = valid && count[r] == rounds;
    }
    fprintf(output, "{\"status\":\"%s\",\"metric\":\"complete recipe wall time\",\"unit\":\"ms\",\"direction\":\"lower is better\",\"verdict\":\"%s\"",
        valid ? "complete" : "invalid_incomplete", valid ? "descriptive_only" : "invalid_incomplete");
    if (valid)
    {
        double medians[3] = { 0 };
        fputs(",\"values\":{", output);
        for (unsigned r = 0; r < roles; r += 1)
        {
            medians[r] = bench_median(values[r], rounds);
            fprintf(output, "%s\"%s\":{\"samples\":%u,\"median\":%.6f,\"min\":%.6f,\"max\":%.6f}", r != 0 ? "," : "", names[r],
                rounds, medians[r], values[r][0], values[r][rounds - 1]);
        }
        fputs("}", output);
        if (compare)
        {
            fprintf(output, ",\"delta_percent\":%.6f,\"control_delta_percent\":%.6f", (medians[0] / medians[1] - 1) * 100,
                (medians[2] / medians[1] - 1) * 100);
        }
    }
    fputs(",\"limitations\":[\"Includes recipe startup, validation, internal repetitions and external reference tools\","
        "\"One host and one build layout; repeated runs are not independent layouts\","
        "\"Host lock and process snapshots do not establish uncontaminated isolation; isolation remains unknown\","
        "\"The A/A difference is descriptive; this recipe has no calibrated stability threshold\","
        "\"Observed ranges are not confidence intervals; no calibrated regression budget is applied\"]}\n", output);
    return valid;
}

#define BUSTER_BENCH_WAVEFRONT_CASES 16u

typedef struct BenchWavefrontCase BenchWavefrontCase;
struct BenchWavefrontCase
{
    char name[65];
    bool summary;
    uint32_t rounds;
    uint32_t counts[3];
    uint64_t rounds_seen[3];
    double values[3][BUSTER_BENCH_ROUNDS];
};

static void bench_wavefront_case_stats(const BenchWavefrontCase* item, uint32_t arm, double stats[3], bool* valid)
{
    double sorted[BUSTER_BENCH_ROUNDS];
    const uint32_t count = item->counts[arm];
    for (uint32_t i = 0; i < count; i += 1)
    {
        sorted[i] = item->values[arm][i];
    }
    for (uint32_t i = 1; i < count; i += 1)
    {
        const double value = sorted[i];
        uint32_t j = i;
        while (j != 0 && sorted[j - 1] > value)
        {
            sorted[j] = sorted[j - 1];
            j -= 1;
        }
        sorted[j] = value;
    }
    *valid = count > 0 && sorted[0] > 0.0 && sorted[count - 1] >= sorted[0];
    if (*valid)
    {
        const double median = count % 2u == 1u ? sorted[count / 2u] : 0.5 * (sorted[count / 2u - 1u] + sorted[count / 2u]);
        stats[0] = sorted[0] * 1e-6;
        stats[1] = median * 1e-6;
        stats[2] = sorted[count - 1] * 1e-6;
        *valid = isfinite(stats[0]) && isfinite(stats[1]) && isfinite(stats[2]) && stats[0] <= stats[1] && stats[1] <= stats[2];
    }
}

static void bench_wavefront_state(FILE* output, const char* name, uint32_t samples, const double stats[3])
{
    fprintf(output, "\"%s\":{\"samples\":%u,\"median\":%.6f,\"min\":%.6f,\"max\":%.6f}", name, samples, stats[1], stats[0], stats[2]);
}

static bool bench_wavefront_report(Text text, bool compare, FILE* output)
{
    BenchWavefrontCase cases[BUSTER_BENCH_WAVEFRONT_CASES];
    memset(cases, 0, sizeof(cases));
    uint32_t case_count = 0;
    int current = -1;
    bool valid = true;
    size_t offset = 0;
    Text line;
    while (valid && text_next_line(text, &offset, &line))
    {
        if (text_starts_with(line, "wavefront-corpus "))
        {
            Text name = bench_trim((Text){ .data = line.data + strlen("wavefront-corpus "), .length = line.length - strlen("wavefront-corpus ") });
            valid = case_count < BUSTER_BENCH_WAVEFRONT_CASES && name.length > 0 && name.length < sizeof(cases[0].name) && bench_identifier(name);
            if (valid)
            {
                char buffer[sizeof(cases[0].name)];
                memcpy(buffer, name.data, name.length);
                buffer[name.length] = 0;
                for (uint32_t i = 0; i < case_count; i += 1)
                {
                    valid = valid && strcmp(cases[i].name, buffer) != 0;
                }
                if (valid)
                {
                    current = (int)case_count;
                    memcpy(cases[case_count].name, buffer, name.length + 1);
                    case_count += 1;
                }
            }
        }
        else if (text_starts_with(line, "bench-run:"))
        {
            valid = false;
        }
        else if (text_starts_with(line, "pair | "))
        {
            const char* value = text_terminated(line);
            unsigned rounds = 0;
            valid = current >= 0 && !cases[current].summary && sscanf(value, "pair | rounds=%u", &rounds) == 1 && rounds > 0 && rounds <= BUSTER_BENCH_ROUNDS;
            if (valid)
            {
                cases[current].summary = true;
                cases[current].rounds = rounds;
            }
        }
        else if (text_starts_with(line, "sample "))
        {
            const char* value = text_terminated(line);
            unsigned round = 0;
            char label[64];
            char previous[64];
            char state[16];
            unsigned long long wall_ns = 0;
            const int matched = sscanf(value, "sample round=%u slot=%*u label=%63s prev=%63s state=%15s wall_ns=%llu",
                &round, label, previous, state, &wall_ns);
            valid = current >= 0 && matched == 5 && round <= BUSTER_BENCH_ROUNDS && wall_ns > 0;
            if (valid)
            {
                const int arm = strcmp(label, "main") == 0 ? 0 : strcmp(label, "head") == 0 ? 1 : strcmp(label, "main-again") == 0 ? 2 : -1;
                valid = arm >= 0 && (compare || arm < 2) && (strcmp(state, "self") == 0 || strcmp(state, "other") == 0);
                if (valid && strcmp(state, "self") == 0 && round > 0u)
                {
                    const uint64_t bit = (uint64_t)1u << (round - 1u);
                    BenchWavefrontCase* item = &cases[current];
                    valid = item->counts[arm] < BUSTER_BENCH_ROUNDS && (item->rounds_seen[arm] & bit) == 0;
                    if (valid)
                    {
                        item->rounds_seen[arm] |= bit;
                        item->values[arm][item->counts[arm]] = (double)wall_ns;
                        item->counts[arm] += 1u;
                    }
                }
            }
        }
    }
    valid = valid && case_count > 0;
    for (uint32_t i = 0; i < case_count && valid; i += 1)
    {
        const BenchWavefrontCase* item = &cases[i];
        const uint32_t arms = compare ? 3u : 2u;
        valid = item->summary && item->rounds > 0 && item->rounds == cases[0].rounds;
        for (uint32_t arm = 0; arm < 3u && valid; arm += 1)
        {
            valid = arm < arms ? item->counts[arm] == item->rounds : item->counts[arm] == 0;
        }
    }
    double sum[3][3] = { { 0 } };
    if (valid)
    {
        for (uint32_t i = 0; i < case_count && valid; i += 1)
        {
            const uint32_t arms = compare ? 3u : 2u;
            for (uint32_t arm = 0; arm < arms && valid; arm += 1)
            {
                double stats[3];
                bool arm_valid = false;
                bench_wavefront_case_stats(&cases[i], arm, stats, &arm_valid);
                valid = arm_valid && isfinite(stats[0]) && isfinite(stats[1]) && isfinite(stats[2]);
                if (valid)
                {
                    sum[arm][0] += stats[0];
                    sum[arm][1] += stats[1];
                    sum[arm][2] += stats[2];
                }
            }
        }
    }
    if (valid)
    {
        for (uint32_t arm = 0; arm < (compare ? 3u : 2u) && valid; arm += 1)
        {
            valid = isfinite(sum[arm][0]) && isfinite(sum[arm][1]) && isfinite(sum[arm][2]) &&
                sum[arm][0] > 0.0 && sum[arm][0] <= sum[arm][1] && sum[arm][1] <= sum[arm][2];
        }
    }
    double delta = 0.0;
    double control = 0.0;
    if (valid && compare)
    {
        delta = (sum[1][1] / sum[0][1] - 1.0) * 100.0;
        control = (sum[2][1] / sum[0][1] - 1.0) * 100.0;
        valid = isfinite(delta) && isfinite(control);
    }
    if (valid)
    {
        fprintf(output, "{\"status\":\"complete\",\"metric\":\"wavefront paired compile time\",\"unit\":\"ms\","
            "\"direction\":\"lower is better\",\"verdict\":\"descriptive_only\",\"values\":{");
        bench_wavefront_state(output, "main", cases[0].rounds, sum[0]);
        fputs(",", output);
        bench_wavefront_state(output, "head", cases[0].rounds, sum[1]);
        if (compare)
        {
            fputs(",", output);
            bench_wavefront_state(output, "main-again", cases[0].rounds, sum[2]);
            fprintf(output, "},\"delta_percent\":%.6f,\"control_delta_percent\":%.6f", delta, control);
        }
        else
        {
            fputs("}", output);
        }
        fputs(",\"cases\":[", output);
        for (uint32_t i = 0; i < case_count; i += 1)
        {
            double stats[3];
            bool arm_valid = false;
            fprintf(output, "%s{\"name\":\"%s\",\"values\":{", i != 0 ? "," : "", cases[i].name);
            bench_wavefront_case_stats(&cases[i], 0, stats, &arm_valid);
            bench_wavefront_state(output, "main", cases[i].rounds, stats);
            bench_wavefront_case_stats(&cases[i], 1, stats, &arm_valid);
            fputs(",", output);
            bench_wavefront_state(output, "head", cases[i].rounds, stats);
            if (compare)
            {
                bench_wavefront_case_stats(&cases[i], 2, stats, &arm_valid);
                fputs(",", output);
                bench_wavefront_state(output, "main-again", cases[i].rounds, stats);
            }
            fputs("}}", output);
            (void)arm_valid;
        }
        fputs("],\"limitations\":[\"Each corpus runs as an interleaved wf_bench pair round; values are the sum of the"
            " corpora's after-itself medians in milliseconds\",\"Repeated processes share one build layout\","
            "\"Host lock and sibling checks do not establish uninterrupted isolation\","
            "\"The A/A difference is descriptive; no calibrated regression budget is applied\"]}\n", output);
    }
    if (!valid)
    {
        fputs("{\"status\":\"invalid_incomplete\",\"metric\":\"wavefront paired compile time\",\"unit\":\"ms\","
            "\"direction\":\"lower is better\",\"verdict\":\"invalid_incomplete\",\"limitations\":[\"Incomplete or malformed"
            " wavefront paired timing input\"]}\n", output);
    }
    return valid;
}

static bool bench_report(Text text, bool compare, unsigned rounds, FILE* output)
{
    bool wavefront = false;
    size_t offset = 0;
    Text line;
    while (!wavefront && text_next_line(text, &offset, &line))
    {
        wavefront = text_starts_with(line, "wavefront-corpus ");
    }
    bool ok = wavefront ? bench_wavefront_report(text, compare, output) : bench_timing_report(text, compare, rounds, output);
    return ok;
}

static Text bench_timing_fixture(bool compare, unsigned rounds)
{
    Text result = text_c(compare ? "time-runs: completed warmups: rounds=1 slots=3\n" :
        "time-runs: completed warmups: rounds=1 slots=1\n");
    static const char* const roles[] = { "main", "head", "main-again" };
    const unsigned count = compare ? 3 : 1;
    for (unsigned round = 0; round < rounds; round += 1)
    {
        for (unsigned position = 0; position < count; position += 1)
        {
            const unsigned role = compare ? (unsigned)profile_ab_tree(round, position, count) : 1;
            const double ms = (role == 1 ? 9 : 10) + round * 0.1;
            char line[512];
            snprintf(line, sizeof(line), "run %u list 1%s%s: %.3f ms wall, 8.000 ms user, 0.000 ms system, 1 KiB wait4 peak, "
                "0 minor faults, 0 major, 0 user cycles, 0 instructions, status 0\n", round + 1,
                compare ? " " : "", compare ? roles[role] : "", ms);
            result = text_concat(result, text_c(line));
        }
    }
    result = text_concat(result, text_c("time-runs: done, 0 failed processes\n"));
    return result;
}

static Text bench_wavefront_timing_fixture(bool compare)
{
    static const char* const labels[] = { "main", "head", "main-again" };
    static const unsigned long long samples[3][3] = {
        { 10000000ULL, 12000000ULL, 11000000ULL },
        { 9000000ULL, 10000000ULL, 9500000ULL },
        { 11000000ULL, 10000000ULL, 10500000ULL },
    };
    Text result = text_c("== Benchmark-Wavefront-throughput\nwavefront-corpus sqlite3\n"
        "first label=main wall_ns=11000000 faults=1\n"
        "warmup round=0 slot=0 label=main prev=- state=other wall_ns=11000000 faults=1 rss_kb=1\n");
    for (unsigned round = 1; round <= 3; round += 1)
    {
        for (unsigned arm = 0; arm < (compare ? 3u : 2u); arm += 1)
        {
            char line[256];
            snprintf(line, sizeof(line), "sample round=%u slot=%u label=%s prev=%s state=self wall_ns=%llu faults=1 rss_kb=1\n",
                round, arm, labels[arm], labels[arm], samples[arm][round - 1]);
            result = text_concat(result, text_c(line));
        }
    }
    result = text_concat(result, text_c("pair | rounds=3 after warm-up round 0 | 2 runs of each arm in a row | no SMT sibling online\n"));
    return result;
}

static bool bench_report_fixture(Text text, bool compare, unsigned rounds, const char* wanted)
{
    char* bytes = NULL;
    size_t count = 0;
    FILE* file = open_memstream(&bytes, &count);
    bool valid = file != NULL && bench_report(text, compare, rounds, file);
    if (file != NULL)
    {
        valid = fclose(file) == 0 && valid;
    }
    valid = valid && bytes != NULL && strstr(bytes, wanted) != NULL;
    free(bytes);
    return valid;
}

static int bench_self_test(const char* root)
{
    unsigned checks = 0;
    unsigned failed = 0;
    BenchSelection selection;
    const char* valid_selection = "code=true\nmeasure=,import,\nbaselines=false\nauxiliary=,\n";
    bool good = bench_selection(text_c(valid_selection), false, &selection);
    checks += 1;
    failed += !good;
    const char* invalid[] = {
        "measure=,import,import,\n",
        "measure=,import,x-not-real,\n",
        "measure=,import,$(id),\n",
        "measure=all\nmeasure=,import,\n",
        "measure=,import,\nunknown=true\n",
        "measure=,import,\nbaselines=TRUE\n",
        "measure=,import,\r\n",
    };
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i += 1)
    {
        BenchSelection bad;
        checks += 1;
        failed += bench_selection(text_c(invalid[i]), false, &bad);
    }
    struct
    {
        const char* expression;
        bool valid;
        bool value;
    } expressions[] = {
        { "env.MEASURE == 'all' || contains(env.MEASURE, ',import,')", true, true },
        { "needs.changes.outputs.baselines != 'false'", true, false },
        { "${{ github.event_name == 'pull_request' && needs.changes.outputs.foreign != 'false' }}", true, false },
        { "env.MEASURE == 'all' || contains(env.MEASURE, ',lanes,')", true, false },
        { "contains(env.MEASURE, ',import,') && (needs.changes.outputs.baselines == 'false')", true, true },
        { "secrets.GITHUB_TOKEN == ''", false, false },
        { "env.MEASURE == 'all' || needs.changes.outputs.unknown != 'false'", false, false },
        { "true || contains(env.MEASURE, ',import,')", false, false },
        { "contains(env.MEASURE, ',import,'); rm -rf /", false, false },
        { "contains(env.MEASURE, ',import,') && (env.MEASURE == 'all'", false, false },
    };
    for (size_t i = 0; i < sizeof(expressions) / sizeof(expressions[0]); i += 1)
    {
        bool selected = false;
        bool valid = bench_evaluate(text_c(expressions[i].expression), &selection, &selected);
        checks += 1;
        failed += valid != expressions[i].valid || (valid && selected != expressions[i].value);
    }
    Text workflow;
    BenchPlan plan;
    good = read_file(path_join(root, text_c(BUSTER_CHANGES_WORKFLOW)), &workflow) && bench_plan(workflow, &selection, &plan);
    checks += 1;
    failed += !good || plan.group_count != 1 || !text_equal_c(plan.groups[0], "import");
    BenchSelection full;
    good = bench_selection(text_c(valid_selection), true, &full) && bench_plan(workflow, &full, &plan);
    checks += 1;
    failed += !good || plan.group_count < 5 || plan.group_count > BUSTER_BENCH_GROUPS;
    for (uint32_t i = 0; good && i < BUSTER_CHANGES_BENCHMARK_COUNT; i += 1)
    {
        Text selected = text_concat(text_c("measure=,"), text_c(changes_benchmarks[i].name));
        selected = text_concat(selected, text_c(",\n"));
        BenchSelection named;
        BenchPlan named_plan;
        good = bench_selection(selected, false, &named) && bench_plan(workflow, &named, &named_plan);
        checks += 1;
        failed += !good || named_plan.group_count == 0;
    }
    static const struct
    {
        const char* before;
        const char* after;
    } workflow_mutants[] = {
        { "run: ./build/compiler benchmark-lanes", "run: >\n          ./build/compiler benchmark-lanes" },
        { "run: ./build/compiler benchmark-lanes", "uses: untrusted/action@main" },
        { "run: ./build/compiler benchmark-lanes", "run: ${{ github.event.comment.body }}" },
        { "needs.changes.outputs.foreign != 'false'", "needs.changes.outputs.unknown != 'false'" },
        { "env.MEASURE == 'all' || contains(env.MEASURE, ',lanes,')", "always()" },
        { "      - name: Seal the block or retain its incomplete outcome", "      - name: Unrecognized section end" },
        { "        id: c013\n", "        id: unexpected\n" },
        { "        id: c013\n", "" },
        { "        id: c013\n", "        id: c013\n        id: c013\n" },
        { "          BUSTER_CAMPAIGN_CASE: c013\n", "" },
        { "          BUSTER_CAMPAIGN_CASE: c013\n", "          BUSTER_CAMPAIGN_CASE: c020\n" },
        { "          BUSTER_CAMPAIGN_CASE: c013\n", "          BUSTER_CAMPAIGN_CASE: c013\n          BUSTER_CAMPAIGN_CASE: c013\n" },
        { "          BUSTER_CAMPAIGN_CASE: c013\n", "          BUSTER_CAMPAIGN_CASE: c013\n          UNTRUSTED: value\n" },
        { "        shell: campaign-step {0}\n", "        shell: bash\n" },
        { "        shell: campaign-step {0}\n", "" },
        { "steps.campaign_begin.outputs.run == 'true' && matrix.block == 'machine'", "steps.campaign_begin.outputs.run != 'true' && matrix.block == 'machine'" },
        { "steps.campaign_begin.outputs.run == 'true' && matrix.block == 'machine'", "steps.campaign_begin.outputs.run == 'true' || matrix.block == 'machine'" },
        { "matrix.block == 'machine'", "matrix.block == 'unknown'" },
        { "env.MEASURE == 'all' || contains(env.MEASURE, ',lanes,')", "" },
    };
    for (size_t i = 0; i < sizeof(workflow_mutants) / sizeof(workflow_mutants[0]); i += 1)
    {
        bool found = false;
        Text mutant = changes_mutant(workflow, "      - name: Benchmark the lanes", workflow_mutants[i].before, workflow_mutants[i].after, &found);
        BenchPlan rejected;
        checks += 1;
        failed += !found || bench_plan(mutant, &selection, &rejected);
    }
    Text paired = bench_timing_fixture(true, 3);
    Text single = bench_timing_fixture(false, 3);
    checks += 2;
    failed += !bench_report_fixture(paired, true, 3, "\"delta_percent\":-9.900990");
    failed += !bench_report_fixture(single, false, 3, "\"median\":9.100000");
    Text wavefront_two = bench_wavefront_timing_fixture(false);
    Text wavefront_three = bench_wavefront_timing_fixture(true);
    checks += 4;
    failed += !bench_report_fixture(wavefront_two, false, 3, "\"median\":9.500000");
    failed += !bench_report_fixture(wavefront_two, false, 3, "\"status\":\"complete\"");
    failed += !bench_report_fixture(wavefront_three, true, 3, "\"delta_percent\":-13.636364");
    failed += !bench_report_fixture(wavefront_three, true, 3, "\"control_delta_percent\":-4.545455");
    checks += 2;
    failed += bench_report_fixture(text_c("wavefront-corpus sqlite3\npair | rounds=3\n"),
        false, 3, "\"status\":\"complete\"");
    failed += bench_report_fixture(text_concat(wavefront_two, text_c("bench-run: observed-strays: 1\n")),
        false, 3, "\"status\":\"complete\"");
    static const struct
    {
        const char* before;
        const char* after;
    } report_mutants[] = {
        { "status 0", "status 1" },
        { "status 0", "status -1" },
        { "status 0", "status 0 (FAILED)" },
        { "time-runs: done, 0 failed processes", "time-runs: done, 1 failed processes" },
        { "time-runs: done, 0 failed processes", "cancelled" },
        { "rounds=1 slots=3", "rounds=0 slots=3" },
        { "time-runs: completed warmups: rounds=1 slots=3", "" },
        { "run 1 list 1 main:", "run 1 list 1 head:" },
        { "run 2 list 1 head:", "run 1 list 1 head:" },
        { "10.000 ms wall", "nan ms wall" },
        { "10.000 ms wall", "inf ms wall" },
        { "10.000 ms wall", "-1 ms wall" },
        { "10.000 ms wall", "0 ms wall" },
    };
    for (size_t i = 0; i < sizeof(report_mutants) / sizeof(report_mutants[0]); i += 1)
    {
        bool found = false;
        Text mutant = changes_mutant(paired, NULL, report_mutants[i].before, report_mutants[i].after, &found);
        checks += 1;
        failed += !found || bench_report_fixture(mutant, true, 3, "\"status\":\"complete\"");
    }
    checks += 5;
    failed += bench_report_fixture(paired, true, 2, "\"status\":\"complete\"");
    failed += bench_report_fixture(paired, false, 3, "\"status\":\"complete\"");
    failed += bench_report_fixture((Text){ 0 }, false, 3, "\"status\":\"complete\"");
    failed += bench_report_fixture(text_concat(paired, text_c("bench-run: observed-strays: 1; cohort is incomplete\n")), true, 3,
        "\"status\":\"complete\"");
    failed += bench_report_fixture(text_concat(single, text_c("bench-run: cohort or process observation failed\n")), false, 3,
        "\"status\":\"complete\"");
    fprintf(stderr, "bench-run: %u checks, %u failed\n", checks, failed);
    return failed == 0 ? 0 : 1;
}

int main(int argc, char** argv)
{
    void* memory = mmap(NULL, BUSTER_CHANGES_ARENA_BYTES, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    changes_arena.base = memory != MAP_FAILED ? memory : NULL;
    changes_arena.capacity = memory != MAP_FAILED ? BUSTER_CHANGES_ARENA_BYTES : 0;
    const char* command = argc > 1 ? argv[1] : "";
    const char* mode = NULL;
    const char* selection_path = NULL;
    const char* workflow_path = NULL;
    const char* directory = NULL;
    const char* timing_path = NULL;
    const char* root = ".";
    unsigned rounds = 3;
    bool valid = memory != MAP_FAILED;
    for (int i = 2; valid && i < argc; i += 2)
    {
        const char* value = i + 1 < argc ? argv[i + 1] : NULL;
        valid = value != NULL;
        if (valid && strcmp(argv[i], "--mode") == 0)
        {
            mode = value;
        }
        else if (valid && strcmp(argv[i], "--selection") == 0)
        {
            selection_path = value;
        }
        else if (valid && strcmp(argv[i], "--workflow") == 0)
        {
            workflow_path = value;
        }
        else if (valid && strcmp(argv[i], "--directory") == 0)
        {
            directory = value;
        }
        else if (valid && strcmp(argv[i], "--timing") == 0)
        {
            timing_path = value;
        }
        else if (valid && strcmp(argv[i], "--root") == 0)
        {
            root = value;
        }
        else if (valid && strcmp(argv[i], "--rounds") == 0)
        {
            char* end = NULL;
            const unsigned long count = strtoul(value, &end, 10);
            valid = *value != 0 && *end == 0 && count >= 1 && count <= BUSTER_BENCH_ROUNDS;
            rounds = valid ? (unsigned)count : 0;
        }
        else
        {
            valid = false;
        }
    }
    int status = 2;
    if (valid && strcmp(command, "--self-test") == 0)
    {
        status = bench_self_test(root);
    }
    else if (valid && strcmp(command, "plan") == 0 && mode != NULL && selection_path != NULL && workflow_path != NULL && directory != NULL)
    {
        valid = strcmp(mode, "selected") == 0 || strcmp(mode, "named") == 0 || strcmp(mode, "compare") == 0 || strcmp(mode, "full") == 0;
        Text selection_text;
        Text workflow;
        BenchSelection selection;
        BenchPlan plan;
        valid = valid && read_file(selection_path, &selection_text) && read_file(workflow_path, &workflow);
        valid = valid && bench_selection(selection_text, strcmp(mode, "full") == 0, &selection) && bench_plan(workflow, &selection, &plan);
        status = valid && bench_plan_write(&plan, &selection, directory) ? 0 : 2;
    }
    else if (valid && strcmp(command, "report") == 0 && mode != NULL && timing_path != NULL)
    {
        Text timing = { 0 };
        valid = strcmp(mode, "selected") == 0 || strcmp(mode, "named") == 0 || strcmp(mode, "compare") == 0 || strcmp(mode, "full") == 0;
        read_file(timing_path, &timing);
        status = valid && bench_report(timing, strcmp(mode, "compare") == 0, rounds, stdout) ? 0 : 1;
    }
    else
    {
        fputs("usage: bench-run plan --mode MODE --selection FILE --workflow FILE --directory NEW_DIR\n"
            "       bench-run report --mode MODE --timing FILE [--rounds N]\n"
            "       bench-run --self-test [--root DIR]\n", stderr);
    }
    if (memory != MAP_FAILED)
    {
        munmap(memory, BUSTER_CHANGES_ARENA_BYTES);
    }
    return status;
}
