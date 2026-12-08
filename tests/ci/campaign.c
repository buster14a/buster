// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Exercise the real campaign CLI with immutable fixtures, concurrent commands and adversarial saved evidence.
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <dirent.h>
#include <signal.h>
#include <sys/file.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <time.h>
#define main campaign_test_manifest_main
#include "../../tools/performance/main.c"
#undef main

typedef struct CampaignFixture CampaignFixture;
struct CampaignFixture
{
    char directory[PATH_MAX];
    char contract[PATH_MAX];
    char state[PATH_MAX];
    char input[PATH_MAX];
    char trace[PATH_MAX];
    char outcomes[PATH_MAX];
    char output[PATH_MAX];
    unsigned cases;
    unsigned extra_inputs;
    bool split;
};

static unsigned campaign_test_checks;
static unsigned campaign_test_failures;
static unsigned campaign_test_sequence;
static char campaign_test_tool[PATH_MAX];
static char campaign_test_binary[PATH_MAX];
static const char* const campaign_test_cases[] = { "alpha", "beta", "gamma" };
static const char campaign_test_input[] = "immutable prepared executable fixture\n";

static void campaign_test_expect(bool condition, const char* message)
{
    campaign_test_checks += 1;
    if (!condition)
    {
        campaign_test_failures += 1;
        fprintf(stderr, "FAIL: %s\n", message);
    }
}

static bool campaign_test_path(char path[PATH_MAX], const char* directory, const char* suffix)
{
    size_t parent = strlen(directory);
    size_t child = strlen(suffix);
    bool valid = parent < PATH_MAX && child < PATH_MAX && parent + child + 2 <= PATH_MAX;
    if (valid)
    {
        memcpy(path, directory, parent);
        path[parent] = '/';
        memcpy(path + parent + 1, suffix, child + 1);
    }
    return valid;
}

static bool campaign_test_write(const char* path, PerfBytes bytes)
{
    FILE* file = fopen(path, "w");
    bool valid = file != NULL;
    if (file != NULL)
    {
        valid = fwrite(bytes.data, 1, bytes.size, file) == bytes.size;
        valid = fclose(file) == 0 && valid;
    }
    return valid;
}

static bool campaign_test_append(const char* path, const char* text)
{
    FILE* file = fopen(path, "a");
    bool valid = file != NULL;
    if (file != NULL)
    {
        valid = fputs(text, file) >= 0;
        valid = fclose(file) == 0 && valid;
    }
    return valid;
}

static bool campaign_test_json(const char* path, PerfJson* json)
{
    PerfBuffer bytes = { 0 };
    bool valid = perf_read_file(path, &bytes) && perf_json_parse(json, perf_buffer_bytes(&bytes));
    free(bytes.data);
    return valid;
}

static bool campaign_test_number(const PerfJson* json, uint32_t object, const char* name, uint64_t expected)
{
    uint64_t value = 0;
    bool valid = perf_uint64(perf_json_text(json, perf_json_find(json, object, name)), &value) && value == expected;
    return valid;
}

static pid_t campaign_test_spawn(CampaignFixture* fixture, const char* operation, const char* block, const char* attempt, const char* id, const char* mode)
{
    char sequence[64];
    snprintf(sequence, sizeof(sequence), "command-%u.log", campaign_test_sequence++);
    bool valid = campaign_test_path(fixture->output, fixture->directory, sequence);
    char* arguments[18] = {
        campaign_test_tool,
        (char*)operation,
        fixture->contract,
        fixture->state
    };
    size_t count = 4;
    if (block != NULL)
    {
        arguments[count++] = (char*)block;
        arguments[count++] = (char*)attempt;
    }
    if (strcmp(operation, "finish") == 0)
    {
        arguments[count++] = fixture->outcomes;
    }
    if (strcmp(operation, "step") == 0)
    {
        arguments[count++] = (char*)id;
        arguments[count++] = "--";
        arguments[count++] = campaign_test_binary;
        arguments[count++] = "--probe";
        arguments[count++] = (char*)mode;
        arguments[count++] = strcmp(mode, "mutate") == 0 ? fixture->input : fixture->trace;
        arguments[count++] = (char*)id;
    }
    arguments[count] = NULL;
    int output = valid ? open(fixture->output, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600) : -1;
    pid_t child = output >= 0 ? fork() : -1;
    if (child == 0)
    {
        if (dup2(output, STDOUT_FILENO) < 0 || dup2(output, STDERR_FILENO) < 0)
        {
            _exit(125);
        }
        close(output);
        execv(arguments[0], arguments);
        _exit(127);
    }
    if (output >= 0)
    {
        close(output);
    }
    return child;
}

