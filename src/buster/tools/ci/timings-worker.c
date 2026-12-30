// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Bounded API collection and normalization wrapper for timings.c. All control flow, bounds, replay, retries,
// pagination, accounting invocation and the normalized facts are C; jq performs the API's small JSON filters.
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#include "../../string.c"
#include "../../sha256.c"
#include "../../file.c"
#include "../../os_calls.c"
#include "../../json.c"
#pragma GCC diagnostic pop

typedef struct Worker Worker;
struct Worker
{
    char output[4096];
    char work[4096];
    char replay[4096];
    char requests[4096];
    char notes[4096];
    char facts[4096];
    char links[4096];
    char selected[4096];
    char evidence[4096];
    char seen_jobs[4096];
    char selected_runs[4096];
    char collection[4096];
    char error_path[4096];
    long run_limit;
    long log_limit;
    long request_limit;
    long time_limit;
    long attempt_limit;
    long request_count;
    long request_failed;
    long log_count;
    long normalized_runs;
    long normalized_jobs;
    time_t started;
};

static Worker worker;

static int worker_system(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    char* command = NULL;
    int size = vasprintf(&command, format, arguments);
    va_end(arguments);
    int result = 1;
    if (size >= 0 && command != NULL)
    {
        int raw = system(command);
        result = raw < 0 ? 1 : WIFEXITED(raw) ? WEXITSTATUS(raw) : 128 + WTERMSIG(raw);
    }
    free(command);
    return result;
}

static char* worker_capture(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    char* command = NULL;
    int size = vasprintf(&command, format, arguments);
    va_end(arguments);
    char* result = NULL;
    FILE* pipe = size >= 0 && command != NULL ? popen(command, "r") : NULL;
    if (pipe != NULL)
    {
        size_t capacity = 4096;
        size_t length = 0;
        char* data = malloc(capacity);
        bool ok = data != NULL;
        char chunk[4096];
        while (ok && fgets(chunk, sizeof(chunk), pipe) != NULL)
        {
            size_t got = strlen(chunk);
            if (length + got + 1 > capacity)
            {
                capacity = (length + got + 1) * 2;
                char* grown = realloc(data, capacity);
                ok = grown != NULL;
                data = grown != NULL ? grown : data;
            }
            if (ok)
            {
                memcpy(data + length, chunk, got);
                length += got;
                data[length] = 0;
            }
        }
        if (pclose(pipe) != 0)
        {
            ok = false;
        }
        if (ok)
        {
            while (length != 0 && (data[length - 1] == '\n' || data[length - 1] == '\r'))
            {
                data[--length] = 0;
            }
            result = data;
        }
        else
        {
            free(data);
        }
    }
    free(command);
    return result;
}

static void worker_note(const char* key, const char* message)
{
    FILE* file = fopen(worker.notes, "ab");
    if (file != NULL)
    {
        fprintf(file, "note\t%s\t%s\n", key, message);
        fclose(file);
    }
}

// The facts of one run attempt (timings.c reads them): JSON normalization alone. Phase classification and statistics
// belong to timings.c. Each value is one raw TSV field, `-` where the API has none: tabs and other control characters
// become spaces, and backslashes and Markdown's pipes stay as they are.

// Whether the value is there and neither null nor false, as jq's `//` tests it.
static bool facts_given(const PerfJson* json, uint32_t value)
{
    return value < json->node_count && json->nodes[value].kind != PERF_JSON_NULL &&
           (json->nodes[value].kind != PERF_JSON_BOOLEAN || json->nodes[value].boolean);
}

static bool facts_null(const PerfJson* json, uint32_t value)
{
    return value < json->node_count && json->nodes[value].kind == PERF_JSON_NULL;
}

static bool facts_starts(const PerfJson* json, uint32_t value, const char* prefix)
{
    const PerfBytes text = perf_json_text(json, value);
    const size_t length = strlen(prefix);
    return value < json->node_count && json->nodes[value].kind == PERF_JSON_STRING && text.size >= length && memcmp(text.data, prefix, length) == 0;
}

static double facts_number(const PerfJson* json, uint32_t value)
{
    char digits[64] = "0";
    if (value < json->node_count && json->nodes[value].kind == PERF_JSON_NUMBER)
    {
        const PerfBytes text = perf_json_text(json, value);
        snprintf(digits, sizeof(digits), "%.*s", (int)text.size, (const char*)text.data);
    }
    return strtod(digits, NULL);
}

// A field's text, after its tab.
static void facts_bytes(FILE* file, PerfBytes text)
{
    fputc('\t', file);
    if (text.size == 0)
    {
        fputc('-', file);
    }
    for (size_t i = 0; i < text.size; i += 1)
    {
        fputc(text.data[i] < 0x20 || text.data[i] == 0x7f ? ' ' : text.data[i], file);
    }
}

static void facts_text(FILE* file, const char* text)
{
    facts_bytes(file, perf_literal(text));
}

static void facts_value(FILE* file, const PerfJson* json, uint32_t value)
{
    const bool absent = value >= json->node_count || json->nodes[value].kind == PERF_JSON_NULL;
    facts_bytes(file, absent ? (PerfBytes){ 0 } : perf_json_text(json, value));
}

static void facts_member(FILE* file, const PerfJson* json, uint32_t object, const char* name)
{
    facts_value(file, json, perf_json_find(json, object, name));
}

// The seconds of an API time, YYYY-MM-DDTHH:MM:SS[.FRACTION]Z, into `seconds`: whether `value` is one.
static bool facts_seconds(const PerfJson* json, uint32_t value, long* seconds)
{
    bool found = false;
    if (value < json->node_count && json->nodes[value].kind == PERF_JSON_STRING)
    {
        const PerfBytes text = perf_json_text(json, value);
        char copy[64] = "";
        if (text.size < sizeof(copy))
        {
            memcpy(copy, text.data, text.size);
        }
        struct tm fields = { 0 };
        const char* rest = strptime(copy, "%Y-%m-%dT%H:%M:%S", &fields);
        const size_t digits = rest != NULL && rest[0] == '.' ? strspn(rest + 1, "0123456789") : 0;
        rest = digits != 0 ? rest + 1 + digits : rest;
        found = rest != NULL && strcmp(rest, "Z") == 0;
        *seconds = found ? (long)timegm(&fields) : 0;
    }
    return found;
}

static void facts_epoch(FILE* file, const PerfJson* json, uint32_t object, const char* name)
{
    long seconds = 0;
    char text[32] = "";
    if (facts_seconds(json, perf_json_find(json, object, name), &seconds))
    {
        snprintf(text, sizeof(text), "%ld", seconds);
    }
    facts_text(file, text);
}

static const char* facts_group(const PerfJson* run, const char* workflow)
{
    const uint32_t event = perf_json_find(run, 0, "event");
    const uint32_t branch = perf_json_find(run, 0, "head_branch");
    const char* group = "other";
    if (strcmp(workflow, "nightly-backfill.yml") == 0 || strcmp(workflow, "ci-timings.yml") == 0 || strcmp(workflow, "rerun.yml") == 0)
    {
        group = "reporting";
    }
    else if (strcmp(workflow, "publish-hosted-inputs.yml") == 0 || strcmp(workflow, "prepare-hosted-tools.yml") == 0)
    {
        group = "preparation";
    }
    else if (perf_json_is(run, event, "pull_request") || perf_json_is(run, event, "pull_request_target"))
    {
        group = "pr";
    }
    else if (perf_json_is(run, event, "merge_group"))
    {
        group = facts_starts(run, branch, "gh-readonly-queue/main/") ? "queue" : "other";
    }
    else if (perf_json_is(run, event, "push"))
    {
        group = perf_json_is(run, branch, "main") ? "main" : "other";
    }
    else if (perf_json_is(run, event, "workflow_dispatch") && facts_starts(run, perf_json_find(run, 0, "display_title"), "Nightly backlog "))
    {
        group = "targeted";
    }
    else if (perf_json_is(run, event, "workflow_dispatch") || perf_json_is(run, event, "schedule"))
    {
        group = "full";
    }
    return group;
}

static bool facts_array(const PerfJson* json, uint32_t value)
{
    return value < json->node_count && json->nodes[value].kind == PERF_JSON_ARRAY;
}

