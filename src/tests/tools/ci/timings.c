// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Offline API-boundary fixtures for src/buster/tools/ci/timings-worker.c and timings.c.
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <dirent.h>
#include <errno.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static unsigned checks;
static unsigned failures;

static int sh(const char *format, ...)
{
    va_list args;
    va_start(args, format);
    char *command = NULL;
    int size = vasprintf(&command, format, args);
    va_end(args);
    int result = 1;
    if (size >= 0 && command != NULL)
    {
        int raw = system(command);
        result = raw < 0 ? 1 : WIFEXITED(raw) ? WEXITSTATUS(raw) : 128 + WTERMSIG(raw);
    }
    free(command);
    return result;
}

static void check(bool condition, const char *what)
{
    checks += 1;
    if (!condition)
    {
        failures += 1;
        fprintf(stderr, "src/tests/tools/ci/timings.c: FAIL: %s\n", what);
    }
}

static bool write_text(const char *path, const char *text)
{
    FILE *file = fopen(path, "wb");
    bool ok = file != NULL;
    if (file != NULL)
    {
        ok = fputs(text, file) >= 0;
        ok = fclose(file) == 0 && ok;
    }
    return ok;
}

// Synthetic API responses, which fake_gh serves: fixture data, not a statistics oracle. Times are seconds after
// 2026-11-03T01:00:00Z, or API_NONE for null.
#define API_BASE 1793667600L
#define API_NONE (-1000000L)

static const char* api_time(long seconds, char text[32])
{
    const time_t moment = API_BASE + seconds;
    struct tm fields;
    const bool known = seconds != API_NONE && gmtime_r(&moment, &fields) != NULL;
    snprintf(text, 32, "null");
    if (known)
    {
        strftime(text, 32, "\"%Y-%m-%dT%H:%M:%SZ\"", &fields);
    }
    return text;
}

typedef struct ApiRun ApiRun;
struct ApiRun
{
    int id;
    const char* event;
    const char* workflow;
    long created;
    long started;
    long end;
    // Null, for a run that hasn't ended, with an `end` of API_NONE.
    const char* outcome;
    int attempt;
    // The branch, or null for the event's own.
    const char* branch;
};

static void api_quoted(FILE* file, const char* name, const char* value)
{
    fprintf(file, value != NULL ? "\"%s\":\"%s\"," : "\"%s\":null,", name, value);
}

static void api_run(FILE* file, const ApiRun* run)
{
    char branch[64];
    char created[32];
    char started[32];
    char updated[32];
    const bool request = strcmp(run->event, "pull_request") == 0;
    snprintf(branch, sizeof(branch), strcmp(run->event, "merge_group") == 0 ? "gh-readonly-queue/main/pr-%d-base" : request ? "fixture-pr" : "main", run->id);
    fprintf(file, "{\"id\":%d,", run->id);
    api_quoted(file, "event", run->event);
    api_quoted(file, "workflow", run->workflow);
    api_quoted(file, "status", run->end == API_NONE ? "in_progress" : "completed");
    api_quoted(file, "conclusion", run->outcome);
    fprintf(file, "\"run_attempt\":%d,\"head_sha\":\"%040d\",", run->attempt, run->id);
    api_quoted(file, "head_branch", run->branch != NULL ? run->branch : branch);
    if (request)
    {
        fprintf(file, "\"pull_requests\":[{\"number\":%d}],", run->id == 1 ? 41 : 42);
    }
    else
    {
        fputs("\"pull_requests\":[],", file);
    }
    fprintf(file, "\"created_at\":%s,\"run_started_at\":%s,\"updated_at\":%s,\"display_title\":\"fixture\"}", api_time(run->created, created),
            api_time(run->started, started), api_time(run->end, updated));
}

typedef struct ApiStep ApiStep;
struct ApiStep
{
    const char* name;
    long start;
    long end;
    const char* outcome;
};

// What a job lacks: its start or its runner, null; its steps, null; or a machine, where it was cancelled before it was
// given one.
#define API_NO_START 1u
#define API_NO_RUNNER 2u
#define API_NO_STEPS 4u
#define API_NO_MACHINE 8u

typedef struct ApiJob ApiJob;
struct ApiJob
{
    // The run and its attempt, as .jobs' keys name them.
    const char* key;
    int id;
    const char* name;
    long start;
    long end;
    const char* outcome;
    int runner;
    // The labels' elements.
    const char* labels;
    unsigned lacks;
    ApiStep steps[8];
};

#define API_HOSTED "\"ubuntu-26.04\""