static int campaign_test_wait(pid_t child)
{
    int status = 0;
    pid_t waited = -1;
    if (child > 0)
    {
        do
        {
            waited = waitpid(child, &status, 0);
        }
        while (waited < 0 && errno == EINTR);
    }
    int result = waited == child && child > 0 && WIFEXITED(status) ? WEXITSTATUS(status) : 255;
    return result;
}

static int campaign_test_call(CampaignFixture* fixture, const char* operation, const char* block, const char* attempt, const char* id, const char* mode)
{
    return campaign_test_wait(campaign_test_spawn(fixture, operation, block, attempt, id, mode));
}

// Extra inputs make a contract hash as many files as a real campaign does, each with its own bytes.
static bool campaign_test_extra_input(const CampaignFixture* fixture, unsigned index, char path[PATH_MAX], char text[64])
{
    char name[32];
    snprintf(name, sizeof(name), "input-%u", index);
    snprintf(text, 64, "immutable prepared input %u\n", index);
    bool valid = campaign_test_path(path, fixture->directory, name);
    return valid;
}

static bool campaign_test_contract(CampaignFixture* fixture, unsigned seconds, unsigned campaign_seconds)
{
    char digest[65];
    bool valid = perf_sha256(perf_literal(campaign_test_input), digest);
    FILE* file = valid ? fopen(fixture->contract, "w") : NULL;
    valid = file != NULL;
    if (file != NULL)
    {
        fprintf(file, "{\"version\":1,\"request\":\"%064x\",\"source\":\"%040x\",\"base\":\"%040x\",\"harness\":\"%064x\",\"corpus\":\"%064x\",\"config\":\"%064x\",\"campaign_seconds\":%u,\"inputs\":[{\"path\":\"%s\",\"sha256\":\"%s\"}",
            1, 2, 3, 4, 5, 6, campaign_seconds, fixture->input, digest);
        for (unsigned i = 0; valid && i < fixture->extra_inputs; i += 1)
        {
            char path[PATH_MAX];
            char text[64];
            char extra[65];
            valid = campaign_test_extra_input(fixture, i, path, text) && perf_sha256((PerfBytes){ .data = (const unsigned char*)text, .size = strlen(text) }, extra);
            fprintf(file, ",{\"path\":\"%s\",\"sha256\":\"%s\"}", path, extra);
        }
        fputs("],\"blocks\":[", file);
        const unsigned blocks = fixture->split ? 2 : 1;
        for (unsigned block = 0; block < blocks; block += 1)
        {
            fprintf(file, "%s{\"id\":\"%s\",\"seconds\":%u,\"cases\":[", block == 0 ? "" : ",", fixture->split ? block == 0 ? "left" : "right" : "all", seconds);
            const unsigned first = block == 0 ? 0 : fixture->cases - 1;
            const unsigned end = fixture->split && block == 0 ? fixture->cases - 1 : fixture->cases;
            for (unsigned c = first; c < end; c += 1)
            {
                fprintf(file, "%s\"%s\"", c == first ? "" : ",", campaign_test_cases[c]);
            }
            fputs("]}", file);
        }
        fputs("]}\n", file);
        valid = !ferror(file) && valid;
        valid = fclose(file) == 0 && valid;
    }
    return valid;
}

static bool campaign_test_extra_inputs(const CampaignFixture* fixture)
{
    bool valid = true;
    for (unsigned i = 0; valid && i < fixture->extra_inputs; i += 1)
    {
        char path[PATH_MAX];
        char text[64];
        valid = campaign_test_extra_input(fixture, i, path, text) && campaign_test_write(path, (PerfBytes){ .data = (const unsigned char*)text, .size = strlen(text) });
    }
    return valid;
}

static bool campaign_test_fixture_inputs(CampaignFixture* fixture, const char* root, const char* name, unsigned cases, bool split, unsigned seconds, unsigned total, unsigned extra_inputs)
{
    *fixture = (CampaignFixture){ .cases = cases, .extra_inputs = extra_inputs, .split = split };
    bool valid = campaign_test_path(fixture->directory, root, name) && mkdir(fixture->directory, 0700) == 0 &&
        campaign_test_path(fixture->contract, fixture->directory, "plan.json") && campaign_test_path(fixture->state, fixture->directory, "state") &&
        campaign_test_path(fixture->input, fixture->directory, "input") && campaign_test_path(fixture->trace, fixture->directory, "executions.txt") &&
        campaign_test_path(fixture->outcomes, fixture->directory, "outcomes.json") && campaign_test_write(fixture->input, perf_literal(campaign_test_input)) &&
        campaign_test_extra_inputs(fixture) && campaign_test_contract(fixture, seconds, total) && campaign_test_call(fixture, "init", NULL, NULL, NULL, NULL) == 0;
    campaign_test_expect(valid, name);
    if (!valid)
    {
        fprintf(stderr, "fixture failed at %s\n", fixture->output);
    }
    return valid;
}