// Where a job ran: `none` for one that was skipped or ended before GitHub gave it a runner.
static const char* facts_runner(const PerfJson* jobs, uint32_t job)
{
    const uint32_t runner = perf_json_find(jobs, job, "runner_id");
    const uint32_t steps = perf_json_find(jobs, job, "steps");
    const uint32_t labels = perf_json_find(jobs, job, "labels");
    const bool number = runner < jobs->node_count && jobs->nodes[runner].kind == PERF_JSON_NUMBER;
    const bool unassigned = facts_null(jobs, runner) && facts_null(jobs, perf_json_find(jobs, job, "runner_name")) &&
                            facts_null(jobs, perf_json_find(jobs, job, "runner_group_id")) && facts_array(jobs, steps) && jobs->nodes[steps].children == 0;
    bool self_hosted = false;
    uint32_t label = labels + 1;
    for (uint32_t i = 0; facts_array(jobs, labels) && i < jobs->nodes[labels].children; i += 1)
    {
        self_hosted = self_hosted || perf_json_is(jobs, label, "self-hosted");
        label = jobs->nodes[label].next;
    }
    const char* kind = "unknown";
    if ((number && facts_number(jobs, runner) == 0) || perf_json_is(jobs, perf_json_find(jobs, job, "conclusion"), "skipped") || unassigned)
    {
        kind = "none";
    }
    else if (self_hosted)
    {
        kind = "self-hosted";
    }
    else if (number && facts_number(jobs, runner) > 0)
    {
        kind = "hosted";
    }
    return kind;
}

// The labels, joined by commas.
static void facts_labels(FILE* file, const PerfJson* jobs, uint32_t labels)
{
    PerfBuffer joined = { 0 };
    uint32_t label = labels + 1;
    for (uint32_t i = 0; facts_array(jobs, labels) && i < jobs->nodes[labels].children; i += 1)
    {
        if (i != 0)
        {
            perf_buffer_byte(&joined, ',');
        }
        perf_buffer_append(&joined, perf_json_text(jobs, label));
        label = jobs->nodes[label].next;
    }
    facts_bytes(file, perf_buffer_bytes(&joined));
    free(joined.data);
}

// The evidence of job `id`, the first of the objects that `text` holds one after another with that id, parsed into
// `evidence`, which stays empty where none is.
static void facts_evidence(PerfBytes text, double id, PerfJson* evidence)
{
    bool found = false;
    size_t begin = 0;
    size_t depth = 0;
    bool quoted = false;
    for (size_t i = 0; !found && i < text.size; i += 1)
    {
        const unsigned char byte = text.data[i];
        if (quoted)
        {
            i += byte == '\\';
            quoted = byte != '"';
        }
        else if (byte == '"')
        {
            quoted = true;
        }
        else if (byte == '{')
        {
            begin = depth == 0 ? i : begin;
            depth += 1;
        }
        else if (byte == '}' && depth != 0)
        {
            depth -= 1;
            if (depth == 0)
            {
                found = perf_json_parse(evidence, (PerfBytes){ .data = text.data + begin, .size = i + 1 - begin }) &&
                        facts_number(evidence, perf_json_find(evidence, 0, "id")) == id;
                if (!found)
                {
                    perf_json_free(evidence);
                    *evidence = (PerfJson){ 0 };
                }
            }
        }
    }
}

static void facts_job(FILE* file, const PerfJson* jobs, uint32_t job, PerfBytes evidence_text)
{
    PerfJson evidence = { 0 };
    facts_evidence(evidence_text, facts_number(jobs, perf_json_find(jobs, job, "id")), &evidence);
    const uint32_t steps = perf_json_find(jobs, job, "steps");
    fputs("job", file);
    facts_member(file, jobs, job, "id");
    facts_member(file, jobs, job, "name");
    facts_text(file, facts_runner(jobs, job));
    facts_labels(file, jobs, perf_json_find(jobs, job, "labels"));
    facts_member(file, &evidence, 0, "cpu");
    facts_member(file, jobs, job, "status");
    facts_member(file, jobs, job, "conclusion");
    facts_epoch(file, jobs, job, "created_at");
    facts_epoch(file, jobs, job, "started_at");
    facts_epoch(file, jobs, job, "completed_at");
    facts_text(file, facts_array(jobs, steps) ? "1" : "0");
    fputc('\n', file);
    uint32_t step = steps + 1;
    for (uint32_t i = 0; facts_array(jobs, steps) && i < jobs->nodes[steps].children; i += 1)
    {
        const uint32_t number = perf_json_find(jobs, step, "number");
        char position[16];
        snprintf(position, sizeof(position), "%u", i + 1);
        fputs("step", file);
        facts_bytes(file, facts_given(jobs, number) ? perf_json_text(jobs, number) : perf_literal(position));
        facts_member(file, jobs, step, "name");
        facts_member(file, jobs, step, "status");
        facts_member(file, jobs, step, "conclusion");
        facts_epoch(file, jobs, step, "started_at");
        facts_epoch(file, jobs, step, "completed_at");
        fputc('\n', file);
        step = jobs->nodes[step].next;
    }
    static const char* const lock[] = { "lock_start", "lock_acquired", "lock_released" };
    bool locked = false;
    for (uint32_t i = 0; i < 3; i += 1)
    {
        const uint32_t value = perf_json_find(&evidence, 0, lock[i]);
        locked = locked || (value < evidence.node_count && !facts_null(&evidence, value));
    }
    if (locked)
    {
        fputs("lock", file);
        for (uint32_t i = 0; i < 3; i += 1)
        {
            facts_member(file, &evidence, 0, lock[i]);
        }
        fputc('\n', file);
    }
    perf_json_free(&evidence);
}

// Appends the attempt's facts to worker.facts: its run, then each job with its steps and the hardware lock it held.
// `split` is the time that parts the cohorts, or 0. False, with nothing appended, where the attempt can't be normalized.
static bool worker_facts(const char* run_path, const char* jobs_path, long attempt, const char* workflow, long split, const char* fate, int complete)
{
    PerfBuffer run_text = { 0 };
    PerfBuffer jobs_text = { 0 };
    PerfBuffer evidence_text = { 0 };
    PerfJson run = { 0 };
    PerfJson jobs = { 0 };
    const bool read = perf_read_file(run_path, &run_text) && perf_json_parse(&run, perf_buffer_bytes(&run_text)) &&
                      perf_read_file(jobs_path, &jobs_text) && perf_json_parse(&jobs, perf_buffer_bytes(&jobs_text)) && facts_array(&jobs, 0) &&
                      perf_read_file(worker.evidence, &evidence_text);
    char* text = NULL;
    size_t size = 0;
    FILE* file = read ? open_memstream(&text, &size) : NULL;
    if (file != NULL)
    {
        long created = 0;
        const bool dated = facts_seconds(&run, perf_json_find(&run, 0, "created_at"), &created);
        char number[32];
        snprintf(number, sizeof(number), "%ld", attempt);
        fputs("run", file);
        facts_member(file, &run, 0, "id");
        facts_text(file, number);
        facts_text(file, workflow);
        facts_text(file, facts_group(&run, workflow));
        facts_text(file, split == 0 || !dated ? "all" : created < split ? "before" : "after");
        facts_member(file, &run, 0, "head_sha");
        facts_member(file, &run, 0, "head_branch");
        facts_member(file, &run, 0, "status");
        facts_member(file, &run, 0, "conclusion");
        facts_epoch(file, &run, 0, "created_at");
        facts_epoch(file, &run, 0, "run_started_at");
        facts_epoch(file, &run, 0, "updated_at");
        facts_text(file, fate);
        facts_text(file, complete != 0 ? "1" : "0");
        fputc('\n', file);
        uint32_t job = 1;
        for (uint32_t i = 0; i < jobs.nodes[0].children; i += 1)
        {
            facts_job(file, &jobs, job, perf_buffer_bytes(&evidence_text));
            job = jobs.nodes[job].next;
        }
    }
    bool written = file != NULL && fclose(file) == 0;
    // The attempt's rows in one write, after all of them are made.
    FILE* facts = written ? fopen(worker.facts, "ab") : NULL;
    written = facts != NULL && fwrite(text, 1, size, facts) == size;
    written = facts != NULL && fclose(facts) == 0 && written;
    free(text);
    if (!written)
    {
        fprintf(stderr, "timings-worker: can't normalize %s and %s\n", run_path, jobs_path);
    }
    perf_json_free(&run);
    perf_json_free(&jobs);
    free(run_text.data);
    free(jobs_text.data);
    free(evidence_text.data);
    return written;
}