static void api_job(FILE* file, const ApiJob* job)
{
    char created[32];
    char started[32];
    char completed[32];
    fprintf(file, "{\"id\":%d,", job->id);
    api_quoted(file, "name", job->name);
    api_quoted(file, "status", job->end == API_NONE ? "in_progress" : "completed");
    api_quoted(file, "conclusion", job->outcome);
    if ((job->lacks & API_NO_RUNNER) != 0)
    {
        fputs("\"runner_id\":null,", file);
    }
    else
    {
        fprintf(file, "\"runner_id\":%d,", job->runner);
    }
    if ((job->lacks & API_NO_MACHINE) != 0)
    {
        fputs("\"runner_name\":null,\"runner_group_id\":null,", file);
    }
    fprintf(file, "\"labels\":[%s],\"created_at\":%s,\"started_at\":%s,\"completed_at\":%s,\"steps\":", job->labels, api_time(job->start - 10, created),
            api_time((job->lacks & API_NO_START) != 0 ? API_NONE : job->start, started), api_time(job->end, completed));
    if ((job->lacks & API_NO_STEPS) != 0)
    {
        fputs("null", file);
    }
    else
    {
        fputc('[', file);
        for (int i = 0; i < 8 && job->steps[i].name != NULL; i += 1)
        {
            const ApiStep* step = &job->steps[i];
            fprintf(file, "%s{\"number\":%d,", i != 0 ? "," : "", i + 1);
            api_quoted(file, "name", step->name);
            api_quoted(file, "status", step->end == API_NONE ? "in_progress" : "completed");
            api_quoted(file, "conclusion", step->outcome);
            fprintf(file, "\"started_at\":%s,\"completed_at\":%s}", api_time(step->start, started), api_time(step->end, completed));
        }
        fputc(']', file);
    }
    fputc('}', file);
}