static bool campaign_test_fixture(CampaignFixture* fixture, const char* root, const char* name, unsigned cases, bool split, unsigned seconds, unsigned total)
{
    bool valid = campaign_test_fixture_inputs(fixture, root, name, cases, split, seconds, total, 0);
    return valid;
}

static bool campaign_test_outcomes(CampaignFixture* fixture, const char* alpha, const char* beta, const char* gamma)
{
    const char* statuses[] = { alpha, beta, gamma };
    FILE* file = fopen(fixture->outcomes, "w");
    bool valid = file != NULL;
    if (file != NULL)
    {
        fputc('{', file);
        unsigned written = 0;
        for (unsigned i = 0; i < fixture->cases; i += 1)
        {
            if (statuses[i] != NULL)
            {
                fprintf(file, "%s\"%s\":{\"outcome\":\"%s\",\"conclusion\":\"%s\"}", written++ == 0 ? "" : ",", campaign_test_cases[i], statuses[i], statuses[i]);
            }
        }
        fputs("}\n", file);
        valid = !ferror(file);
        valid = fclose(file) == 0 && valid;
    }
    return valid;
}

static bool campaign_test_report(CampaignFixture* fixture, bool complete, unsigned blocks, uint64_t executed, uint64_t attempts)
{
    int status = campaign_test_call(fixture, "report", NULL, NULL, NULL, NULL);
    PerfJson json = { 0 };
    bool valid = campaign_test_json(fixture->output, &json) && (status == 0) == complete &&
        perf_json_is(&json, perf_json_find(&json, 0, "complete"), complete ? "true" : "false") &&
        campaign_test_number(&json, 0, "completed_blocks", blocks);
    uint32_t list = perf_json_find(&json, 0, "blocks");
    uint64_t actual_executed = 0;
    uint64_t actual_attempts = 0;
    for (uint32_t item = perf_json_first(&json, list); item != UINT32_MAX; item = perf_json_after(&json, list, item))
    {
        uint64_t count = 0;
        valid = perf_uint64(perf_json_text(&json, perf_json_find(&json, item, "executed_cases")), &count) && valid;
        actual_executed += count;
        valid = perf_uint64(perf_json_text(&json, perf_json_find(&json, item, "attempt_count")), &count) && valid;
        actual_attempts += count;
    }
    valid = valid && actual_executed == executed && actual_attempts == attempts;
    perf_json_free(&json);
    return valid;
}

static unsigned campaign_test_executions(const CampaignFixture* fixture, const char* id)
{
    FILE* file = fopen(fixture->trace, "r");
    unsigned count = 0;
    if (file != NULL)
    {
        char line[128];
        while (fgets(line, sizeof(line), file) != NULL)
        {
            line[strcspn(line, "\n")] = 0;
            count += strcmp(line, id) == 0;
        }
        fclose(file);
    }
    return count;
}

static void campaign_test_complete(CampaignFixture* fixture, const char* block, const char* attempt, unsigned first, unsigned end)
{
    campaign_test_expect(campaign_test_call(fixture, "begin", block, attempt, NULL, NULL) == 0, "begin complete block");
    for (unsigned i = first; i < end; i += 1)
    {
        campaign_test_expect(campaign_test_call(fixture, "step", block, attempt, campaign_test_cases[i], "success") == 0, "execute declared case");
    }
    campaign_test_expect(campaign_test_outcomes(fixture, "success", "success", "success"), "write completed outcomes");
    campaign_test_expect(campaign_test_call(fixture, "finish", block, attempt, NULL, NULL) == 0, "seal complete block");
}

static void campaign_test_inventory(const char* root)
{
    CampaignFixture full;
    CampaignFixture split;
    if (campaign_test_fixture(&full, root, "unchunked", 3, false, 5, 30) && campaign_test_fixture(&split, root, "chunked", 3, true, 5, 30))
    {
        campaign_test_expect(campaign_test_report(&split, false, 0, 0, 0), "new campaign reports all missing coverage");
        campaign_test_complete(&full, "all", "a1", 0, 3);
        campaign_test_complete(&split, "left", "a1", 0, 2);
        campaign_test_expect(campaign_test_report(&split, false, 1, 2, 1), "one missing block keeps campaign incomplete");
        campaign_test_complete(&split, "right", "a1", 2, 3);
        campaign_test_expect(campaign_test_report(&full, true, 1, 3, 1), "unchunked campaign complete");
        campaign_test_expect(campaign_test_report(&split, true, 2, 3, 2), "chunked campaign complete");
        for (unsigned i = 0; i < 3; i += 1)
        {
            campaign_test_expect(campaign_test_executions(&full, campaign_test_cases[i]) == 1 && campaign_test_executions(&split, campaign_test_cases[i]) == 1, "chunked and unchunked recipes execute exactly the same declared case inventory");
        }
        PerfBuffer before = { 0 };
        campaign_test_expect(perf_read_file(split.output, &before), "retain original complete report");
        campaign_test_expect(campaign_test_call(&split, "begin", "left", "duplicate", NULL, NULL) == 0, "completed block retry is idempotent");
        PerfBuffer begin = { 0 };
        campaign_test_expect(perf_read_file(split.output, &begin) && memmem(begin.data, begin.size, "run=false\n", 10) != NULL, "completed retry requests no execution");
        free(begin.data);
        campaign_test_expect(campaign_test_call(&split, "step", "left", "duplicate", "alpha", "success") != 0, "completed retry cannot append samples");
        campaign_test_expect(campaign_test_call(&split, "finish", "left", "duplicate", NULL, NULL) == 0, "duplicate finish reuses accepted attempt");
        campaign_test_expect(campaign_test_report(&split, true, 2, 3, 2), "duplicate retry never adds another counted block or attempt");
        PerfBuffer after = { 0 };
        campaign_test_expect(perf_read_file(split.output, &after) && perf_bytes_equal(perf_buffer_bytes(&before), perf_buffer_bytes(&after)), "idempotent operations preserve the exact complete report");
        free(before.data);
        free(after.data);
    }
}