// Records one attempt of `unique` jobs: its facts, then its count and its link. One that can't be normalized gets a note
// that it is incomplete instead, and is neither counted nor linked.
static bool worker_record(const char* run_path, const char* jobs_path, const char* run, long attempt, const char* workflow, long split,
                          const char* fate, int complete, long unique)
{
    const bool recorded = worker_facts(run_path, jobs_path, attempt, workflow, split, fate, complete);
    FILE* links = recorded ? fopen(worker.links, "ab") : NULL;
    if (links != NULL)
    {
        fprintf(links, "%s\t%ld\t%s\thttps://github.com/buster14a/buster/actions/runs/%s/attempts/%ld\n", run, attempt, workflow, run, attempt);
        fclose(links);
    }
    if (recorded)
    {
        worker.normalized_runs += 1;
        worker.normalized_jobs += unique;
    }
    else
    {
        char key[128];
        snprintf(key, sizeof(key), "%s/%ld", run, attempt);
        worker_note(key, "Attempt facts could not be normalized; attempt incomplete.");
    }
    return recorded;
}

static bool worker_digits(const char* text)
{
    bool result = text[0] != 0;
    for (size_t i = 0; result && text[i] != 0; i += 1)
    {
        result = text[i] >= '0' && text[i] <= '9';
    }
    return result;
}

static bool worker_timestamp(const char* text)
{
    bool result = strlen(text) == 20 && text[4] == '-' && text[7] == '-' && text[10] == 'T' && text[13] == ':' && text[16] == ':' && text[19] == 'Z';
    for (size_t i = 0; result && i < 20; i += 1)
    {
        if (i != 4 && i != 7 && i != 10 && i != 13 && i != 16 && i != 19)
        {
            result = text[i] >= '0' && text[i] <= '9';
        }
    }
    return result;
}

static bool worker_workflow(const char* workflow)
{
    static const char* const names[] = {
        "9700x.yml", "build.yml", "publish-hosted-inputs.yml", "prepare-hosted-tools.yml", "nightly-backfill.yml",
        "ci-timings.yml", "vector-claim-race.yml", "hosted-inputs-drill.yml", "hotfix.yml", "rerun.yml"
    };
    bool result = false;
    for (size_t i = 0; i < sizeof(names) / sizeof(*names); i += 1)
    {
        result = result || strcmp(workflow, names[i]) == 0;
    }
    return result;
}

static bool worker_setting(const char* name, const char* fallback, const char* key, char* out, size_t capacity)
{
    const char* value = getenv(name);
    bool result = value != NULL && value[0] != 0;
    if (result)
    {
        snprintf(out, capacity, "%s", value);
    }
    else if (worker.replay[0] != 0)
    {
        char replay_collection[4096];
        snprintf(replay_collection, sizeof(replay_collection), "%s/collection.json", worker.replay);
        char* captured = worker_capture("jq -r --arg key '%s' '.[$key] // empty' '%s'", key, replay_collection);
        result = captured != NULL && captured[0] != 0;
        if (result)
        {
            snprintf(out, capacity, "%s", captured);
        }
        free(captured);
    }
    if (!result)
    {
        snprintf(out, capacity, "%s", fallback);
    }
    return result;
}

static bool worker_request(const char* key, const char* endpoint, bool is_log)
{
    char destination[4096];
    if (is_log)
    {
        snprintf(destination, sizeof(destination), "%s/job.log", worker.work);
    }
    else
    {
        snprintf(destination, sizeof(destination), "%s/%s.json", worker.output, key);
    }
    unlink(destination);
    bool result = false;
    bool decided = false;
    if (worker.replay[0] != 0)
    {
        char saved[4096];
        snprintf(saved, sizeof(saved), "%s/%s.json", worker.replay, key);
        if (access(saved, F_OK) == 0)
        {
            worker_system("cp '%s' '%s'", saved, destination);
            worker_system("printf '%%s\\t0\\treplay\\t%%s\\n' '%s' '%s' >> '%s'", key, endpoint, worker.requests);
            result = worker_system("jq -e '(type == \"object\" and .message? == null and .collection_error? == null) or type == \"array\"' '%s' > /dev/null 2>&1", destination) == 0;
        }
        else
        {
            worker_note(key, "No saved response was available during replay.");
            worker_system("printf '{\"collection_error\":\"missing replay response\"}\\n' > '%s'", destination);
            worker.request_failed += 1;
        }
        decided = true;
    }
    if (!decided)
    {
        bool budget_stopped = false;
        for (int attempt = 1; result == false && !budget_stopped && attempt <= 2; attempt += 1)
        {
            if (worker.request_count >= worker.request_limit || time(NULL) - worker.started >= worker.time_limit)
            {
                worker_note(key, "Collection request/time budget exhausted; observation is incomplete.");
                worker_system("printf '{\"collection_error\":\"collection budget exhausted\"}\\n' > '%s'", destination);
                worker.request_failed += 1;
                budget_stopped = true;
            }
            else
            {
                worker.request_count += 1;
                int status = worker_system("timeout --kill-after=5 30 gh api '%s' > '%s' 2> '%s'", endpoint, destination, worker.error_path);
                struct stat info;
                long size = stat(destination, &info) == 0 ? (long)info.st_size : 0;
                bool shape = is_log || worker_system("jq -e 'type == \"object\" or type == \"array\"' '%s' > /dev/null 2>&1", destination) == 0;
                if (status == 0 && size <= 33554432 && shape)
                {
                    worker_system("printf '%%s\\t%%d\\tok\\t%%s\\n' '%s' '%d' '%s' >> '%s'", key, attempt, endpoint, worker.requests);
                    result = true;
                }
                else
                {
                    worker_system("printf '%%s\\t%%d\\tfailed\\t%%s\\n' '%s' '%d' '%s' >> '%s'", key, attempt, endpoint, worker.requests);
                    if (worker_system("jq -e '.status == \"404\" or .status == 404' '%s' > /dev/null 2>&1", destination) == 0)
                    {
                        break;
                    }
                    if (attempt == 1)
                    {
                        sleep(1);
                    }
                }
            }
        }
        if (!result && !budget_stopped)
        {
            if (worker_system("jq -e 'type == \"object\"' '%s' > /dev/null 2>&1", destination) != 0)
            {
                worker_system("printf '{\"collection_error\":\"request failed or exceeded response limit\"}\\n' > '%s'", destination);
            }
            worker_note(key, "API response unavailable after bounded collection; observation is incomplete.");
            worker.request_failed += 1;
        }
    }
    return result;
}

static void worker_list_runs(const char* workflow, const char* event, const char* window, const char* split_at, const char* since, const char* until, long split)
{
    char lower[64];
    char upper[64];
    snprintf(lower, sizeof(lower), "%s", since);
    snprintf(upper, sizeof(upper), "%s", until);
    if (strcmp(window, "before") == 0)
    {
        char epoch[64];
        snprintf(epoch, sizeof(epoch), "@%ld", split - 1);
        char* boundary = worker_capture("date -u -d '%s' +%%Y-%%m-%%dT%%H:%%M:%%SZ", epoch);
        if (boundary != NULL && (strcmp(upper, "-") == 0 || strcmp(upper, boundary) > 0))
        {
            snprintf(upper, sizeof(upper), "%s", boundary);
        }
        free(boundary);
    }
    else if (strcmp(window, "after") == 0)
    {
        if (strcmp(lower, "-") == 0 || strcmp(lower, split_at) < 0)
        {
            snprintf(lower, sizeof(lower), "%s", split_at);
        }
    }
    char key[512];
    char cohort[512];
    char endpoint[2048];
    snprintf(cohort, sizeof(cohort), "%s/%s/%s", workflow, event, window);
    snprintf(key, sizeof(key), "runs-%s-%s-%s", workflow, event, window);
    bool in_bounds = !(strcmp(lower, "-") != 0 && strcmp(upper, "-") != 0 && strcmp(lower, upper) > 0);
    if (!in_bounds)
    {
        worker_note(cohort, "The requested cohort is outside the collection time bounds.");
    }
    if (in_bounds)
    {
    snprintf(endpoint, sizeof(endpoint), "repos/buster14a/buster/actions/workflows/%s/runs?per_page=%ld", workflow, worker.run_limit);
    if (strcmp(event, "all") != 0)
    {
        snprintf(endpoint + strlen(endpoint), sizeof(endpoint) - strlen(endpoint), "&event=%s", event);
    }
    if (strcmp(lower, "-") != 0 && strcmp(upper, "-") != 0)
    {
        snprintf(endpoint + strlen(endpoint), sizeof(endpoint) - strlen(endpoint), "&created=%s..%s", lower, upper);
    }
    else if (strcmp(lower, "-") != 0)
    {
        snprintf(endpoint + strlen(endpoint), sizeof(endpoint) - strlen(endpoint), "&created=>=%s", lower);
    }
    else if (strcmp(upper, "-") != 0)
    {
        snprintf(endpoint + strlen(endpoint), sizeof(endpoint) - strlen(endpoint), "&created=<=%s", upper);
    }
    char file[4096];
    snprintf(file, sizeof(file), "%s/%s.json", worker.output, key);
    if (worker_request(key, endpoint, false) && worker_system("jq -e '.workflow_runs | type == \"array\"' '%s' > /dev/null", file) == 0)
    {
        worker_system("jq -c --arg workflow '%s' --arg cohort '%s' --argjson limit '%ld' '.workflow_runs[:$limit][] | . + {collection_workflow:$workflow,collection_cohort:$cohort}' '%s' >> '%s'", workflow, cohort, worker.run_limit, file, worker.selected);
        char* count = worker_capture("jq '.workflow_runs | length' '%s'", file);
        char* total = worker_capture("jq -r '.total_count // \"unknown\"' '%s'", file);
        char message[1024];
        snprintf(message, sizeof(message), "Sample: latest %s of %s runs returned, limit %ld, created filter %s to %s; jobs and attempts have their own completeness flags.", count != NULL ? count : "0", total != NULL ? total : "unknown", worker.run_limit, lower, upper);
        worker_note(cohort, message);
        free(count);
        free(total);
    }
    else
    {
        worker_note(cohort, "Workflow run list unavailable or malformed; no zero-latency sample is implied.");
    }
    }
}