static bool write_api(const char* path)
{
    static const ApiRun runs[] = {
        { 1, "pull_request", "9700x.yml", 0, 30, 65, "success", 2, NULL },
        { 2, "pull_request", "9700x.yml", 60, 61, 115, "cancelled", 1, NULL },
        { 3, "schedule", "9700x.yml", 120, 121, 190, "timed_out", 1, NULL },
        { 4, "merge_group", "9700x.yml", 300, 301, 350, "success", 1, NULL },
        { 5, "merge_group", "9700x.yml", 400, 401, 450, "success", 1, NULL },
        { 6, "merge_group", "9700x.yml", 500, 501, 550, "cancelled", 1, NULL },
        { 7, "pull_request", "9700x.yml", 240, 241, 250, "success", 1, NULL },
        { 8, "merge_group", "9700x.yml", 600, 601, 650, "success", 1, NULL },
        { 9, "workflow_dispatch", "publish-hosted-inputs.yml", 700, 701, 750, "failure", 1, NULL },
        { 10, "workflow_dispatch", "ci-timings.yml", 800, 801, API_NONE, NULL, 1, NULL },
        { 11, "pull_request", "build.yml", 900, 901, 950, "failure", 1, NULL },
        { 12, "merge_group", "9700x.yml", 950, 951, 951, "skipped", 1, NULL },
        { 13, "merge_group", "9700x.yml", 960, 961, 990, "success", 1, "gh-readonly-queue/merge-queue-drill/pr-13-base" },
    };
    static const ApiRun first_attempt = { 1, "pull_request", "9700x.yml", 0, 1, 20, "failure", 1, NULL };
    // Jobs of one attempt follow each other. Run 3's come after its 100 skipped ones, which fill a page.
    static const ApiJob jobs[] = {
        { "1-1", 11, "Build failed", 10, 20, "failure", 1, API_HOSTED, 0, { { "Build the compiler", 10, 20, "failure" } } },
        { "1-2", 12, "Hosted correctness", 30, 65, "success", 2, API_HOSTED, 0,
          {
              { "Report host CPU and selected compiler path", 30, 30, "success" },
              { "Build the compiler", 30, 40, "success" },
              { "Run correctness tests within the hosted CPU budget", 40, 60, "success" },
              { "Upload artifact", 60, 65, "success" },
          } },
        { "2-1", 21, "Cancelled work", 70, 115, "cancelled", 3, API_HOSTED, 0,
          {
              { "Build the compiler", 70, 90, "success" },
              { "Run correctness tests", 90, API_NONE, "cancelled" },
          } },
        { "2-1", 22, "Missing job start", 70, 100, "failure", 22, API_HOSTED, API_NO_START, { { "Compare missing timestamp", API_NONE, 90, "failure" } } },
        { "3-1", 31, "Native tests and benchmarks on Benchpress (Ryzen 7 9700X)", 130, 190, "timed_out", 31, "\"self-hosted\",\"buster-9700x\"", 0,
          {
              { "Set up runner", 130, 140, "success" },
              { "Compare compiler throughput", 140, 160, "success" },
              { "Time source corpus", 150, 170, "failure" },
              { "Attribute compiler phases", 165, 175, "timed_out" },
              { "Benchmark skipped", 175, 185, "skipped" },
          } },
        { "4-1", 41, "Queue correctness", 310, 350, "success", 41, API_HOSTED, 0, { { "Check queue correctness", 310, 350, "success" } } },
        { "5-1", 51, "Queue correctness", 410, 450, "success", 51, API_HOSTED, 0, { { "Check queue correctness", 410, 450, "success" } } },
        // The policy job's checks are run 5's first useful feedback, at 8 s; a "Keep the ..." step stays an upload (#5151).
        { "5-1", 52, "Measurement storage policy", 403, 415, "success", 52, API_HOSTED, 0,
          {
              { "Check out triggering commit", 403, 404, "success" },
              { "Keep the ledger and the report", 404, 406, "success" },
              { "Keep measurement evidence in buster-performance", 406, 408, "success" },
              { "Qualify pinned build scenarios and receipt controls", 408, 410, "success" },
              { "Qualify the pinned compiler portfolio and native pilot", 410, 411, "success" },
              { "Keep automatically loaded instructions bounded", 411, 412, "success" },
              { "Audit the head's commits that the base doesn't reach", 412, 413, "success" },
              { "Exercise Git hooks, tailnet hook and all-core gauge fixtures", 413, 415, "success" },
          } },
        { "6-1", 61, "Integration qualification", 510, 550, "failure", 61, API_HOSTED, 0, { { "Require qualification", 510, 550, "failure" } } },
        { "7-1", 71, "Skipped", 251, 250, "skipped", 0, API_HOSTED, 0, { { NULL, 0, 0, NULL } } },
        { "8-1", 81, "Queue correctness", 610, 650, "success", 81, API_HOSTED, 0, { { "Check queue correctness", 610, 650, "success" } } },
        { "9-1", 91, "Prepare", 710, 750, "failure", 91, API_HOSTED, 0, { { "Acquire toolchain inputs", 710, 750, "failure" } } },
        { "10-1", 101, "Partial reporter", 810, API_NONE, NULL, 101, API_HOSTED, 0,
          {
              { "Build report tool", 810, 820, "success" },
              { "Collect report", 820, API_NONE, NULL },
          } },
        { "11-1", 111, "Missing timestamps", 910, 950, "failure", 0, "", API_NO_START | API_NO_RUNNER | API_NO_STEPS, { { NULL, 0, 0, NULL } } },
        { "12-1", 121, "Cancelled before allocation", 952, 951, "cancelled", 0, "\"self-hosted\"", API_NO_RUNNER | API_NO_MACHINE, { { NULL, 0, 0, NULL } } },
        { "13-1", 131, "Disposable queue drill", 970, 990, "success", 131, API_HOSTED, 0, { { "Check queue drill", 970, 990, "success" } } },
    };
    FILE* file = fopen(path, "wb");
    bool ok = file != NULL;
    if (ok)
    {
        fputs("{\"runs\":[", file);
        for (size_t i = 0; i < sizeof(runs) / sizeof(runs[0]); i += 1)
        {
            fputs(i != 0 ? "," : "", file);
            api_run(file, &runs[i]);
        }
        fputs("],\"attempts\":{\"1-1\":", file);
        api_run(file, &first_attempt);
        fputs("},\"jobs\":{", file);
        for (size_t i = 0; i < sizeof(jobs) / sizeof(jobs[0]); i += 1)
        {
            const bool same = i != 0 && strcmp(jobs[i].key, jobs[i - 1].key) == 0;
            if (!same)
            {
                fprintf(file, "%s\"%s\":[", i != 0 ? "]," : "", jobs[i].key);
            }
            for (int skipped = 0; strcmp(jobs[i].key, "3-1") == 0 && skipped < 100; skipped += 1)
            {
                const ApiJob job = { "3-1", 3000 + skipped, "Skipped hardware", 151, 150, "skipped", 0, "\"self-hosted\"", 0, { { NULL, 0, 0, NULL } } };
                api_job(file, &job);
                fputc(',', file);
            }
            fputs(same ? "," : "", file);
            api_job(file, &jobs[i]);
        }
        fputs("]},\"compares\":{\"4\":\"diverged\",\"5\":\"diverged\",\"8\":\"ahead\",\"12\":\"behind\"},"
              "\"branches\":{\"4\":\"same\",\"5\":\"missing\",\"12\":\"moved\"},"
              "\"nightly\":\"## Nightly main measurements: cycle 2026-11-03\\n"
              "Carried over: 3 states; the oldest is `fixture`, committed 12.5 hours ago.\\n"
              "Outstanding code coverage: 8 unmeasured states (3 retryable, 5 blocked or failed); the oldest is `blocked-fixture`, committed 192.5 hours ago.\\n"
              "Capacity: 4 code states a day arrived; 2 completed per cycle.\\n\"}\n",
              file);
        ok = fclose(file) == 0;
    }
    return ok;
}