static void campaign_test_retries(const char* root)
{
    CampaignFixture fixture;
    if (campaign_test_fixture(&fixture, root, "whole-block-retries", 2, false, 5, 30))
    {
        campaign_test_expect(campaign_test_call(&fixture, "begin", "all", "failed", NULL, NULL) == 0, "begin failure attempt");
        campaign_test_expect(campaign_test_call(&fixture, "step", "all", "failed", "alpha", "success") == 0, "first pair complete before failure");
        campaign_test_expect(campaign_test_call(&fixture, "step", "all", "failed", "beta", "failure") == 7, "failed pair retains subprocess status");
        campaign_test_expect(campaign_test_outcomes(&fixture, "success", "failure", NULL) && campaign_test_call(&fixture, "finish", "all", "failed", NULL, NULL) != 0, "partial block cannot seal complete");
        campaign_test_expect(campaign_test_report(&fixture, false, 0, 0, 1), "failed attempt supplies no completed cases");
        campaign_test_expect(campaign_test_call(&fixture, "begin", "all", "mixed", NULL, NULL) == 0, "begin retry after failed block");
        campaign_test_expect(campaign_test_call(&fixture, "step", "all", "mixed", "beta", "success") == 0, "retry executes only its own requested case");
        campaign_test_expect(campaign_test_outcomes(&fixture, "success", "success", NULL) && campaign_test_call(&fixture, "finish", "all", "mixed", NULL, NULL) != 0, "retry cannot borrow prior attempt's completed pair");
        campaign_test_expect(campaign_test_call(&fixture, "step", "all", "mixed", "alpha", "success") != 0, "finished incomplete attempt cannot be patched in place");
        campaign_test_complete(&fixture, "all", "fresh", 0, 2);
        campaign_test_expect(campaign_test_report(&fixture, true, 1, 2, 3), "fresh complete retry contributes exactly one whole block");
        campaign_test_expect(campaign_test_executions(&fixture, "alpha") == 2 && campaign_test_executions(&fixture, "beta") == 3, "retry executes whole block while retaining all prior observations");
        char log[PATH_MAX];
        campaign_test_path(log, fixture.state, "blocks/all/attempts/failed/beta.log");
        PerfBuffer bytes = { 0 };
        campaign_test_expect(perf_read_file(log, &bytes) && bytes.size > 0, "failed raw evidence survives successful retry");
        free(bytes.data);
    }
}

static void campaign_test_skips(const char* root)
{
    static const char* const names[] = { "missing-outcome", "unexecuted-success", "executed-skip", "failed-skip", "valid-skip", "continue-on-error" };
    for (unsigned i = 0; i < sizeof(names) / sizeof(*names); i += 1)
    {
        CampaignFixture fixture;
        if (campaign_test_fixture(&fixture, root, names[i], 2, false, 5, 30))
        {
            campaign_test_expect(campaign_test_call(&fixture, "begin", "all", "one", NULL, NULL) == 0, "begin skip/outcome fixture");
            campaign_test_expect(campaign_test_call(&fixture, "step", "all", "one", "alpha", "success") == 0, "execute required first case");
            if (i == 2 || i == 3 || i == 5)
            {
                int status = campaign_test_call(&fixture, "step", "all", "one", "beta", i == 2 ? "success" : "failure");
                campaign_test_expect(status == (i == 2 ? 0 : 7), "prepare observed skip/failure mismatch");
            }
            const char* beta = i == 0 ? NULL : i == 1 || i == 5 ? "success" : "skipped";
            campaign_test_expect(campaign_test_outcomes(&fixture, "success", beta, NULL), "write skip/outcome fixture");
            int finished = campaign_test_call(&fixture, "finish", "all", "one", NULL, NULL);
            campaign_test_expect((finished == 0) == (i == 4), "only an unexecuted explicitly skipped case is a valid skip");
            campaign_test_expect(campaign_test_report(&fixture, i == 4, i == 4 ? 1 : 0, i == 4 ? 1 : 0, 1), "missing and mislabeled outcomes never become complete coverage");
        }
    }
}