static void worker_instant(const char* stamp, char* out, size_t capacity)
{
    bool valid = strlen(stamp) >= 20 && stamp[4] == '-' && stamp[7] == '-' && stamp[10] == 'T' && stamp[13] == ':' && stamp[16] == ':';
    size_t end = strlen(stamp);
    if (valid && end > 20 && stamp[end - 1] == 'Z' && stamp[end - 2] != 'Z')
    {
        end = strlen(stamp) - 1;
    }
    for (size_t i = 0; valid && i < end; i += 1)
    {
        bool digit = stamp[i] >= '0' && stamp[i] <= '9';
        bool separator = stamp[i] == '-' || stamp[i] == ':' || stamp[i] == 'T' || stamp[i] == '.';
        valid = digit || separator;
    }
    valid = valid && stamp[strlen(stamp) - 1] == 'Z';
    bool resolved = false;
    if (valid)
    {
        char* value = worker_capture("date -u -d '%s' +%%s 2>/dev/null", stamp);
        if (value != NULL && worker_digits(value))
        {
            snprintf(out, capacity, "%s", value);
            resolved = true;
        }
        free(value);
    }
    if (!resolved)
    {
        snprintf(out, capacity, "-");
    }
}

static void worker_log_evidence(long job)
{
    char evidence[4096];
    char saved[4096];
    snprintf(evidence, sizeof(evidence), "%s/job-%ld-evidence.json", worker.output, job);
    snprintf(saved, sizeof(saved), "%s/job-%ld-evidence.json", worker.replay, job);
    bool proceed = true;
    if (worker.replay[0] != 0)
    {
        if (access(saved, F_OK) == 0 && worker_system("jq -e --argjson job '%ld' '.id == $job' '%s' > /dev/null 2>&1", job, saved) == 0)
        {
            worker_system("cp '%s' '%s' && cat '%s' >> '%s'", saved, evidence, evidence, worker.evidence);
        }
        proceed = false;
    }
    if (worker.log_count >= worker.log_limit)
    {
        proceed = false;
    }
    if (proceed)
    {
    worker.log_count += 1;
    char key[128];
    char endpoint[512];
    snprintf(key, sizeof(key), "job-%ld-log", job);
    snprintf(endpoint, sizeof(endpoint), "repos/buster14a/buster/actions/jobs/%ld/logs", job);
    if (worker_request(key, endpoint, true))
    {
        worker_system("awk '{ stamp = $1; sub(/^[^0-9]*/, \"\", stamp); line = $0; sub(/^[^ ]+ /, \"\", line) } cpu == \"\" && line ~ /^(cpu model|model name[[:space:]]*):/ { cpu = line; sub(/^[^:]*:[[:space:]]*/, \"\", cpu) } cpu == \"\" && line ~ /^Draw [0-9]+, candidate [0-9]+:/ { cpu = line; sub(/^Draw [0-9]+, candidate [0-9]+: /, \"\", cpu); sub(/, (un)?qualified.*$/, \"\", cpu) } start == \"\" && /##\\[group\\]Run .*\\/job-started\\.sh/ { start = stamp } acquired == \"\" && /buster-9700x: this job has the machine/ { acquired = stamp } /buster-9700x: gave the machine back/ { released = stamp } END { gsub(/[\\t\\r\\n]/, \" \", cpu); printf \"%%s\\n%%s\\n%%s\\n%%s\\n\", cpu == \"\" ? \"-\" : cpu, start == \"\" ? \"-\" : start, acquired == \"\" ? \"-\" : acquired, released == \"\" ? \"-\" : released }' '%s/job.log' > '%s/log-fields'", worker.work, worker.work);
        char log_fields[4096];
        snprintf(log_fields, sizeof(log_fields), "%s/log-fields", worker.work);
        char cpu[1024] = "-";
        char start[128] = "-";
        char acquired[128] = "-";
        char released[128] = "-";
        FILE* fields = fopen(log_fields, "r");
        if (fields != NULL)
        {
            if (fgets(cpu, sizeof(cpu), fields) == NULL)
            {
                snprintf(cpu, sizeof(cpu), "-");
            }
            if (fgets(start, sizeof(start), fields) == NULL)
            {
                snprintf(start, sizeof(start), "-");
            }
            if (fgets(acquired, sizeof(acquired), fields) == NULL)
            {
                snprintf(acquired, sizeof(acquired), "-");
            }
            if (fgets(released, sizeof(released), fields) == NULL)
            {
                snprintf(released, sizeof(released), "-");
            }
            fclose(fields);
        }
        size_t trim = 0;
        while (cpu[trim] != 0 && cpu[trim] != '\n' && cpu[trim] != '\r')
        {
            trim += 1;
        }
        cpu[trim] = 0;
        trim = 0;
        while (start[trim] != 0 && start[trim] != '\n' && start[trim] != '\r')
        {
            trim += 1;
        }
        start[trim] = 0;
        trim = 0;
        while (acquired[trim] != 0 && acquired[trim] != '\n' && acquired[trim] != '\r')
        {
            trim += 1;
        }
        acquired[trim] = 0;
        trim = 0;
        while (released[trim] != 0 && released[trim] != '\n' && released[trim] != '\r')
        {
            trim += 1;
        }
        released[trim] = 0;
        char start_epoch[64];
        char acquired_epoch[64];
        char released_epoch[64];
        worker_instant(start, start_epoch, sizeof(start_epoch));
        worker_instant(acquired, acquired_epoch, sizeof(acquired_epoch));
        worker_instant(released, released_epoch, sizeof(released_epoch));
        worker_system("jq -n --argjson id '%ld' --arg cpu '%s' --arg start '%s' --arg acquired '%s' --arg released '%s' 'def number: if . == \"-\" then null else tonumber end; {id:$id,cpu:(if $cpu == \"-\" then null else $cpu end),lock_start:($start|number),lock_acquired:($acquired|number),lock_released:($released|number)}' > '%s'", job, cpu, start_epoch, acquired_epoch, released_epoch, evidence);
        worker_system("cat '%s' >> '%s'", evidence, worker.evidence);
    }
    }
    worker_system("rm -f '%s/job.log'", worker.work);
}