static const char fake_gh[] =
    "#!/usr/bin/env bash\n"
    "set -euo pipefail\n"
    "[[ \"$1\" == api && \"$#\" == 2 ]]\n"
    "endpoint=$2\n"
    "printf '%s\\n' \"$endpoint\" >> \"$TIMINGS_FIXTURE_CALLS\"\n"
    "if [[ \"$endpoint\" =~ workflows/([^/]+)/runs\\?per_page=([0-9]+) ]]; then\n"
    "    workflow=${BASH_REMATCH[1]} limit=${BASH_REMATCH[2]} event=all lower=- upper=-\n"
    "    if [[ \"$endpoint\" =~ \\&event=([^\\&]+) ]]; then event=${BASH_REMATCH[1]}; fi\n"
    "    if [[ \"$endpoint\" =~ \\&created=([^\\&]+) ]]; then\n"
    "        bounds=${BASH_REMATCH[1]}\n"
    "        case \"$bounds\" in\n"
    "            '>='*) lower=${bounds:2} ;;\n"
    "            '<='*) upper=${bounds:2} ;;\n"
    "            *..*) lower=${bounds%%..*}; upper=${bounds#*..} ;;\n"
    "            *) echo 'unexpected created filter' >&2; exit 1 ;;\n"
    "        esac\n"
    "    fi\n"
    "    jq --arg workflow \"$workflow\" --arg event \"$event\" --arg lower \"$lower\" --arg upper \"$upper\" --argjson limit \"$limit\" '[.runs[] | select(.workflow == $workflow and ($event == \"all\" or .event == $event)) | select(($lower == \"-\" or .created_at >= $lower) and ($upper == \"-\" or .created_at <= $upper))] | sort_by(.created_at) | reverse | {total_count:length,workflow_runs:.[:$limit]}' \"$TIMINGS_FIXTURE_API\"\n"
    "elif [[ \"$endpoint\" =~ runs/([0-9]+)/attempts/([0-9]+)/jobs\\?per_page=100\\&page=([0-9]+)$ ]]; then\n"
    "    run=${BASH_REMATCH[1]} attempt=${BASH_REMATCH[2]} page=${BASH_REMATCH[3]}\n"
    "    if [[ \"$run\" == 9 && ! -e \"$TIMINGS_FIXTURE_STATE/retried\" ]]; then touch \"$TIMINGS_FIXTURE_STATE/retried\"; printf '{\"message\":\"Bad Gateway\",\"status\":\"502\"}\\n'; exit 1; fi\n"
    "    if [[ \"$run\" == 11 ]]; then printf '{\"message\":\"Bad Gateway\",\"status\":\"502\"}\\n'; exit 1; fi\n"
    "    jq --arg key \"$run-$attempt\" --argjson page \"$page\" '.jobs[$key] // [] | {total_count:length,jobs:.[(($page-1)*100):($page*100)]}' \"$TIMINGS_FIXTURE_API\"\n"
    "elif [[ \"$endpoint\" =~ runs/([0-9]+)/attempts/([0-9]+)$ ]]; then\n"
    "    jq --arg key \"${BASH_REMATCH[1]}-${BASH_REMATCH[2]}\" '.attempts[$key]' \"$TIMINGS_FIXTURE_API\"\n"
    "elif [[ \"$endpoint\" =~ compare/([0-9a-f]{40})\\.\\.\\.main$ ]]; then\n"
    "    sha=${BASH_REMATCH[1]}\n"
    "    run=$(jq -r --arg sha \"$sha\" '.runs[] | select(.head_sha == $sha) | .id' \"$TIMINGS_FIXTURE_API\")\n"
    "    if [[ \"$run\" == 6 ]]; then printf '{\"message\":\"Bad Gateway\",\"status\":\"502\"}\\n'; exit 1; fi\n"
    "    if [[ \"$run\" == 12 && \"$(grep -Fc \"$endpoint\" \"$TIMINGS_FIXTURE_CALLS\")\" -gt 1 ]]; then printf '{\"status\":\"ahead\"}\\n'; exit 0; fi\n"
    "    jq --arg run \"$run\" '{status:.compares[$run]}' \"$TIMINGS_FIXTURE_API\"\n"
    "elif [[ \"$endpoint\" =~ branches/gh-readonly-queue%2Fmain%2Fpr-([0-9]+)-base$ ]]; then\n"
    "    run=${BASH_REMATCH[1]}\n"
    "    if [[ \"$run\" == 5 ]]; then printf '{\"message\":\"Not Found\",\"status\":\"404\"}\\n'; exit 1; fi\n"
    "    jq --argjson run \"$run\" 'if $run == 12 then {commit:{sha:\"ffffffffffffffffffffffffffffffffffffffff\"}} else .runs[] | select(.id == $run) | {commit:{sha:.head_sha}} end' \"$TIMINGS_FIXTURE_API\"\n"
    "elif [[ \"$endpoint\" =~ jobs/([0-9]+)/logs$ ]]; then\n"
    "    case \"${BASH_REMATCH[1]}\" in\n"
    "        12) printf '%s\\n' '2026-11-03T01:00:30.0000000Z model name : Fixture Hosted CPU' '2026-11-03T01:00:30.0000000Z $(false) this untrusted line is never executed' ;;\n"
    "        31) printf '%s\\n' \"2026-11-03T01:02:10.1000000Z ##[group]Run '/usr/local/libexec/buster-9700x/job-started.sh'\" '2026-11-03T01:02:15.9000000Z buster-9700x: this job has the machine' '2026-11-03T01:03:09.9000000Z buster-9700x: gave the machine back' '2026-11-03T01:02:16.0000000Z cpu model: Fixture Hardware CPU' ;;\n"
    "        *) echo 'unexpected log request' >&2; exit 1 ;;\n"
    "    esac\n"
    "elif [[ \"$endpoint\" == 'repos/buster14a/buster-performance/contents/nightly/reports?ref=nightly-ledger' ]]; then\n"
    "    printf '[{\"type\":\"file\",\"name\":\"2026-11-03.md\"}]\\n'\n"
    "elif [[ \"$endpoint\" == 'repos/buster14a/buster-performance/contents/nightly/reports/2026-11-03.md?ref=nightly-ledger' ]]; then\n"
    "    jq '{encoding:\"base64\",content:(.nightly|@base64)}' \"$TIMINGS_FIXTURE_API\"\n"
    "else\n"
    "    echo \"unexpected gh invocation: $endpoint\" >&2\n"
    "    exit 1\n"
    "fi\n";