static void campaign_test_tampering(const char* root)
{
    CampaignFixture fixture;
    if (campaign_test_fixture(&fixture, root, "tampered-evidence", 1, false, 5, 30))
    {
        campaign_test_complete(&fixture, "all", "one", 0, 1);
        static const char* const paths[] = {
            "blocks/all/complete.json",
            "blocks/all/attempts/one/begin.json",
            "blocks/all/attempts/one/alpha.argv.json",
            "blocks/all/attempts/one/alpha.log",
            "blocks/all/attempts/one/alpha.result.json",
            "blocks/all/attempts/one/outcomes.json",
            "blocks/all/attempts/one/result.json",
            "contract.json"
        };
        for (size_t i = 0; i < sizeof(paths) / sizeof(*paths); i += 1)
        {
            char path[PATH_MAX];
            campaign_test_path(path, fixture.state, paths[i]);
            PerfBuffer original = { 0 };
            bool saved = perf_read_file(path, &original);
            bool changed = saved && campaign_test_append(path, "tampered\n");
            campaign_test_expect(changed && campaign_test_call(&fixture, "report", NULL, NULL, NULL, NULL) != 0, paths[i]);
            campaign_test_expect(campaign_test_call(&fixture, "begin", "all", "retry", NULL, NULL) != 0, "tampered completed evidence cannot be reused or silently recollected");
            campaign_test_expect(saved && campaign_test_write(path, perf_buffer_bytes(&original)), "restore test mutation");
            free(original.data);
        }
        campaign_test_expect(campaign_test_report(&fixture, true, 1, 1, 1), "restored evidence recovers the original complete record");
        campaign_test_expect(campaign_test_write(fixture.input, perf_literal("different executable\n")), "change prepared executable after capture");
        campaign_test_expect(campaign_test_call(&fixture, "begin", "all", "changed", NULL, NULL) != 0, "completed reuse rechecks executable identity");
        campaign_test_expect(campaign_test_report(&fixture, true, 1, 1, 1), "historical report remains verifiable without live binaries");
    }
}

static void campaign_test_identity(const char* root)
{
    CampaignFixture fixture;
    if (campaign_test_fixture(&fixture, root, "identity", 1, false, 5, 30))
    {
        PerfBuffer original = { 0 };
        campaign_test_expect(perf_read_file(fixture.contract, &original), "retain immutable contract");
        static const char* const fields[] = { "request", "source", "base", "harness", "corpus", "config", "sha256" };
        for (size_t i = 0; i < sizeof(fields) / sizeof(*fields); i += 1)
        {
            unsigned char* changed = malloc(original.size + 1);
            bool valid = changed != NULL;
            if (changed != NULL)
            {
                memcpy(changed, original.data, original.size);
                changed[original.size] = 0;
                char key[64];
                snprintf(key, sizeof(key), "\"%s\":\"", fields[i]);
                char* value = strstr((char*)changed, key);
                valid = value != NULL;
                if (value != NULL)
                {
                    value += strlen(key);
                    *value = *value == 'a' ? 'b' : 'a';
                    valid = campaign_test_write(fixture.contract, (PerfBytes){ .data = changed, .size = original.size });
                }
            }
            campaign_test_expect(valid && campaign_test_call(&fixture, "init", NULL, NULL, NULL, NULL) != 0, fields[i]);
            campaign_test_expect(campaign_test_call(&fixture, "begin", "all", "one", NULL, NULL) != 0, "changed identity cannot attach to prior state");
            free(changed);
        }
        campaign_test_expect(campaign_test_write(fixture.contract, perf_buffer_bytes(&original)), "restore original campaign identity");
        free(original.data);
        campaign_test_expect(campaign_test_write(fixture.input, perf_literal("changed before begin\n")) && campaign_test_call(&fixture, "begin", "all", "changed", NULL, NULL) != 0, "changed prepared input cannot begin measurement");
        campaign_test_expect(campaign_test_write(fixture.input, perf_literal(campaign_test_input)) && campaign_test_call(&fixture, "begin", "all", "mutating", NULL, NULL) == 0, "matching restored input can begin a fresh attempt");
        campaign_test_expect(campaign_test_call(&fixture, "step", "all", "mutating", "alpha", "mutate") != 0, "input mutation during measurement is contamination");
        campaign_test_expect(campaign_test_outcomes(&fixture, "success", NULL, NULL) && campaign_test_call(&fixture, "finish", "all", "mutating", NULL, NULL) != 0, "contaminated successful command cannot complete block");
    }
}