static void worker_collect(const char* split_at, const char* since, const char* until, long split, long attempt_limit)
{
    char* selected = worker_capture("jq -c '.[]' '%s'", worker.selected_runs);
    if (selected != NULL)
    {
    char* line = selected;
    while (line != NULL && *line != 0)
    {
        char* newline = strchr(line, '\n');
        if (newline != NULL)
        {
            *newline = 0;
        }
        if (*line != 0)
        {
            char run_path[4096];
            snprintf(run_path, sizeof(run_path), "%s/run.json", worker.work);
            FILE* out = fopen(run_path, "w");
            if (out != NULL)
            {
                fputs(line, out);
                fputc('\n', out);
                fclose(out);
            }
            char* run = worker_capture("jq -r '.id' '%s'", run_path);
            if (run == NULL || !worker_digits(run))
            {
                worker_note("run-list", "Invalid run identity omitted.");
                free(run);
            }
            else
            {
                char* workflow = worker_capture("jq -r '.collection_workflow' '%s'", run_path);
                char* attempts = worker_capture("jq -r '.run_attempt // 1' '%s'", run_path);
                if (workflow == NULL || attempts == NULL || !worker_digits(attempts) || atol(attempts) < 1)
                {
                    worker_note(run, "Invalid attempt count; run cannot be normalized.");
                }
                else
                {
                    char* event = worker_capture("jq -r '.event // \"unknown\"' '%s'", run_path);
                    char* sha = worker_capture("jq -r '.head_sha // \"-\"' '%s'", run_path);
                    char* branch = worker_capture("jq -r '.head_branch // \"-\"' '%s'", run_path);
                    const char* fate = "na";
                    char fate_buffer[64] = "na";
                    if (strcmp(event, "merge_group") == 0 && strncmp(branch, "gh-readonly-queue/main/", strlen("gh-readonly-queue/main/")) == 0 && strlen(sha) == 40)
                    {
                        snprintf(fate_buffer, sizeof(fate_buffer), "unknown");
                        char key[128];
                        char endpoint[1024];
                        snprintf(key, sizeof(key), "compare-%s", run);
                        snprintf(endpoint, sizeof(endpoint), "repos/buster14a/buster/compare/%s...main", sha);
                        if (worker_request(key, endpoint, false))
                        {
                            char compare_path[4096];
                            snprintf(compare_path, sizeof(compare_path), "%s/%s.json", worker.output, key);
                            char* relation = worker_capture("jq -r '.status // \"unknown\"' '%s'", compare_path);
                            if (strcmp(relation, "ahead") == 0 || strcmp(relation, "identical") == 0)
                            {
                                snprintf(fate_buffer, sizeof(fate_buffer), "merged");
                            }
                            else if (strcmp(relation, "behind") == 0 || strcmp(relation, "diverged") == 0)
                            {
                                char* encoded = worker_capture("jq -nr --arg branch '%s' '$branch | @uri'", branch);
                                snprintf(key, sizeof(key), "branch-%s", run);
                                snprintf(endpoint, sizeof(endpoint), "repos/buster14a/buster/branches/%s", encoded);
                                free(encoded);
                                if (worker_request(key, endpoint, false))
                                {
                                    char branch_path[4096];
                                    snprintf(branch_path, sizeof(branch_path), "%s/%s.json", worker.output, key);
                                    char* actual = worker_capture("jq -r '.commit.sha // \"-\"' '%s'", branch_path);
                                    if (strcmp(actual, sha) == 0)
                                    {
                                        snprintf(fate_buffer, sizeof(fate_buffer), "live");
                                    }
                                    else if (strlen(actual) == 40)
                                    {
                                        snprintf(fate_buffer, sizeof(fate_buffer), "invalidated");
                                    }
                                    free(actual);
                                }
                                else
                                {
                                    char branch_path[4096];
                                    snprintf(branch_path, sizeof(branch_path), "%s/%s.json", worker.output, key);
                                    if (worker_system("jq -e '.status == \"404\" or .status == 404' '%s' > /dev/null 2>&1", branch_path) == 0)
                                    {
                                        snprintf(fate_buffer, sizeof(fate_buffer), "invalidated");
                                    }
                                }
                                if (strcmp(fate_buffer, "invalidated") == 0)
                                {
                                    snprintf(fate_buffer, sizeof(fate_buffer), "unknown");
                                    snprintf(key, sizeof(key), "compare-confirm-%s", run);
                                    snprintf(endpoint, sizeof(endpoint), "repos/buster14a/buster/compare/%s...main", sha);
                                    if (worker_request(key, endpoint, false))
                                    {
                                        char confirm_path[4096];
                                        snprintf(confirm_path, sizeof(confirm_path), "%s/%s.json", worker.output, key);
                                        char* confirmation = worker_capture("jq -r '.status // \"unknown\"' '%s'", confirm_path);
                                        if (strcmp(confirmation, "ahead") == 0 || strcmp(confirmation, "identical") == 0)
                                        {
                                            snprintf(fate_buffer, sizeof(fate_buffer), "merged");
                                        }
                                        else if (strcmp(confirmation, "behind") == 0 || strcmp(confirmation, "diverged") == 0)
                                        {
                                            snprintf(fate_buffer, sizeof(fate_buffer), "invalidated");
                                        }
                                        free(confirmation);
                                    }
                                }
                            }
                            free(relation);
                        }
                    }
                    else if (strcmp(event, "merge_group") == 0)
                    {
                        snprintf(fate_buffer, sizeof(fate_buffer), "unknown");
                    }
                    else if (strcmp(event, "pull_request") == 0)
                    {
                        int superseded = worker_system("jq -e --argjson run '%s' '. as $all | .[] | select(.id == $run and .conclusion == \"cancelled\") as $old | [$all[] | select(.id != $old.id and .event == \"pull_request\" and .collection_workflow == $old.collection_workflow and .created_at > $old.created_at) | select(any(.pull_requests[]?; .number as $n | any($old.pull_requests[]?; .number == $n)) or ((.pull_requests // [] | length) == 0 and ($old.pull_requests // [] | length) == 0 and ($old.head_repository.id // null) != null and .head_repository.id == $old.head_repository.id and ($old.head_branch // \"\") != \"\" and .head_branch == $old.head_branch and .head_sha != $old.head_sha))] | length > 0' '%s' > /dev/null", run, worker.selected_runs);
                        if (superseded == 0)
                        {
                            snprintf(fate_buffer, sizeof(fate_buffer), "superseded-possible");
                        }
                    }
                    fate = fate_buffer;
                    long total_attempts = atol(attempts);
                    if (total_attempts > attempt_limit)
                    {
                        char message[256];
                        snprintf(message, sizeof(message), "Attempt count %s exceeds collection limit %ld; older attempts not fully observed.", attempts, attempt_limit);
                        worker_note(run, message);
                    }
                    long attempt = 1;
                    bool stop_all = false;
                    while (attempt <= total_attempts && !stop_all)
                    {
                        if (worker.normalized_runs >= 4096)
                        {
                            worker_note("collection", "Normalized attempt limit 4096 reached; remaining selected runs/attempts are not observed by this report. Their run-list metadata is retained.");
                            stop_all = true;
                            break;
                        }
                        if (attempt == attempt_limit && total_attempts > attempt_limit)
                        {
                            attempt = total_attempts;
                        }
                        int complete = 1;
                        if (total_attempts > attempt_limit)
                        {
                            complete = 0;
                        }
                        char attempt_path[4096];
                        snprintf(attempt_path, sizeof(attempt_path), "%s/attempt.json", worker.work);
                        if (attempt == total_attempts)
                        {
                            worker_system("cp '%s' '%s'", run_path, attempt_path);
                        }
                        else
                        {
                            char key[128];
                            char endpoint[512];
                            snprintf(key, sizeof(key), "attempt-%s-%ld", run, attempt);
                            snprintf(endpoint, sizeof(endpoint), "repos/buster14a/buster/actions/runs/%s/attempts/%ld", run, attempt);
                            if (worker_request(key, endpoint, false))
                            {
                                char attempt_response[4096];
                                snprintf(attempt_response, sizeof(attempt_response), "%s/%s.json", worker.output, key);
                                if (worker_system("jq -e --argjson run '%s' '.id == $run' '%s' > /dev/null", run, attempt_response) == 0)
                                {
                                    worker_system("jq --slurpfile original '%s' '.created_at=$original[0].created_at' '%s' > '%s'", run_path, attempt_response, attempt_path);
                                }
                                else
                                {
                                    worker_system("jq '.status=\"unknown\" | .conclusion=null | .run_started_at=null | .updated_at=null' '%s' > '%s'", run_path, attempt_path);
                                    complete = 0;
                                }
                            }
                            else
                            {
                                worker_system("jq '.status=\"unknown\" | .conclusion=null | .run_started_at=null | .updated_at=null' '%s' > '%s'", run_path, attempt_path);
                                complete = 0;
                            }
                        }
                        char jobs_jsonl[4096];
                        snprintf(jobs_jsonl, sizeof(jobs_jsonl), "%s/jobs.jsonl", worker.work);
                        worker_system(": > '%s'", jobs_jsonl);
                        long expected = -1;
                        long page = 1;
                        for (;;)
                        {
                            char key[128];
                            char endpoint[512];
                            snprintf(key, sizeof(key), "jobs-%s-%ld-%ld", run, attempt, page);
                            snprintf(endpoint, sizeof(endpoint), "repos/buster14a/buster/actions/runs/%s/attempts/%ld/jobs?per_page=100&page=%ld", run, attempt, page);
                            char jobs_file[4096];
                            snprintf(jobs_file, sizeof(jobs_file), "%s/%s.json", worker.output, key);
                            if (!worker_request(key, endpoint, false) || worker_system("jq -e '.jobs | type == \"array\"' '%s' > /dev/null", jobs_file) != 0)
                            {
                                complete = 0;
                                break;
                            }
                            char* count_text = worker_capture("jq '.jobs | length' '%s'", jobs_file);
                            char* total_text = worker_capture("jq -r '.total_count // -1' '%s'", jobs_file);
                            long count = count_text != NULL ? atol(count_text) : 0;
                            long total = total_text != NULL && worker_digits(total_text[0] == '-' ? total_text + 1 : total_text) ? atol(total_text) : -1;
                            if (total_text == NULL || (total < 0 && strcmp(total_text, "-1") != 0))
                            {
                                complete = 0;
                                total = -1;
                            }
                            if (expected >= 0 && expected != total)
                            {
                                complete = 0;
                            }
                            expected = total;
                            free(count_text);
                            free(total_text);
                            worker_system("jq -c '.jobs[]' '%s' >> '%s'", jobs_file, jobs_jsonl);
                            if (count < 100 || (page * 100 >= expected && expected >= 0))
                            {
                                break;
                            }
                            page += 1;
                            if (page > 100)
                            {
                                complete = 0;
                                char message[128];
                                snprintf(message, sizeof(message), "%s/%ld", run, attempt);
                                worker_note(message, "Jobs pagination exceeded 100 pages; attempt incomplete.");
                                break;
                            }
                        }
                        char jobs_file_path[4096];
                        snprintf(jobs_file_path, sizeof(jobs_file_path), "%s/jobs.json", worker.work);
                        long remaining = 65536 - worker.normalized_jobs;
                        worker_system("jq -s --argjson run '%s' --argjson attempt '%ld' --argjson remaining '%ld' --slurpfile seen '%s' 'group_by(.id) | map(.[0]) | map(select((.run_id == null or .run_id == $run) and (.run_attempt == null or .run_attempt == $attempt) and (.id as $id | $seen[0] | index($id) | not))) | sort_by(.started_at, .id) | .[:$remaining]' '%s' > '%s'", run, attempt, remaining, worker.seen_jobs, jobs_jsonl, jobs_file_path);
                        long count = 0;
                        char* count_line = worker_capture("wc -l < '%s'", jobs_jsonl);
                        if (count_line != NULL)
                        {
                            count = atol(count_line);
                        }
                        free(count_line);
                        char* unique_line = worker_capture("jq 'length' '%s'", jobs_file_path);
                        long unique = unique_line != NULL ? atol(unique_line) : 0;
                        free(unique_line);
                        if (count != unique || count != expected)
                        {
                            complete = 0;
                        }
                        if (count > 65536 - worker.normalized_jobs)
                        {
                            char message[128];
                            snprintf(message, sizeof(message), "%s/%ld", run, attempt);
                            worker_note(message, "Normalized job limit 65536 reached; runner consumption is incomplete.");
                        }
                        worker_system("jq --slurpfile jobs '%s' '. + [$jobs[0][].id]' '%s' > '%s/seen-next.json'", jobs_file_path, worker.seen_jobs, worker.work);
                        worker_system("mv '%s/seen-next.json' '%s'", worker.work, worker.seen_jobs);
                        if (complete == 0)
                        {
                            char message[128];
                            snprintf(message, sizeof(message), "%s/%ld", run, attempt);
                            worker_note(message, "Attempt metadata or jobs pagination incomplete; available jobs retained once.");
                        }
                        worker_system(": > '%s'", worker.evidence);
                        char log_jobs[4096];
                        snprintf(log_jobs, sizeof(log_jobs), "%s/log-jobs", worker.work);
                        worker_system("jq -r 'sort_by(if (.labels // [] | index(\"self-hosted\")) != null then 0 else 1 end)[] | select((.runner_id // 0) > 0) | select((.labels // [] | index(\"self-hosted\")) != null or any(.steps[]?; (.name // \"\") | test(\"^(Report (host CPU|sanitizer host)|Probe this runner.s CPU|Record the host)\"))) | .id' '%s' > '%s'", jobs_file_path, log_jobs);
                        FILE* log_file = fopen(log_jobs, "r");
                        char log_line[128];
                        while (log_file != NULL && fgets(log_line, sizeof(log_line), log_file) != NULL)
                        {
                            char* log_newline = strchr(log_line, '\n');
                            if (log_newline != NULL)
                            {
                                *log_newline = 0;
                            }
                            if (worker_digits(log_line) && atol(log_line) > 0)
                            {
                                worker_log_evidence(atol(log_line));
                            }
                        }
                        if (log_file != NULL)
                        {
                            fclose(log_file);
                        }
                        worker_record(attempt_path, jobs_file_path, run, attempt, workflow, split, fate, complete, unique);
                        attempt += 1;
                    }
                    free(event);
                    free(sha);
                    free(branch);
                }
                free(workflow);
                free(attempts);
            }
            free(run);
        }
        line = newline != NULL ? newline + 1 : NULL;
    }
    free(selected);
    }
    (void)split_at;
    (void)since;
    (void)until;
}