int main(void)
{
    char work[] = "/tmp/timings-fixture-XXXXXX";
    if (mkdtemp(work) == NULL)
    {
        return 1;
    }
    char *base = work;
    char timings[512];
    char sanitized[512];
    char worker_tool[512];
    char api[512];
    char calls[512];
    char bin[512];
    char gh_path[512];
    char report[512];
    char facts[512];
    snprintf(timings, sizeof(timings), "%s/timings", base);
    snprintf(sanitized, sizeof(sanitized), "%s/timings-sanitize", base);
    snprintf(worker_tool, sizeof(worker_tool), "%s/timings-worker", base);
    snprintf(api, sizeof(api), "%s/api.json", base);
    snprintf(calls, sizeof(calls), "%s/calls", base);
    snprintf(bin, sizeof(bin), "%s/bin", base);
    snprintf(gh_path, sizeof(gh_path), "%s/gh", bin);
    snprintf(report, sizeof(report), "%s/report", base);
    snprintf(facts, sizeof(facts), "%s/facts.tsv", report);
    check(sh("clang -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing src/buster/tools/ci/timings.c -o '%s'", timings) == 0, "compile timings");
    check(sh("'%s' --self-test", timings) == 0, "timings --self-test");
    check(sh("'%s' --accounting-self-test", timings) == 0, "timings --accounting-self-test");
    check(sh("clang -std=c17 -O1 -g -Wall -Wextra -Werror -fno-strict-aliasing -fsanitize=address,undefined -fno-sanitize-recover=all src/buster/tools/ci/timings.c -o '%s'", sanitized) == 0, "compile timings sanitizer");
    check(sh("ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=halt_on_error=1 '%s' --accounting-self-test", sanitized) == 0, "sanitized accounting self-test");
    char wavefront_phases[512];
    char wavefront_cut[512];
    snprintf(wavefront_phases, sizeof(wavefront_phases), "%s/wavefront-phases", base);
    snprintf(wavefront_cut, sizeof(wavefront_cut), "%s/wavefront-cuts", base);
    check(sh("printf '%%s\\n' 'Read the wavefront corpora from the offline bundle' 'Run the wavefront gates' "
            "\"Preserve the failed wavefront gates' logs and reproducers\" 'Acquire missing wavefront inputs once and check each as the item reads it' | "
            "'%s' --classify > '%s'", timings, wavefront_phases) == 0, "classify wavefront gates steps");
    check(sh("cut -f 1 '%s' > '%s' && printf 'setup\\ncorrectness\\nupload\\nsetup\\n' | cmp - '%s'",
            wavefront_phases, wavefront_cut, wavefront_cut) == 0, "wavefront gates step phases");
    check(sh("grep -qxF \"      - name: Read the wavefront corpora from the offline bundle\" .github/workflows/drawn.yml && "
            "grep -qxF '      - name: Run the wavefront gates' .github/workflows/drawn.yml && "
            "grep -qxF \"      - name: Preserve the failed wavefront gates' logs and reproducers\" .github/workflows/drawn.yml") == 0,
          "drawn workflow holds the wavefront steps");
    check(sh("printf '%%s\\n' \"Build the wavefront gates' runner\" "
            "'Report sanitizer host kernel, CPU, seccomp and ptrace state of the wavefront item' "
            "\"Set fatal sanitizer policy and verify the wavefront item's detector\" "
            "'Run the wavefront gates under MemorySanitizer' "
            "'Run the wavefront gates under ThreadSanitizer on the two-thread pipeline' "
            "'Reject every unexpected sanitizer diagnostic of the wavefront gates' | "
            "'%s' --classify > '%s'", timings, wavefront_phases) == 0, "classify wavefront sanitizer steps");
    check(sh("cut -f 1 '%s' > '%s' && printf 'setup\\nsetup\\nsetup\\ncorrectness\\ncorrectness\\ncorrectness\\n' | cmp - '%s'",
            wavefront_phases, wavefront_cut, wavefront_cut) == 0, "wavefront sanitizer step phases");
    check(sh("grep -qxF \"      - name: Build the wavefront gates' runner\" .github/workflows/drawn.yml && "
            "grep -qxF '      - name: Report sanitizer host kernel, CPU, seccomp and ptrace state of the wavefront item' .github/workflows/drawn.yml && "
            "grep -qxF \"      - name: Set fatal sanitizer policy and verify the wavefront item's detector\" .github/workflows/drawn.yml && "
            "grep -qxF '      - name: Run the wavefront gates under MemorySanitizer' .github/workflows/drawn.yml && "
            "grep -qxF '      - name: Run the wavefront gates under ThreadSanitizer on the two-thread pipeline' .github/workflows/drawn.yml && "
            "grep -qxF '      - name: Reject every unexpected sanitizer diagnostic of the wavefront gates' .github/workflows/drawn.yml") == 0,
          "drawn workflow holds the wavefront sanitizer steps");
    check(sh("clang -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing src/buster/tools/ci/timings-worker.c -o '%s'", worker_tool) == 0, "compile timings-worker");
    check(sh("'%s' --self-test", worker_tool) == 0, "timings-worker --self-test");
    check(write_api(api), "generate API fixture");
    check(sh("mkdir -p '%s'", bin) == 0, "create bin directory");
    check(write_text(gh_path, fake_gh), "write fake gh");
    check(chmod(gh_path, 0755) == 0, "chmod fake gh");
    char path[4096];
    const char *old_path = getenv("PATH");
    snprintf(path, sizeof(path), "%s:%s", bin, old_path != NULL ? old_path : "/usr/bin:/bin");
    setenv("PATH", path, 1);
    setenv("GITHUB_REPOSITORY", "buster14a/buster", 1);
    setenv("TIMINGS_FIXTURE_API", api, 1);
    setenv("TIMINGS_FIXTURE_CALLS", calls, 1);
    setenv("TIMINGS_FIXTURE_STATE", base, 1);
    setenv("CI_TIMINGS_NOW", "1793668600", 1);
    setenv("CI_TIMINGS_RUN_LIMIT", "10", 1);
    setenv("CI_TIMINGS_SPLIT_AT", "2026-11-03T01:03:00Z", 1);
    setenv("CI_TIMINGS_WORKFLOWS", "9700x.yml build.yml publish-hosted-inputs.yml ci-timings.yml", 1);
    setenv("CI_TIMINGS_MAX_SECONDS", "600", 1);
    setenv("CI_TIMINGS_LOG_LIMIT", "24", 1);
    check(sh("'%s' '%s' > '%s/stdout'", worker_tool, report, base) == 0, "worker main collection");
    check(sh("awk -F '\\t' '$1==\"run\"&&$2==1&&$3==1&&$6==\"before\"&&$10==\"failure\" {found=1} END {exit !found}' '%s'", facts) == 0, "before failure attempt");
    check(sh("awk -F '\\t' '$1==\"run\"&&$2==1&&$3==2&&$10==\"success\" {found=1} END {exit !found}' '%s'", facts) == 0, "after success attempt");
    check(sh("awk -F '\\t' '$1==\"run\"&&$2==7&&$6==\"after\" {found=1} END {exit !found}' '%s'", facts) == 0, "run 7 after");
    check(sh("awk -F '\\t' '$1==\"run\"&&$2==2&&$10==\"cancelled\"&&$14==\"superseded-possible\" {found=1} END {exit !found}' '%s'", facts) == 0, "superseded PR");
    check(sh("awk -F '\\t' '$1==\"run\"&&$2==3&&$10==\"timed_out\"&&$15==1 {found=1} END {exit !found}' '%s'", facts) == 0, "timed out attempt");
    check(sh("awk -F '\\t' '$1==\"run\"&&$2==4&&$14==\"live\" {found=1} END {exit !found}' '%s'", facts) == 0, "live branch");
    check(sh("awk -F '\\t' '$1==\"run\"&&$2==5&&$14==\"invalidated\" {found=1} END {exit !found}' '%s'", facts) == 0, "invalidated branch");
    check(sh("awk -F '\\t' '$1==\"run\"&&$2==8&&$14==\"merged\" {found=1} END {exit !found}' '%s'", facts) == 0, "merged branch");
    check(sh("awk -F '\\t' '$1==\"run\"&&$2==13&&$5==\"other\"&&$14==\"unknown\" {found=1} END {exit !found}' '%s'", facts) == 0, "other queue branch");
    check(sh("awk -F '\\t' '$1==\"job\"&&$2==131&&$4==\"hosted\" {found=1} END {exit !found}' '%s'", facts) == 0, "hosted job");
    check(sh("awk -F '\\t' '$1==\"run\"&&$2==11&&$15==0 {found=1} END {exit !found}' '%s'", facts) == 0, "failed attempt incomplete");
    check(sh("awk -F '\\t' '$1==\"job\"&&$2==101&&$7==\"in_progress\"&&$11==\"-\" {found=1} END {exit !found}' '%s'", facts) == 0, "in-progress job");
    check(sh("awk -F '\\t' '$1==\"job\"&&$2==3000&&$4==\"none\"&&$8==\"skipped\" {found=1} END {exit !found}' '%s'", facts) == 0, "skipped job");
    check(sh("awk -F '\\t' '$1==\"job\"&&$2==121&&$4==\"none\"&&$8==\"cancelled\" {found=1} END {exit !found}' '%s'", facts) == 0, "cancelled no runner");
    check(sh("awk -F '\\t' '$1==\"job\"&&$2==22&&$4==\"hosted\"&&$10==\"-\" {found=1} END {exit !found}' '%s'", facts) == 0, "missing job start");
    check(sh("awk -F '\\t' '$1==\"job\"&&$2==12&&$6==\"Fixture Hosted CPU\" {found=1} END {exit !found}' '%s'", facts) == 0, "CPU evidence");
    check(sh("test \"$(awk -F '\\t' '$1==\"job\" {n++} END {print n}' '%s')\" -eq 115", facts) == 0, "115 jobs");
    check(sh("test \"$(awk -F '\\t' '$1==\"step\"&&($3~/^Compare /||$3~/^Time /||$3~/^Attribute /) {n++} END {print n}' '%s')\" -eq 4", facts) == 0, "four checked steps");
    check(sh("grep -Fq 'https://github.com/buster14a/buster/actions/runs/1/attempts/1' '%s/run-links.tsv'", report) == 0, "run link");
    check(sh("grep -Fq 'Carried over: 3 states;' '%s/notes.tsv'", report) == 0, "nightly carried note");
    check(sh("grep -Fq 'Outstanding code coverage: 8 unmeasured states (3 retryable, 5 blocked or failed);' '%s/notes.tsv'", report) == 0, "nightly coverage note");
    check(sh("grep -Fq 'unknown' '%s/summary.md'", report) == 0, "summary unknown");
    check(sh("grep -Eq '^\\| \\[5\\]\\([^)]*\\) \\| [^|]* \\| [^|]* \\| [^|]* \\| [^|]* \\| 8 \\| 50 \\|' '%s/summary.md'", report) == 0, "policy feedback row");
    check(sh("grep -Fq 'jobs-9-1-1' '%s/requests.tsv'", report) == 0, "retry request row");
    check(sh("test \"$(grep -Fc 'runs/9/attempts/1/jobs' '%s')\" -eq 2", calls) == 0, "run 9 retried");
    check(sh("test \"$(grep -Fc 'runs/11/attempts/1/jobs' '%s')\" -eq 2", calls) == 0, "run 11 retried");
    check(sh("test \"$(grep -Fc 'runs/3/attempts/1/jobs' '%s')\" -eq 2", calls) == 0, "run 3 retried");
    check(sh("test ! -e '%s/job.log' && test ! -e '%s/job-12-log.json'", report, report) == 0, "logs not retained");
    check(sh("cp '%s' '%s/calls-before-replay'", calls, base) == 0, "save calls");
    setenv("CI_TIMINGS_REPLAY", report, 1);
    char replayed[512];
    snprintf(replayed, sizeof(replayed), "%s/replayed", base);
    check(sh("'%s' '%s' > /dev/null", worker_tool, replayed) == 0, "replay collection");
    check(sh("cmp '%s' '%s/calls-before-replay'", calls, base) == 0, "replay makes no calls");
    unsetenv("CI_TIMINGS_REPLAY");
    char facts_expected[512];
    char facts_actual[512];
    snprintf(facts_expected, sizeof(facts_expected), "%s/facts-expected", base);
    snprintf(facts_actual, sizeof(facts_actual), "%s/facts-actual", base);
    check(sh("awk -F '\\t' '$1!=\"note\"' '%s' > '%s'", facts, facts_expected) == 0, "expected facts");
    check(sh("awk -F '\\t' '$1!=\"note\"' '%s/facts.tsv' > '%s'", replayed, facts_actual) == 0, "replayed facts");
    check(sh("cmp '%s' '%s'", facts_expected, facts_actual) == 0, "replay reproduces facts");
    check(sh("CI_TIMINGS_LOG_LIMIT=0 CI_TIMINGS_WORKFLOWS=build.yml '%s' '%s' > /dev/null", worker_tool, report) == 0, "reuse output");
    check(sh("test ! -e '%s/job-12-evidence.json' && test ! -e '%s/jobs-1-2-1.json'", report, report) == 0, "reuse clears artifacts");
    check(sh("CI_TIMINGS_MAX_REQUESTS=1 CI_TIMINGS_WORKFLOWS=9700x.yml '%s' '%s/bounded' > /dev/null", worker_tool, base) == 0, "bounded collection");
    check(sh("grep -Fq 'budget exhausted' '%s/bounded/notes.tsv' && test -s '%s/bounded/summary.md'", base, base) == 0, "bounded partial report");
    check(sh("CI_TIMINGS_MAX_REQUESTS=14 CI_TIMINGS_WORKFLOWS=9700x.yml '%s' '%s/shared' > /dev/null", worker_tool, base) == 0, "shared budget collection");
    check(sh("test \"$(grep -c '^runs-' '%s/shared/requests.tsv')\" -eq 10", base) == 0, "ten bounded read cohorts");
    check(sh("for read in jobs-13-1-1 jobs-7-1-1 jobs-2-1-1 jobs-3-1-1; do awk -F '\\t' -v read=\"$read\" '$1==read && $2==1 && $3==\"ok\" {found=1} END {exit !found}' '%s/shared/requests.tsv' || exit 1; done", base) == 0, "newest runs read first");
    check(sh("jq -e '[.[] | select(.collection_rank == 0) | .id] == [13, 7, 2, 3]' '%s/shared/selected-runs.json' > /dev/null", base) == 0, "rank order");
    check(sh("CI_TIMINGS_ATTEMPT_LIMIT=1 CI_TIMINGS_REPLAY='%s' '%s' '%s/attempt-bound' > /dev/null", replayed, worker_tool, base) == 0, "attempt bound replay");
    check(sh("awk -F '\\t' '$1==\"run\"&&$2==1&&$3==2&&$15==0 {found=1} END {exit !found}' '%s/attempt-bound/facts.tsv'", base) == 0, "truncated attempt incomplete");
    check(sh("CI_TIMINGS_HOSTED_CAPACITY=500 CI_TIMINGS_CAPACITY_SOURCE=- '%s' '%s/no-source' > /dev/null 2>&1", worker_tool, base) != 0, "unverified capacity refused");
    // No split is the all cohort, not an invented after window (#5470's fixed local receipt).
    unsetenv("CI_TIMINGS_SPLIT_AT");
    char no_split[512];
    char no_split_calls[512];
    char no_split_state[512];
    snprintf(no_split, sizeof(no_split), "%s/no-split", base);
    snprintf(no_split_calls, sizeof(no_split_calls), "%s/calls-no-split", base);
    snprintf(no_split_state, sizeof(no_split_state), "%s/no-split-state", base);
    check(sh("mkdir -p '%s'", no_split_state) == 0, "create no-split fixture state");
    setenv("TIMINGS_FIXTURE_CALLS", no_split_calls, 1);
    setenv("TIMINGS_FIXTURE_STATE", no_split_state, 1);
    check(sh("'%s' '%s' > /dev/null", worker_tool, no_split) == 0, "no-split collection");
    check(sh("grep -Fq 'No before/after split was supplied' '%s/summary.md'", no_split) == 0, "no-split summary");
    check(sh("awk -F '\\t' '$1==\"run\"&&$2==1&&$6==\"all\" {found=1} END {exit !found}' '%s/facts.tsv'", no_split) == 0, "no-split all cohort");
    check(sh("'%s' < /dev/null > '%s/empty-legacy.md'", timings, base) == 0, "empty legacy report");
    check(sh("printf 'invalid\\n' | '%s' --accounting > '%s/invalid.md' 2> /dev/null", timings, base) != 0, "invalid facts refused");
    check(sh("test ! -s '%s/invalid.md'", base) == 0, "invalid facts output empty");
    sh("rm -rf '%s'", base);
    if (failures != 0)
    {
        fprintf(stderr, "src/tests/tools/ci/timings.c: %u failures\n", failures);
    }
    else
    {
        printf("timings collection: %u fixture checks passed\n", checks);
    }
    return failures != 0 ? 1 : 0;
}