// A real campaign verifies its inputs on several threads; every changed or missing one must still refuse the attempt.
static void campaign_test_many_inputs(const char* root)
{
    CampaignFixture fixture;
    if (campaign_test_fixture_inputs(&fixture, root, "many-inputs", 1, false, 5, 30, 40))
    {
        char path[PATH_MAX];
        char text[64];
        bool valid = campaign_test_extra_input(&fixture, 37, path, text);
        campaign_test_expect(valid && campaign_test_write(path, perf_literal("changed late input\n")) && campaign_test_call(&fixture, "begin", "all", "changed", NULL, NULL) != 0, "a changed input among many refuses begin");
        PerfBuffer output = { 0 };
        valid = perf_read_file(fixture.output, &output) && memchr(output.data, 0, output.size) == NULL;
        char* text_output = valid ? realloc(output.data, output.size + 1) : NULL;
        if (text_output != NULL)
        {
            text_output[output.size] = 0;
            output.data = (unsigned char*)text_output;
        }
        // Whole lines: the first input's path is a prefix of every extra one's.
        char changed[PATH_MAX + 2];
        char other[PATH_MAX];
        char other_line[PATH_MAX + 2];
        char first_line[PATH_MAX + 2];
        char other_text[64];
        valid = text_output != NULL && campaign_test_extra_input(&fixture, 36, other, other_text);
        snprintf(changed, sizeof(changed), " %s\n", path);
        snprintf(other_line, sizeof(other_line), " %s\n", other);
        snprintf(first_line, sizeof(first_line), " %s\n", fixture.input);
        valid = valid && strstr(text_output, changed) != NULL && strstr(text_output, other_line) == NULL && strstr(text_output, first_line) == NULL;
        campaign_test_expect(valid, "the refusal names the changed input and no matching one");
        free(output.data);
        campaign_test_expect(unlink(path) == 0 && campaign_test_call(&fixture, "begin", "all", "missing", NULL, NULL) != 0, "a missing input among many refuses begin");
        campaign_test_expect(campaign_test_write(path, (PerfBytes){ .data = (const unsigned char*)text, .size = strlen(text) }) && campaign_test_call(&fixture, "begin", "all", "restored", NULL, NULL) == 0, "restored inputs can begin");
        campaign_test_expect(campaign_test_call(&fixture, "step", "all", "restored", "alpha", "serial") == 0, "a step verifies every input before and after its command");
        campaign_test_expect(campaign_test_outcomes(&fixture, "success", NULL, NULL) && campaign_test_call(&fixture, "finish", "all", "restored", NULL, NULL) == 0, "a block with many verified inputs completes");
    }
}

static void campaign_test_concurrency(const char* root)
{
    CampaignFixture fixture;
    if (campaign_test_fixture(&fixture, root, "concurrency", 1, false, 5, 30))
    {
        pid_t first = campaign_test_spawn(&fixture, "begin", "all", "one", NULL, NULL);
        pid_t duplicate = campaign_test_spawn(&fixture, "begin", "all", "one", NULL, NULL);
        int first_status = campaign_test_wait(first);
        int duplicate_status = campaign_test_wait(duplicate);
        campaign_test_expect((first_status == 0) != (duplicate_status == 0), "concurrent duplicate begin publishes one attempt");
        first = campaign_test_spawn(&fixture, "step", "all", "one", "alpha", "serial");
        duplicate = campaign_test_spawn(&fixture, "step", "all", "one", "alpha", "serial");
        first_status = campaign_test_wait(first);
        duplicate_status = campaign_test_wait(duplicate);
        campaign_test_expect((first_status == 0) != (duplicate_status == 0), "concurrent duplicate step executes once");
        campaign_test_expect(campaign_test_executions(&fixture, "alpha") == 1, "duplicate step creates one observation");
        campaign_test_expect(campaign_test_outcomes(&fixture, "success", NULL, NULL) && campaign_test_call(&fixture, "finish", "all", "one", NULL, NULL) == 0, "complete original racing attempt");
        campaign_test_expect(campaign_test_report(&fixture, true, 1, 1, 1), "duplicate dispatch contributes one accepted block");
    }
    if (campaign_test_fixture(&fixture, root, "distinct-attempts", 1, false, 5, 30))
    {
        campaign_test_expect(campaign_test_call(&fixture, "begin", "all", "one", NULL, NULL) == 0 && campaign_test_call(&fixture, "begin", "all", "two", NULL, NULL) == 0, "distinct local attempts retain separate identities");
        pid_t first = campaign_test_spawn(&fixture, "step", "all", "one", "alpha", "serial");
        pid_t second = campaign_test_spawn(&fixture, "step", "all", "two", "alpha", "serial");
        int first_status = campaign_test_wait(first);
        int second_status = campaign_test_wait(second);
        campaign_test_expect(first_status == 0 && second_status == 0, "evidence lock prevents overlapping commands even across attempts");
        campaign_test_expect(campaign_test_outcomes(&fixture, "success", NULL, NULL) && campaign_test_call(&fixture, "finish", "all", "one", NULL, NULL) == 0 && campaign_test_call(&fixture, "finish", "all", "two", NULL, NULL) == 0, "competing finishes converge on one accepted receipt");
        campaign_test_expect(campaign_test_report(&fixture, true, 1, 1, 2), "separate attempts never double-count completed coverage");
        campaign_test_expect(campaign_test_call(&fixture, "step", "all", "two", "alpha", "success") != 0 && campaign_test_executions(&fixture, "alpha") == 2, "losing attempt cannot append observations after completion");
    }
}