static void worker_nightly(void)
{
    char file[4096];
    snprintf(file, sizeof(file), "%s/nightly-reports.json", worker.output);
    if (worker_request("nightly-reports", "repos/buster14a/buster-performance/contents/nightly/reports?ref=nightly-ledger", false) && worker_system("jq -e 'type == \"array\"' '%s' > /dev/null", file) == 0)
    {
        char* report = worker_capture("jq -r '[.[] | select(.type == \"file\" and (.name | test(\"^[0-9]{4}-[0-9]{2}-[0-9]{2}\\\\.md$\")))] | sort_by(.name) | last | .name // \"-\"' '%s'", file);
        if (report != NULL && strcmp(report, "-") != 0)
        {
            char endpoint[512];
            snprintf(endpoint, sizeof(endpoint), "repos/buster14a/buster-performance/contents/nightly/reports/%s?ref=nightly-ledger", report);
            char report_file[4096];
            snprintf(report_file, sizeof(report_file), "%s/nightly-report.json", worker.output);
            if (worker_request("nightly-report", endpoint, false) && worker_system("jq -e '.encoding == \"base64\" and (.content | type) == \"string\"' '%s' > /dev/null", report_file) == 0)
            {
                char markdown[4096];
                snprintf(markdown, sizeof(markdown), "%s/nightly-report.md", worker.output);
                if (worker_system("jq -r '.content' '%s' | base64 -d > '%s'", report_file, markdown) == 0)
                {
                    char message[512];
                    report[strlen(report) - 3] = 0;
                    snprintf(message, sizeof(message), "Existing #1439 report, as of cycle %s: https://github.com/buster14a/buster-performance/blob/nightly-ledger/nightly/reports/%s.md", report, report);
                    worker_note("nightly", message);
                    worker_system("sed -n '/^Carried over: /p; /^Outstanding code coverage: /p; /^Capacity: /p' '%s' | while IFS= read -r line; do printf 'note\\tnightly\\t%%s\\n' \"$line\" >> '%s'; done", markdown, worker.notes);
                }
                else
                {
                    worker_note("nightly", "Existing nightly report could not be decoded; oldest-state backlog age is unknown here.");
                }
            }
            else
            {
                worker_note("nightly", "No readable dated #1439 report; oldest-state backlog age is unknown here.");
            }
        }
        else
        {
            worker_note("nightly", "No readable dated #1439 report; oldest-state backlog age is unknown here.");
        }
        free(report);
    }
    else
    {
        worker_note("nightly", "Main backlog age unavailable here; use the existing #1439 report: https://github.com/buster14a/buster/actions/workflows/nightly-backfill.yml. This report does not create another ledger.");
    }
}