static void campaign_test_limits(const char* root)
{
    CampaignFixture fixture;
    if (campaign_test_fixture(&fixture, root, "exhausted", 1, false, 1, 1))
    {
        campaign_test_expect(campaign_test_call(&fixture, "begin", "all", "interrupted", NULL, NULL) == 0, "reserve a bounded interrupted attempt");
        campaign_test_expect(campaign_test_call(&fixture, "begin", "all", "retry", NULL, NULL) != 0, "interrupted attempt charges full reservation before retry");
        campaign_test_expect(campaign_test_report(&fixture, false, 0, 0, 1), "exhausted campaign stays incomplete");
        PerfJson json = { 0 };
        campaign_test_expect(campaign_test_json(fixture.output, &json) && campaign_test_number(&json, 0, "charged_ms", 1000), "interrupted charged time is explicit");
        perf_json_free(&json);
    }
    if (campaign_test_fixture(&fixture, root, "timeout", 1, false, 1, 5))
    {
        campaign_test_expect(campaign_test_call(&fixture, "begin", "all", "one", NULL, NULL) == 0, "begin deadline fixture");
        campaign_test_expect(campaign_test_call(&fixture, "step", "all", "one", "alpha", "hold") == 124, "block deadline terminates long command");
        campaign_test_expect(campaign_test_outcomes(&fixture, "success", NULL, NULL) && campaign_test_call(&fixture, "finish", "all", "one", NULL, NULL) != 0, "timeout cannot be relabeled passing");
        campaign_test_expect(campaign_test_report(&fixture, false, 0, 0, 1), "timed-out block remains incomplete");
    }
}

static bool campaign_test_open_state(pid_t child, const char* state)
{
    char path[80];
    snprintf(path, sizeof(path), "/proc/%ld/exe", (long)child);
    char executable[PATH_MAX];
    ssize_t executable_size = readlink(path, executable, sizeof(executable));
    bool started = executable_size == (ssize_t)strlen(campaign_test_tool) && memcmp(executable, campaign_test_tool, (size_t)executable_size) == 0;
    snprintf(path, sizeof(path), "/proc/%ld/fd", (long)child);
    DIR* directory = started ? opendir(path) : NULL;
    bool found = false;
    if (directory != NULL)
    {
        struct dirent* entry = NULL;
        while (!found && (entry = readdir(directory)) != NULL)
        {
            char* end = NULL;
            long descriptor = strtol(entry->d_name, &end, 10);
            if (descriptor >= 0 && *end == 0)
            {
                snprintf(path, sizeof(path), "/proc/%ld/fd/%ld", (long)child, descriptor);
                char target[PATH_MAX];
                ssize_t size = readlink(path, target, sizeof(target));
                found = size == (ssize_t)strlen(state) && memcmp(target, state, (size_t)size) == 0;
            }
        }
        closedir(directory);
    }
    return found;
}