static bool worker_settings(char* split_at, char* since, char* until, char* workflows, char* snapshot, long* split)
{
    char run_limit[64];
    char log_limit[64];
    char request_limit[64];
    char time_limit[64];
    char attempt_limit[64];
    char capacity[64];
    char capacity_source[4096];
    char snapshot_value[64];
    bool result = true;
    worker_setting("CI_TIMINGS_RUN_LIMIT", "10", "run_limit", run_limit, sizeof(run_limit));
    worker_setting("CI_TIMINGS_LOG_LIMIT", "24", "log_limit", log_limit, sizeof(log_limit));
    worker_setting("CI_TIMINGS_MAX_REQUESTS", "600", "request_limit", request_limit, sizeof(request_limit));
    worker_setting("CI_TIMINGS_MAX_SECONDS", "600", "time_limit", time_limit, sizeof(time_limit));
    worker_setting("CI_TIMINGS_ATTEMPT_LIMIT", "16", "attempt_limit", attempt_limit, sizeof(attempt_limit));
    worker_setting("CI_TIMINGS_NOW", snapshot, "snapshot", snapshot_value, sizeof(snapshot_value));
    worker_setting("CI_TIMINGS_SPLIT_AT", "-", "split_at", split_at, 64);
    worker_setting("CI_TIMINGS_SINCE", "-", "since", since, 64);
    worker_setting("CI_TIMINGS_UNTIL", "-", "until", until, 64);
    worker_setting("CI_TIMINGS_HOSTED_CAPACITY", "-", "capacity", capacity, sizeof(capacity));
    worker_setting("CI_TIMINGS_CAPACITY_SOURCE", "-", "capacity_source", capacity_source, sizeof(capacity_source));
    worker_setting("CI_TIMINGS_WORKFLOWS", "9700x.yml build.yml publish-hosted-inputs.yml prepare-hosted-tools.yml nightly-backfill.yml ci-timings.yml vector-claim-race.yml hosted-inputs-drill.yml hotfix.yml rerun.yml", "workflows", workflows, 1024);
    result = worker_digits(run_limit) && worker_digits(log_limit) && worker_digits(request_limit) && worker_digits(time_limit) && worker_digits(attempt_limit) && worker_digits(snapshot_value);
    snprintf(snapshot, 64, "%s", snapshot_value);
    worker.run_limit = atol(run_limit);
    worker.log_limit = atol(log_limit);
    worker.request_limit = atol(request_limit);
    worker.time_limit = atol(time_limit);
    worker.attempt_limit = atol(attempt_limit);
    result = result && worker.run_limit >= 1 && worker.run_limit <= 100 && worker.log_limit <= 1000 && worker.request_limit >= 1 && worker.request_limit <= 10000 && worker.time_limit >= 1 && worker.time_limit <= 3600 && worker.attempt_limit >= 1 && worker.attempt_limit <= 100;
    if (strcmp(capacity, "-") != 0)
    {
        result = result && worker_digits(capacity) && atol(capacity) > 0 && strcmp(capacity_source, "-") != 0;
    }
    const char* stamps[] = { split_at, since, until };
    for (size_t i = 0; result && i < 3; i += 1)
    {
        if (strcmp(stamps[i], "-") != 0)
        {
            result = worker_timestamp(stamps[i]) && worker_system("date -u -d '%s' +%%s > /dev/null", stamps[i]) == 0;
        }
    }
    *split = 0;
    if (result && strcmp(split_at, "-") != 0)
    {
        char* value = worker_capture("date -u -d '%s' +%%s", split_at);
        *split = value != NULL ? atol(value) : 0;
        free(value);
    }
    if (result && strcmp(since, "-") != 0 && strcmp(until, "-") != 0)
    {
        result = strcmp(since, until) < 0;
    }
    char* copy = strdup(workflows);
    char* context = NULL;
    for (char* workflow = copy != NULL ? strtok_r(copy, " \t\n", &context) : NULL; result && workflow != NULL; workflow = strtok_r(NULL, " \t\n", &context))
    {
        result = worker_workflow(workflow);
    }
    free(copy);
    if (!result)
    {
        fputs("timings: invalid collection bound, timestamp, capacity or workflow\n", stderr);
    }
    return result;
}

static bool worker_main(const char* output)
{
    const char* repository = getenv("GITHUB_REPOSITORY");
    bool result = repository != NULL && strcmp(repository, "buster14a/buster") == 0;
    if (result && access(output, F_OK) != 0 && mkdir(output, 0755) != 0)
    {
        result = false;
    }
    if (result && realpath(output, worker.output) == NULL)
    {
        result = false;
    }
    if (result)
    {
        const char* replay = getenv("CI_TIMINGS_REPLAY");
        if (replay != NULL && replay[0] != 0)
        {
            char collection[4096];
            result = realpath(replay, worker.replay) != NULL && strcmp(worker.replay, worker.output) != 0;
            snprintf(collection, sizeof(collection), "%s/collection.json", worker.replay);
            result = result && access(collection, F_OK) == 0;
        }
    }
    if (result)
    {
        snprintf(worker.collection, sizeof(worker.collection), "%s/collection.json", worker.output);
        if (access(worker.collection, F_OK) == 0)
        {
            worker_system("rm -f '%s'/runs-*.json '%s'/jobs-*.json '%s'/attempt-*.json '%s'/compare-*.json '%s'/branch-*.json '%s'/job-*-evidence.json '%s'/nightly-report.json '%s'/nightly-reports.json '%s'/nightly-report.md", worker.output, worker.output, worker.output, worker.output, worker.output, worker.output, worker.output, worker.output, worker.output);
        }
        char template[4096];
        snprintf(template, sizeof(template), "%s/.timings-XXXXXX", worker.output);
        result = mkdtemp(template) != NULL;
        if (result)
        {
            snprintf(worker.work, sizeof(worker.work), "%s", template);
            snprintf(worker.requests, sizeof(worker.requests), "%s/requests.tsv", worker.output);
            snprintf(worker.notes, sizeof(worker.notes), "%s/notes.tsv", worker.output);
            snprintf(worker.facts, sizeof(worker.facts), "%s/facts.tsv", worker.output);
            snprintf(worker.links, sizeof(worker.links), "%s/run-links.tsv", worker.output);
            snprintf(worker.selected, sizeof(worker.selected), "%s/selected.jsonl", worker.work);
            snprintf(worker.selected_runs, sizeof(worker.selected_runs), "%s/selected-runs.json", worker.output);
            snprintf(worker.evidence, sizeof(worker.evidence), "%s/evidence.jsonl", worker.work);
            snprintf(worker.seen_jobs, sizeof(worker.seen_jobs), "%s/seen-jobs.json", worker.work);
            snprintf(worker.error_path, sizeof(worker.error_path), "%s/request-error", worker.work);
            worker.started = time(NULL);
        }
    }
    char* snapshot = worker_capture("date -u +%%s");
    char split_at[64];
    char since[64];
    char until[64];
    char workflows[1024];
    long split = 0;
    if (result)
    {
        result = worker_settings(split_at, since, until, workflows, snapshot != NULL ? snapshot : "0", &split);
    }
    if (result)
    {
        const char* capacity = getenv("CI_TIMINGS_HOSTED_CAPACITY");
        const char* capacity_source = getenv("CI_TIMINGS_CAPACITY_SOURCE");
        capacity = capacity != NULL && capacity[0] != 0 ? capacity : "-";
        capacity_source = capacity_source != NULL && capacity_source[0] != 0 ? capacity_source : "-";
        worker_system("jq -n --argjson snapshot '%s' --argjson run_limit '%ld' --argjson log_limit '%ld' --argjson request_limit '%ld' --argjson time_limit '%ld' --argjson attempt_limit '%ld' --arg split_at '%s' --arg since '%s' --arg until '%s' --arg capacity '%s' --arg capacity_source '%s' --arg workflows '%s' '{snapshot:$snapshot,run_limit:$run_limit,log_limit:$log_limit,request_limit:$request_limit,time_limit:$time_limit,attempt_limit:$attempt_limit,split_at:$split_at,since:$since,until:$until,capacity:$capacity,capacity_source:$capacity_source,workflows:$workflows}' > '%s'",
            snapshot != NULL ? snapshot : "0", worker.run_limit, worker.log_limit, worker.request_limit, worker.time_limit, worker.attempt_limit, split_at, since, until, capacity, capacity_source, workflows, worker.collection);
        worker_system(": > '%s'", worker.requests);
        worker_system(": > '%s'", worker.notes);
        worker_system(": > '%s'", worker.links);
        worker_system(": > '%s'", worker.selected);
        worker_system(": > '%s'", worker.evidence);
        worker_system("printf '[]\\n' > '%s'", worker.seen_jobs);
        char split_meta[64];
        if (split != 0)
        {
            snprintf(split_meta, sizeof(split_meta), "%ld", split);
        }
        else
        {
            snprintf(split_meta, sizeof(split_meta), "-");
        }
        worker_system("printf 'meta\\t%%s\\t%%s\\t%%s\\t%%s\\n' '%s' '%s' '%s' '%s' > '%s'", snapshot != NULL ? snapshot : "0", split_meta, getenv("CI_TIMINGS_HOSTED_CAPACITY") != NULL ? getenv("CI_TIMINGS_HOSTED_CAPACITY") : "-", getenv("CI_TIMINGS_CAPACITY_SOURCE") != NULL ? getenv("CI_TIMINGS_CAPACITY_SOURCE") : "-", worker.facts);
        char* workflow_copy = strdup(workflows);
        char* context = NULL;
        for (char* workflow = workflow_copy != NULL ? strtok_r(workflow_copy, " \t\n", &context) : NULL; workflow != NULL; workflow = strtok_r(NULL, " \t\n", &context))
        {
            const char* events = strcmp(workflow, "9700x.yml") == 0 ? "pull_request merge_group workflow_dispatch schedule push" : "all";
            const char* windows = split == 0 ? "all" : "before after";
            char* event_copy = strdup(events);
            char* event_context = NULL;
            for (char* event = event_copy != NULL ? strtok_r(event_copy, " ", &event_context) : NULL; event != NULL; event = strtok_r(NULL, " ", &event_context))
            {
                char* window_copy = strdup(windows);
                char* window_context = NULL;
                for (char* window = window_copy != NULL ? strtok_r(window_copy, " ", &window_context) : NULL; window != NULL; window = strtok_r(NULL, " ", &window_context))
                {
                    worker_list_runs(workflow, event, window, split_at, since, until, split);
                }
                free(window_copy);
            }
            free(event_copy);
        }
        free(workflow_copy);
        worker_system("jq -s 'group_by(.id) | map(max_by(.run_attempt, .updated_at)) | group_by(.collection_cohort) | map(sort_by(.created_at, .id) | reverse | to_entries | map(.value + {collection_rank:.key})) | add // [] | sort_by(.collection_rank, .collection_cohort, .id)' '%s' > '%s'", worker.selected, worker.selected_runs);
        char* listed = worker_capture("wc -l < '%s'", worker.selected);
        char* unique = worker_capture("jq 'length' '%s'", worker.selected_runs);
        if ((listed != NULL ? atol(listed) : 0) != (unique != NULL ? atol(unique) : 0))
        {
            worker_note("run-list", "Repeated run IDs were de-duplicated before collection.");
        }
        free(listed);
        free(unique);
        worker_collect(split_at, since, until, split, worker.attempt_limit);
        worker_nightly();
        char message[512];
        snprintf(message, sizeof(message), "At most %ld runs per workflow/event/time window; all reported conclusions retained. API attempts %ld/%ld, unavailable responses %ld; log reads %ld/%ld. Unread CPU/lock values remain unknown.", worker.run_limit, worker.request_count, worker.request_limit, worker.request_failed, worker.log_count, worker.log_limit);
        worker_note("collection", message);
        char notes_file[4096];
        snprintf(notes_file, sizeof(notes_file), "%s/notes.tsv", worker.output);
        char* note_lines = worker_capture("wc -l < '%s'", notes_file);
        long long lines = note_lines != NULL ? atol(note_lines) : 0;
        free(note_lines);
        char* facts_file = worker.facts;
        worker_system("awk 'NR <= 500 {print} END {if (NR > 500) printf \"note\\tcollection\\t%%d additional collection notes omitted from the summary; all remain in notes.tsv.\\n\", NR - 500}' '%s' >> '%s'", notes_file, facts_file);
        if (lines > 500)
        {
            worker_system("tail -n 1 '%s' >> '%s'", notes_file, facts_file);
        }
        worker_system("clang -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing src/buster/tools/ci/timings.c -o '%s/timings'", worker.work);
        worker_system("'%s/timings' --accounting < '%s' > '%s/summary.md'", worker.work, worker.facts, worker.output);
        worker_system("cat '%s/summary.md'", worker.output);
        worker_system("rm -rf -- '%s'", worker.work);
    }
    else if (worker.work[0] != 0)
    {
        worker_system("rm -rf -- '%s'", worker.work);
    }
    free(snapshot);
    return result;
}

static bool self_test_write(const char* path, const char* text)
{
    FILE* file = fopen(path, "wb");
    const bool written = file != NULL && fputs(text, file) >= 0;
    return file != NULL && fclose(file) == 0 && written;
}

static bool self_test_file(const char* path, const char* expected)
{
    PerfBuffer text = { 0 };
    const bool read = perf_read_file(path, &text);
    const bool same = read && perf_bytes_equal(perf_buffer_bytes(&text), perf_literal(expected));
    free(text.data);
    return same;
}

// An attempt's record: one that normalizes, and those that can't, which must claim nothing but a note.
static int worker_self_test(void)
{
    static const char run_text[] = "{\"id\":7,\"event\":\"push\",\"head_branch\":\"main\"}";
    static const char jobs_text[] = "[{\"id\":8,\"name\":\"a\\tb\",\"runner_id\":3,\"labels\":[\"x\"],\"steps\":[]}]";
    static const char facts[] = "run\t7\t2\tw.yml\tmain\tall\t-\tmain\t-\t-\t-\t-\t-\tlive\t1\njob\t8\ta b\thosted\tx\t-\t-\t-\t-\t-\t-\t1\n";
    static const char link[] = "7\t2\tw.yml\thttps://github.com/buster14a/buster/actions/runs/7/attempts/2\n";
    static const char note[] = "note\t7/2\tAttempt facts could not be normalized; attempt incomplete.\n";
    static const struct
    {
        const char* what;
        const char* run;
        const char* jobs;
        // The facts can't be written: their path is a directory.
        bool unwritable;
        bool recorded;
    } cases[] = {
        { "a whole attempt", run_text, jobs_text, false, true },
        { "a cut run", "{\"id\":7,", jobs_text, false, false },
        { "cut jobs after a whole one", run_text, "[{\"id\":8,\"steps\":[]},{\"id\":", false, false },
        { "jobs that are no array", run_text, "{\"message\":\"Bad Gateway\"}", false, false },
        { "no jobs file", run_text, NULL, false, false },
        { "facts that can't be written", run_text, jobs_text, true, false },
    };
    char work[] = "/tmp/timings-worker.XXXXXX";
    unsigned failures = mkdtemp(work) == NULL;
    char run_path[128];
    char jobs_path[128];
    snprintf(run_path, sizeof(run_path), "%s/run", work);
    snprintf(jobs_path, sizeof(jobs_path), "%s/jobs", work);
    snprintf(worker.links, sizeof(worker.links), "%s/links", work);
    snprintf(worker.notes, sizeof(worker.notes), "%s/notes", work);
    snprintf(worker.evidence, sizeof(worker.evidence), "%s/evidence", work);
    for (size_t i = 0; failures == 0 && i < sizeof(cases) / sizeof(cases[0]); i += 1)
    {
        snprintf(worker.facts, sizeof(worker.facts), "%s%s", work, cases[i].unwritable ? "" : "/facts");
        worker.normalized_runs = 0;
        worker.normalized_jobs = 0;
        unlink(jobs_path);
        const bool ready = self_test_write(run_path, cases[i].run) && (cases[i].jobs == NULL || self_test_write(jobs_path, cases[i].jobs)) &&
                           self_test_write(worker.evidence, "") && self_test_write(worker.links, "") && self_test_write(worker.notes, "") &&
                           (cases[i].unwritable || self_test_write(worker.facts, ""));
        const bool recorded = worker_record(run_path, jobs_path, "7", 2, "w.yml", 0, "live", 1, 1);
        const long counted = cases[i].recorded ? 1 : 0;
        const bool right = ready && recorded == cases[i].recorded && worker.normalized_runs == counted && worker.normalized_jobs == counted &&
                           self_test_file(worker.links, recorded ? link : "") && self_test_file(worker.notes, recorded ? "" : note) &&
                           (cases[i].unwritable || self_test_file(worker.facts, recorded ? facts : ""));
        if (!right)
        {
            fprintf(stderr, "timings-worker --self-test: FAIL: %s\n", cases[i].what);
            failures += 1;
        }
    }
    snprintf(worker.facts, sizeof(worker.facts), "%s/facts", work);
    const char* const files[] = { run_path, jobs_path, worker.facts, worker.links, worker.notes, worker.evidence };
    for (size_t i = 0; i < sizeof(files) / sizeof(files[0]); i += 1)
    {
        unlink(files[i]);
    }
    rmdir(work);
    printf("timings-worker --self-test: %zu cases, %u failures\n", sizeof(cases) / sizeof(cases[0]), failures);
    return failures == 0 ? 0 : 1;
}

int main(int argc, char** argv)
{
    int result = 2;
    if (argc == 2 && strcmp(argv[1], "--self-test") == 0)
    {
        result = worker_self_test();
    }
    else if (argc == 2)
    {
        result = worker_main(argv[1]) ? 0 : 1;
    }
    else
    {
        fputs("usage: timings-worker OUTPUT_DIRECTORY | --self-test\n", stderr);
    }
    return result;
}