static void campaign_test_owner_death(const char* root)
{
    CampaignFixture fixture;
    if (campaign_test_fixture(&fixture, root, "owner-dies-before-command", 1, false, 5, 30))
    {
        campaign_test_expect(campaign_test_call(&fixture, "begin", "all", "one", NULL, NULL) == 0, "begin owner-death fixture");
        int state = open(fixture.state, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        int channel[2] = { -1, -1 };
        bool ready = state >= 0 && flock(state, LOCK_EX) == 0 && pipe2(channel, O_CLOEXEC) == 0;
        pid_t owner = ready ? fork() : -1;
        if (owner == 0)
        {
            close(channel[0]);
            // Metadata cancellation must work even when the invoking shell ignored and blocked SIGTERM.
            signal(SIGTERM, SIG_IGN);
            sigset_t blocked;
            sigemptyset(&blocked);
            sigaddset(&blocked, SIGTERM);
            sigprocmask(SIG_BLOCK, &blocked, NULL);
            pid_t worker = campaign_test_spawn(&fixture, "step", "all", "one", "alpha", "success");
            ssize_t sent = write(channel[1], &worker, sizeof(worker));
            close(channel[1]);
            if (sent != (ssize_t)sizeof(worker) || worker <= 0)
            {
                _exit(1);
            }
            for (;;)
            {
                pause();
            }
        }
        if (owner > 0)
        {
            // The child reserves one command log; preserve its sequence in this process too.
            campaign_test_sequence += 1;
        }
        if (channel[1] >= 0)
        {
            close(channel[1]);
        }
        pid_t worker = -1;
        ssize_t received = owner > 0 ? read(channel[0], &worker, sizeof(worker)) : -1;
        ready = ready && received == (ssize_t)sizeof(worker) && worker > 0;
        bool waiting = false;
        for (unsigned poll = 0; ready && !waiting && poll < 5000; poll += 1)
        {
            waiting = campaign_test_open_state(worker, fixture.state);
            const struct timespec delay = { .tv_nsec = 1000000 };
            if (!waiting)
            {
                nanosleep(&delay, NULL);
            }
        }
        campaign_test_expect(waiting, "owner-death fixture blocks after CLI startup and before command execution");
        if (owner > 0)
        {
            kill(owner, SIGKILL);
            campaign_test_wait(owner);
        }
        if (state >= 0)
        {
            flock(state, LOCK_UN);
            close(state);
        }
        if (worker > 0 && !waiting)
        {
            kill(worker, SIGKILL);
        }
        int status = campaign_test_wait(worker);
        campaign_test_expect(waiting && status != 0 && campaign_test_executions(&fixture, "alpha") == 0, "parent death before command supervision never launches orphaned measurement");
        campaign_test_expect(campaign_test_report(&fixture, false, 0, 0, 1), "owner death leaves an honest incomplete attempt");
        if (channel[0] >= 0)
        {
            close(channel[0]);
        }
    }
}

static int campaign_test_probe(const char* mode, const char* path, const char* id)
{
    int result = 0;
    if (strcmp(mode, "hold") == 0)
    {
        for (;;)
        {
            pause();
        }
    }
    else if (strcmp(mode, "mutate") == 0)
    {
        result = campaign_test_write(path, perf_literal("mutation during capture\n")) ? 0 : 1;
    }
    else
    {
        bool serial = strcmp(mode, "serial") == 0;
        char active[PATH_MAX];
        int count = snprintf(active, sizeof(active), "%s.active", path);
        int marker = serial && count > 0 && (size_t)count < sizeof(active) ? open(active, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600) : -1;
        bool valid = !serial || marker >= 0;
        if (valid)
        {
            valid = campaign_test_append(path, id) && campaign_test_append(path, "\n");
            printf("case=%s warmup=main,head,main-again sample=main,head,main-again status=%s\n", id, strcmp(mode, "failure") == 0 ? "failure" : "success");
            if (serial)
            {
                const struct timespec delay = { .tv_nsec = 100000000 };
                nanosleep(&delay, NULL);
            }
        }
        if (marker >= 0)
        {
            close(marker);
            valid = unlink(active) == 0 && valid;
        }
        result = valid ? strcmp(mode, "failure") == 0 ? 7 : 0 : 9;
    }
    return result;
}

int main(int argc, char** argv)
{
    int result = 1;
    if (argc == 5 && strcmp(argv[1], "--probe") == 0)
    {
        result = campaign_test_probe(argv[2], argv[3], argv[4]);
    }
    else if (argc == 2)
    {
        char root[] = "/tmp/buster-campaign-cli-XXXXXX";
        bool valid = realpath(argv[0], campaign_test_binary) != NULL && realpath(argv[1], campaign_test_tool) != NULL && mkdtemp(root) != NULL && prctl(PR_SET_CHILD_SUBREAPER, 1) == 0;
        campaign_test_expect(valid, "CLI fixture setup");
        if (valid)
        {
            campaign_test_inventory(root);
            campaign_test_retries(root);
            campaign_test_skips(root);
            campaign_test_tampering(root);
            campaign_test_identity(root);
            campaign_test_concurrency(root);
            campaign_test_many_inputs(root);
            campaign_test_limits(root);
            campaign_test_owner_death(root);
        }
        if (campaign_test_failures != 0)
        {
            fprintf(stderr, "fixtures retained at %s\n", root);
        }
        else
        {
            // Fixtures contain only files this process created; remove them without traversing arbitrary links.
            char* cleanup[] = { "rm", "-rf", "--", root, NULL };
            pid_t child = fork();
            if (child == 0)
            {
                execvp(cleanup[0], cleanup);
                _exit(127);
            }
            campaign_test_expect(campaign_test_wait(child) == 0, "remove successful temporary fixtures");
        }
        printf("campaign CLI: %u checks, %u failures\n", campaign_test_checks, campaign_test_failures);
        result = campaign_test_failures == 0 ? 0 : 1;
    }
    return result;
}
