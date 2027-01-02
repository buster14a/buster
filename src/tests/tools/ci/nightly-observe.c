// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Fixed API responses exercise bounded collection without network or hardware (src/tests/tools/ci/nightly-observe.c).
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <regex.h>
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

static char work[PATH_MAX];
static char fixtures[PATH_MAX];
static char snapshot_value[64];

static void fail(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    fputs("nightly-observe fixture: ", stderr);
    vfprintf(stderr, format, arguments);
    fputc('\n', stderr);
    va_end(arguments);
    exit(1);
}

static int run(const char* format, ...)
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

static void run_checked(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    char* command = NULL;
    int size = vasprintf(&command, format, arguments);
    va_end(arguments);
    if (size < 0 || command == NULL || run("%s", command) != 0)
    {
        fail("command failed: %s", command != NULL ? command : "");
    }
    free(command);
}

static char* capture(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    char* command = NULL;
    int size = vasprintf(&command, format, arguments);
    va_end(arguments);
    char* result = NULL;
    if (size >= 0 && command != NULL)
    {
        FILE* pipe = popen(command, "r");
        if (pipe != NULL)
        {
            size_t capacity = 4096;
            size_t length = 0;
            result = malloc(capacity + 1);
            bool ok = result != NULL;
            while (ok)
            {
                if (length == capacity)
                {
                    capacity *= 2;
                    char* grown = realloc(result, capacity + 1);
                    ok = grown != NULL;
                    if (ok)
                    {
                        result = grown;
                    }
                }
                if (ok)
                {
                    size_t got = fread(result + length, 1, capacity - length, pipe);
                    length += got;
                    if (got == 0)
                    {
                        break;
                    }
                }
            }
            if (ok && result != NULL)
            {
                while (length > 0 && (result[length - 1] == '\n' || result[length - 1] == '\r'))
                {
                    result[--length] = 0;
                }
                result[length] = 0;
            }
            else
            {
                free(result);
                result = NULL;
            }
            (void)pclose(pipe);
        }
    }
    free(command);
    return result;
}

static bool write_file(const char* path, const char* text)
{
    FILE* file = fopen(path, "wb");
    bool ok = file != NULL;
    if (file != NULL)
    {
        ok = fputs(text, file) >= 0 && fclose(file) == 0 && ok;
    }
    return ok;
}

static bool write_executable(const char* path, const char* text)
{
    return write_file(path, text) && chmod(path, 0755) == 0;
}

static bool truncate_file(const char* path)
{
    return write_file(path, "");
}

static char* slurp(const char* path)
{
    FILE* file = fopen(path, "rb");
    char* data = NULL;
    if (file != NULL)
    {
        if (fseek(file, 0, SEEK_END) == 0)
        {
            long length = ftell(file);
            if (length >= 0 && fseek(file, 0, SEEK_SET) == 0)
            {
                data = malloc((size_t)length + 1);
                if (data != NULL)
                {
                    size_t got = fread(data, 1, (size_t)length, file);
                    data[got] = 0;
                }
            }
        }
        fclose(file);
    }
    return data;
}

static bool nonempty_file(const char* path)
{
    struct stat info;
    return stat(path, &info) == 0 && info.st_size > 0;
}

static bool files_equal(const char* left, const char* right)
{
    char* a = slurp(left);
    char* b = slurp(right);
    bool same = a != NULL && b != NULL && strcmp(a, b) == 0;
    free(a);
    free(b);
    return same;
}

static bool file_contains(const char* path, const char* needle)
{
    char* data = slurp(path);
    bool found = data != NULL && strstr(data, needle) != NULL;
    free(data);
    return found;
}

static bool workflow_observer_paths(const char* workflow, char* executable, size_t executable_capacity,
    char* invoked, size_t invoked_capacity, char* output, size_t output_capacity)
{
    char* text = slurp(workflow);
    bool ok = false;
    if (text != NULL)
    {
        regex_t expression;
        static const char pattern[] =
            "src/buster/tools/ci/nightly-observe\\.c -o \"([^\"\n]+)\"\n[ \t]*\"([^\"\n]+)\" \"([^\"\n]+)\"";
        if (regcomp(&expression, pattern, REG_EXTENDED | REG_NEWLINE) == 0)
        {
            regmatch_t matches[4];
            if (regexec(&expression, text, 4, matches, 0) == 0 &&
                matches[1].rm_so >= 0 && matches[2].rm_so >= 0 && matches[3].rm_so >= 0)
            {
                const regmatch_t* groups[3] = { &matches[1], &matches[2], &matches[3] };
                char* destinations[3] = { executable, invoked, output };
                size_t capacities[3] = { executable_capacity, invoked_capacity, output_capacity };
                ok = true;
                for (size_t i = 0; i < 3; i += 1)
                {
                    size_t length = (size_t)(groups[i]->rm_eo - groups[i]->rm_so);
                    ok = ok && length > 0 && length < capacities[i];
                    if (ok)
                    {
                        memcpy(destinations[i], text + groups[i]->rm_so, length);
                        destinations[i][length] = 0;
                    }
                }
            }
            regfree(&expression);
        }
        free(text);
    }
    return ok;
}

static bool runner_temp_path(const char* path, char* output, size_t capacity, const char* runner_temp)
{
    static const char prefix[] = "$RUNNER_TEMP/";
    bool ok = strncmp(path, prefix, strlen(prefix)) == 0;
    if (ok)
    {
        int length = snprintf(output, capacity, "%s/%s", runner_temp, path + strlen(prefix));
        ok = length > 0 && (size_t)length < capacity;
    }
    return ok;
}

static bool regex_matches(const char* text, const char* pattern)
{
    regex_t expression;
    bool ok = regcomp(&expression, pattern, REG_EXTENDED | REG_NEWLINE) == 0;
    if (ok)
    {
        ok = regexec(&expression, text, 0, NULL, 0) == 0;
        regfree(&expression);
    }
    return ok;
}

static void expect_file(const char* path, const char* pattern, const char* message)
{
    char* data = slurp(path);
    if (data == NULL || !regex_matches(data, pattern))
    {
        fail("%s: %s", message, pattern);
    }
    free(data);
}

static void expect_file_contains(const char* path, const char* needle, const char* message)
{
    if (!file_contains(path, needle))
    {
        fail("%s: %s", message, needle);
    }
}

static void expect_file_not_matching(const char* path, const char* pattern, const char* message)
{
    char* data = slurp(path);
    if (data != NULL && regex_matches(data, pattern))
    {
        fail("%s matched forbidden %s", message, pattern);
    }
    free(data);
}

static char* replace_all(const char* text, const char* old, const char* replacement)
{
    size_t old_length = strlen(old);
    size_t new_length = strlen(replacement);
    size_t count = 0;
    const char* at = text;
    while ((at = strstr(at, old)) != NULL)
    {
        count += 1;
        at += old_length;
    }
    size_t length = strlen(text);
    char* result = malloc(length - count * old_length + count * new_length + 1);
    if (result == NULL)
    {
        fail("out of memory");
    }
    char* out = result;
    at = text;
    const char* hit = strstr(at, old);
    while (hit != NULL)
    {
        size_t chunk = (size_t)(hit - at);
        memcpy(out, at, chunk);
        out += chunk;
        memcpy(out, replacement, new_length);
        out += new_length;
        at = hit + old_length;
        hit = strstr(at, old);
    }
    strcpy(out, at);
    return result;
}

static char* replace_once(const char* text, const char* old, const char* replacement)
{
    const char* hit = strstr(text, old);
    if (hit == NULL)
    {
        fail("replacement source missing: %s", old);
    }
    size_t prefix = (size_t)(hit - text);
    size_t suffix_length = strlen(hit + strlen(old));
    char* result = malloc(prefix + strlen(replacement) + suffix_length + 1);
    if (result == NULL)
    {
        fail("out of memory");
    }
    memcpy(result, text, prefix);
    strcpy(result + prefix, replacement);
    strcat(result, hit + strlen(old));
    return result;
}

static void write_replaced(const char* destination, const char* source, const char* old, const char* replacement)
{
    char* changed = replace_all(source, old, replacement);
    if (!write_file(destination, changed))
    {
        fail("cannot write %s", destination);
    }
    free(changed);
}

static size_t count_lines_starting(const char* path, const char* prefix)
{
    char* data = slurp(path);
    size_t count = 0;
    if (data != NULL)
    {
        size_t length = strlen(prefix);
        char* at = data;
        while (*at != 0)
        {
            if (strncmp(at, prefix, length) == 0)
            {
                count += 1;
            }
            char* newline = strchr(at, '\n');
            if (newline == NULL)
            {
                break;
            }
            at = newline + 1;
        }
    }
    free(data);
    return count;
}

static size_t count_lines_containing(const char* path, const char* needle)
{
    char* data = slurp(path);
    size_t count = 0;
    if (data != NULL)
    {
        char* at = data;
        while (*at != 0)
        {
            char* newline = strchr(at, '\n');
            if (newline != NULL)
            {
                *newline = 0;
            }
            if (strstr(at, needle) != NULL)
            {
                count += 1;
            }
            if (newline == NULL)
            {
                break;
            }
            *newline = '\n';
            at = newline + 1;
        }
    }
    free(data);
    return count;
}

static size_t count_occurrences(const char* text, const char* needle)
{
    size_t count = 0;
    size_t length = strlen(needle);
    const char* at = text;
    while ((at = strstr(at, needle)) != NULL)
    {
        count += 1;
        at += length;
    }
    return count;
}

static bool calls_only_sleep_or_endpoint(const char* path)
{
    char* data = slurp(path);
    bool ok = data != NULL;
    if (data != NULL)
    {
        char* at = data;
        while (*at != 0)
        {
            char* newline = strchr(at, '\n');
            if (newline != NULL)
            {
                *newline = 0;
            }
            if (strcmp(at, "sleep 1") != 0 && strncmp(at, "repos/", 6) != 0)
            {
                ok = false;
            }
            if (newline == NULL || !ok)
            {
                break;
            }
            at = newline + 1;
        }
    }
    free(data);
    return ok;
}

static void inside_fixtures_zip(const char* directory, const char* archive, const char* member)
{
    run_checked("cd '%s' && zip -q '%s' %s", directory, archive, member);
}

static void write_campaign_jobs(const char* path, bool rerun)
{
    FILE* file = fopen(path, "wb");
    if (file == NULL)
    {
        fail("cannot write %s", path);
    }
    const char* job0_conclusion = rerun ? "failure" : "success";
    const char* job0_start = rerun ? "2026-11-26T06:36:00Z" : "2026-11-26T07:05:00Z";
    const char* job0_end = rerun ? "2026-11-26T06:38:00Z" : "2026-11-26T07:10:00Z";
    const char* last_conclusion = rerun ? "failure" : "success";
    const char* last_start = rerun ? "2026-11-26T06:30:00Z" : "2026-11-26T06:54:00Z";
    const char* last_end = rerun ? "2026-11-26T06:35:00Z" : "2026-11-26T07:00:00Z";
    fprintf(file,
        "{\"total_count\":6,\"jobs\":["
        "{\"id\":1001,\"run_id\":700,\"run_attempt\":1,\"status\":\"completed\",\"conclusion\":\"%s\","
        "\"name\":\"Native tests and benchmarks on Benchpress (Ryzen 7 9700X)\","
        "\"started_at\":\"%s\",\"completed_at\":\"%s\"},"
        "{\"id\":1100,\"run_id\":700,\"run_attempt\":1,\"status\":\"completed\",\"conclusion\":\"success\","
        "\"name\":\"Prepare native campaign on Benchpress (Ryzen 7 9700X)\","
        "\"started_at\":\"2026-11-26T01:20:00Z\",\"completed_at\":\"2026-11-26T01:30:00Z\"},"
        "{\"id\":1101,\"run_id\":700,\"run_attempt\":1,\"status\":\"completed\",\"conclusion\":\"success\","
        "\"name\":\"Native measurement block (machine)\","
        "\"started_at\":\"2026-11-26T02:00:00Z\",\"completed_at\":\"2026-11-26T02:01:00Z\"},"
        "{\"id\":1102,\"run_id\":700,\"run_attempt\":1,\"status\":\"completed\",\"conclusion\":\"success\","
        "\"name\":\"Native measurement block (object)\","
        "\"started_at\":\"2026-11-26T02:01:00Z\",\"completed_at\":\"2026-11-26T02:02:00Z\"},"
        "{\"id\":1104,\"run_id\":700,\"run_attempt\":1,\"status\":\"completed\",\"conclusion\":\"success\","
        "\"name\":\"Native measurement block (wavefront)\","
        "\"started_at\":\"2026-11-26T02:02:00Z\",\"completed_at\":\"2026-11-26T02:03:00Z\"},"
        "{\"id\":1103,\"run_id\":700,\"run_attempt\":1,\"status\":\"completed\",\"conclusion\":\"%s\","
        "\"name\":\"Native measurement block (backend)\","
        "\"started_at\":\"%s\",\"completed_at\":\"%s\"}]}\n",
        job0_conclusion, job0_start, job0_end, last_conclusion, last_start, last_end);
    if (fclose(file) != 0)
    {
        fail("cannot close %s", path);
    }
}

static void write_campaign_rerun_jobs2(const char* path)
{
    FILE* file = fopen(path, "wb");
    if (file == NULL)
    {
        fail("cannot write %s", path);
    }
    fputs(
        "{\"total_count\":2,\"jobs\":["
        "{\"id\":2001,\"run_id\":700,\"run_attempt\":2,\"status\":\"completed\",\"conclusion\":\"success\","
        "\"name\":\"Native tests and benchmarks on Benchpress (Ryzen 7 9700X)\","
        "\"started_at\":\"2026-11-26T07:05:00Z\",\"completed_at\":\"2026-11-26T07:10:00Z\"},"
        "{\"id\":2103,\"run_id\":700,\"run_attempt\":2,\"status\":\"completed\",\"conclusion\":\"success\","
        "\"name\":\"Native measurement block (backend)\","
        "\"started_at\":\"2026-11-26T06:54:00Z\",\"completed_at\":\"2026-11-26T07:00:00Z\"}]}\n",
        file);
    if (fclose(file) != 0)
    {
        fail("cannot close %s", path);
    }
}

static const char record_template[] =
    "format\tbuster-coverage-record-1\n"
    "repository\t1421805693\n"
    "run\t700\n"
    "attempt\t1\n"
    "event\tworkflow_dispatch\n"
    "purpose\tsnapshot\n"
    "request\t20261126.9000.1.admit\n"
    "commit\t@SHA@\n"
    "tree\t@OTHER@\n"
    "parent\t@OTHER@\n"
    "parent_tree\t@OTHER@\n"
    "pr_head\t-\n"
    "snapshot\t@SHA@\n"
    "workflow\t@OTHER@\n"
    "selector\t@OTHER@\n"
    "inventory\t@OTHER@\n"
    "toolchain\t@OTHER@\n"
    "corpus\t@OTHER@\n"
    "mode\ton\n"
    "code\ttrue\n"
    "measure\t-\n"
    "gates\tbaselines,foreign\n"
    "changes_result\tskipped\n"
    "evidence_result\tsuccess\n"
    "scope\tplain\n"
    "hosted\trun\n"
    "hosted_source\t-\n"
    "native_evidence\trun\n"
    "native_source\t-\n"
    "measurement_evidence\trun\n"
    "measurement_source\t-\n"
    "hardware\tadmit\n"
    "hardware_reason\tadmitted\n"
    "test_result\tsuccess\n"
    "fuzz_result\tskipped\n"
    "benchmark_result\tsuccess\n"
    "window\topen\n"
    "native\tpassed\n"
    "host\t9700X/6.17.1-arch1/0xb404023/gcc-15.2.1/glibc_2.42/sw-0123456789abcdef\n"
    "qualification_result\tsuccess\n"
    "override\t-\n"
    "coverage\tfull\n"
    "outcome\tcomplete\n";

static const char fake_gh[] =
    "#!/usr/bin/env bash\n"
    "set -euo pipefail\n"
    "[[ \"$#\" -eq 4 && \"$1 $2 $3\" == 'api --method GET' ]] || { printf 'observer attempted a non-GET API operation\\n' >&2; exit 99; }\n"
    "endpoint=$4\n"
    "printf '%s\\n' \"$endpoint\" >> \"$FIXTURES/calls.log\"\n"
    "case \"$endpoint\" in\n"
    "    repos/buster14a/buster/actions/workflows/nightly-backfill.yml/runs*)\n"
    "        # A failed coordinator is deliberate: ledger evidence does not need green.\n"
    "        printf '{\"workflow_runs\":[{\"id\":9000,\"head_repository\":{\"id\":1421805693},\"head_branch\":\"main\",\"event\":\"schedule\",\"path\":\".github/workflows/nightly-backfill.yml\",\"status\":\"completed\",\"conclusion\":\"failure\"}]}' ;;\n"
    "    repos/buster14a/buster/actions/workflows/nightly-observe.yml/runs*) printf '{\"workflow_runs\":[]}' ;;\n"
    "    repos/buster14a/buster/actions/runs/9000/artifacts*)\n"
    "        published='2026-11-26T08:45:00Z'\n"
    "        [[ \"$CASE\" != stale ]] || published='2026-11-24T08:45:00Z'\n"
    "        printf '{\"total_count\":1,\"artifacts\":[{\"id\":9001,\"name\":\"nightly-ledger-window-1\",\"expired\":false,\"created_at\":\"%s\"}]}\\n' \"$published\" ;;\n"
    "    repos/buster14a/buster/actions/artifacts/9001/zip)\n"
    "        if [[ \"$CASE\" == no-attempt ]]; then cat \"$FIXTURES/empty-ledger.zip\"; else cat \"$FIXTURES/ledger.zip\"; fi ;;\n"
    "    repos/buster14a/buster/actions/workflows/9700x.yml/runs*)\n"
    "        if [[ \"$CASE\" == api-failure ]]; then printf '{\"message\":\"upstream unavailable\"}'; exit 1; fi\n"
    "        if [[ \"$endpoint\" == *created=2026-11-26T10:* ]]; then\n"
    "            if [[ \"$CASE\" == new-admission ]]; then\n"
    "                jq -s '{total_count:1,workflow_runs:[.[0] | .id=701 | .created_at=\"2026-11-26T10:00:00Z\"]}' \"$FIXTURES/run-1.json\"\n"
    "            else\n"
    "                printf '{\"total_count\":0,\"workflow_runs\":[]}\\n'\n"
    "            fi\n"
    "            exit 0\n"
    "        fi\n"
    "        if [[ \"$endpoint\" == *created=2026-11-26T* && \"$CASE\" != no-attempt ]]; then\n"
    "            jq -s '{total_count:1,workflow_runs:.}' \"$FIXTURES/run-1.json\" > \"$FIXTURES/list.json\"\n"
    "            case \"$CASE\" in\n"
    "                cap) jq '.total_count=101' \"$FIXTURES/list.json\" ;;\n"
    "                targeted) jq '.workflow_runs[0].display_title |= sub(\"snapshot\";\"backlog\")' \"$FIXTURES/list.json\" ;;\n"
    "                wrong-repository) jq '.workflow_runs[0].head_repository.id=42' \"$FIXTURES/list.json\" ;;\n"
    "                hidden-admission) jq '.total_count=2 | .workflow_runs += [.workflow_runs[0] | .id=701 | .display_title=null]' \"$FIXTURES/list.json\" ;;\n"
    "                *) cat \"$FIXTURES/list.json\" ;;\n"
    "            esac\n"
    "        else\n"
    "            printf '{\"total_count\":0,\"workflow_runs\":[]}\\n'\n"
    "        fi ;;\n"
    "    repos/buster14a/buster/actions/runs/700)\n"
    "        if [[ \"$CASE\" == campaign-rerun-* ]]; then cat \"$FIXTURES/campaign-rerun-2.json\"; elif [[ \"$CASE\" == campaign-* ]]; then cat \"$FIXTURES/campaign-run.json\"; elif [[ \"$CASE\" == rerun || \"$CASE\" == inherited ]]; then cat \"$FIXTURES/run-2.json\"; else cat \"$FIXTURES/run-1.json\"; fi ;;\n"
    "    repos/buster14a/buster/actions/runs/700/attempts/1)\n"
    "        case \"$CASE\" in\n"
    "            campaign-rerun-*) cat \"$FIXTURES/campaign-rerun-1.json\" ;;\n"
    "            campaign-*) cat \"$FIXTURES/campaign-run.json\" ;;\n"
    "            created-skew) jq '.created_at=\"2026-11-26T01:15:01Z\"' \"$FIXTURES/run-1.json\" ;;\n"
    "            wrong-run) jq '.id=701' \"$FIXTURES/run-1.json\" ;;\n"
    "            wrong-attempt-metadata) jq '.run_attempt=2' \"$FIXTURES/run-1.json\" ;;\n"
    "            wrong-target) jq '.head_sha=\"bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb\" | .head_branch=(\"nightly/\"+.head_sha) | .display_title |= sub(\"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\";\"bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb\")' \"$FIXTURES/run-1.json\" ;;\n"
    "            invalid-created) jq '.created_at=\"not-a-date\"' \"$FIXTURES/run-1.json\" ;;\n"
    "            *) cat \"$FIXTURES/run-1.json\" ;;\n"
    "        esac ;;\n"
    "    repos/buster14a/buster/actions/runs/700/attempts/2)\n"
    "        if [[ \"$CASE\" == campaign-rerun-* ]]; then cat \"$FIXTURES/campaign-rerun-2.json\"; else cat \"$FIXTURES/run-2.json\"; fi ;;\n"
    "    repos/buster14a/buster/actions/runs/700/attempts/1/jobs*)\n"
    "        if [[ \"$CASE\" == campaign-* ]]; then\n"
    "            case \"$CASE\" in\n"
    "                campaign-rerun-unavailable) printf '{\"message\":\"earlier jobs unavailable\"}'; exit 1 ;;\n"
    "                campaign-rerun-latest-failed) jq '.jobs[-1].conclusion=\"success\"' \"$FIXTURES/campaign-rerun-jobs-1.json\" ;;\n"
    "                campaign-rerun-missing-finish) jq '(.jobs[] | select(.name == \"Native measurement block (machine)\")) |= del(.completed_at)' \"$FIXTURES/campaign-rerun-jobs-1.json\" ;;\n"
    "                campaign-rerun-*) cat \"$FIXTURES/campaign-rerun-jobs-1.json\" ;;\n"
    "                campaign-missing) jq 'del(.jobs[-1]) | .total_count=(.jobs|length)' \"$FIXTURES/campaign-jobs.json\" ;;\n"
    "                campaign-historical) jq '.jobs |= map(select(.name != \"Native measurement block (wavefront)\")) | .total_count=(.jobs|length)' \"$FIXTURES/campaign-jobs.json\" ;;\n"
    "                campaign-late) jq '.jobs[-1].completed_at=\"2026-11-26T07:00:01Z\"' \"$FIXTURES/campaign-jobs.json\" ;;\n"
    "                campaign-skipped) jq '.jobs[-1].conclusion=\"skipped\"' \"$FIXTURES/campaign-jobs.json\" ;;\n"
    "                campaign-null-finish) jq '(.jobs[] | select(.name == \"Native measurement block (machine)\").completed_at)=null' \"$FIXTURES/campaign-jobs.json\" ;;\n"
    "                campaign-missing-finish) jq '(.jobs[] | select(.name == \"Native measurement block (machine)\")) |= del(.completed_at)' \"$FIXTURES/campaign-jobs.json\" ;;\n"
    "                campaign-reversed-times) jq '(.jobs[] | select(.name == \"Native measurement block (machine)\").completed_at)=\"2026-11-26T01:59:59Z\"' \"$FIXTURES/campaign-jobs.json\" ;;\n"
    "                campaign-summary-only) cat \"$FIXTURES/jobs-1.json\" ;;\n"
    "                campaign-dup-prepare) jq '.jobs += [{\"id\":9101,\"run_id\":700,\"run_attempt\":1,\"name\":\"prepare-hosted-tools\",\"status\":\"completed\",\"conclusion\":\"skipped\",\"started_at\":\"2026-11-26T01:01:48Z\",\"completed_at\":\"2026-11-26T01:01:47Z\"},{\"id\":9102,\"run_id\":700,\"run_attempt\":1,\"name\":\"prepare-hosted-tools\",\"status\":\"completed\",\"conclusion\":\"skipped\",\"started_at\":\"2026-11-26T01:02:11Z\",\"completed_at\":\"2026-11-26T01:02:11Z\"}] | .total_count=(.jobs|length)' \"$FIXTURES/campaign-jobs.json\" ;;\n"
    "                campaign-dup-prepare-three) jq '.jobs += [{\"id\":9101,\"run_id\":700,\"run_attempt\":1,\"name\":\"prepare-hosted-tools\",\"status\":\"completed\",\"conclusion\":\"skipped\",\"started_at\":\"2026-11-26T01:01:48Z\",\"completed_at\":\"2026-11-26T01:01:47Z\"},{\"id\":9102,\"run_id\":700,\"run_attempt\":1,\"name\":\"prepare-hosted-tools\",\"status\":\"completed\",\"conclusion\":\"skipped\",\"started_at\":\"2026-11-26T01:02:11Z\",\"completed_at\":\"2026-11-26T01:02:11Z\"},{\"id\":9103,\"run_id\":700,\"run_attempt\":1,\"name\":\"prepare-hosted-tools\",\"status\":\"completed\",\"conclusion\":\"skipped\",\"started_at\":\"2026-11-26T01:02:20Z\",\"completed_at\":\"2026-11-26T01:02:20Z\"}] | .total_count=(.jobs|length)' \"$FIXTURES/campaign-jobs.json\" ;;\n"
    "                campaign-dup-prepare-mixed) jq '.jobs += [{\"id\":9101,\"run_id\":700,\"run_attempt\":1,\"name\":\"prepare-hosted-tools\",\"status\":\"completed\",\"conclusion\":\"skipped\",\"started_at\":\"2026-11-26T01:01:48Z\",\"completed_at\":\"2026-11-26T01:01:47Z\"},{\"id\":9102,\"run_id\":700,\"run_attempt\":1,\"name\":\"prepare-hosted-tools\",\"status\":\"completed\",\"conclusion\":\"failure\",\"started_at\":\"2026-11-26T01:02:11Z\",\"completed_at\":\"2026-11-26T01:02:11Z\"}] | .total_count=(.jobs|length)' \"$FIXTURES/campaign-jobs.json\" ;;\n"
    "                campaign-dup-block) jq '.jobs += [{\"id\":9101,\"run_id\":700,\"run_attempt\":1,\"name\":\"Native measurement block (wavefront)\",\"status\":\"completed\",\"conclusion\":\"skipped\",\"started_at\":\"2026-11-26T01:02:11Z\",\"completed_at\":\"2026-11-26T01:02:11Z\"},{\"id\":9102,\"run_id\":700,\"run_attempt\":1,\"name\":\"Native measurement block (wavefront)\",\"status\":\"completed\",\"conclusion\":\"skipped\",\"started_at\":\"2026-11-26T01:02:12Z\",\"completed_at\":\"2026-11-26T01:02:12Z\"}] | .total_count=(.jobs|length)' \"$FIXTURES/campaign-jobs.json\" ;;\n"
    "                *) cat \"$FIXTURES/campaign-jobs.json\" ;;\n"
    "            esac\n"
    "        elif [[ \"$CASE\" == wrong-attempt ]]; then jq '.jobs[0].run_attempt=2' \"$FIXTURES/jobs-1.json\"; else cat \"$FIXTURES/jobs-1.json\"; fi ;;\n"
    "    repos/buster14a/buster/actions/runs/700/attempts/2/jobs*)\n"
    "        if [[ \"$CASE\" == campaign-rerun-* ]]; then\n"
    "            case \"$CASE\" in\n"
    "                campaign-rerun-latest-failed) jq '.jobs[-1].conclusion=\"failure\"' \"$FIXTURES/campaign-rerun-jobs-2.json\" ;;\n"
    "                campaign-rerun-wrong-attempt) jq '.jobs[-1].run_attempt=1' \"$FIXTURES/campaign-rerun-jobs-2.json\" ;;\n"
    "                *) cat \"$FIXTURES/campaign-rerun-jobs-2.json\" ;;\n"
    "            esac\n"
    "        elif [[ \"$CASE\" == inherited ]]; then cat \"$FIXTURES/jobs-1.json\"; else cat \"$FIXTURES/jobs-2.json\"; fi ;;\n"
    "    repos/buster14a/buster/actions/runs/700/artifacts*)\n"
    "        if [[ \"$CASE\" == campaign-rerun-* ]]; then\n"
    "            printf '{\"total_count\":2,\"artifacts\":[{\"id\":701,\"name\":\"coverage-record-1\",\"expired\":false,\"created_at\":\"2026-11-26T06:39:00Z\"},{\"id\":702,\"name\":\"coverage-record-2\",\"expired\":false,\"created_at\":\"2026-11-26T07:20:00Z\"}]}\\n'\n"
    "        elif [[ \"$CASE\" == campaign-* ]]; then\n"
    "            printf '{\"total_count\":1,\"artifacts\":[{\"id\":701,\"name\":\"coverage-record-1\",\"expired\":false,\"created_at\":\"2026-11-26T07:20:00Z\"}]}\\n'\n"
    "        elif [[ \"$CASE\" == bad-publication ]]; then\n"
    "            printf '{\"total_count\":1,\"artifacts\":[{\"id\":701,\"name\":\"coverage-record-1\",\"expired\":false,\"created_at\":\"not-a-date\"}]}\\n'\n"
    "        elif [[ \"$CASE\" == missing-record ]]; then\n"
    "            printf '{\"total_count\":0,\"artifacts\":[]}\\n'\n"
    "        elif [[ \"$CASE\" == expired ]]; then\n"
    "            printf '{\"total_count\":1,\"artifacts\":[{\"id\":701,\"name\":\"coverage-record-1\",\"expired\":true,\"created_at\":\"2026-11-26T01:55:00Z\"}]}\\n'\n"
    "        elif [[ \"$CASE\" == rerun || \"$CASE\" == inherited ]]; then\n"
    "            printf '{\"total_count\":2,\"artifacts\":[{\"id\":701,\"name\":\"coverage-record-1\",\"expired\":false,\"created_at\":\"2026-11-26T01:55:00Z\"},{\"id\":702,\"name\":\"coverage-record-2\",\"expired\":false,\"created_at\":\"2026-11-26T02:30:00Z\"}]}\\n'\n"
    "        else\n"
    "            printf '{\"total_count\":1,\"artifacts\":[{\"id\":701,\"name\":\"coverage-record-1\",\"expired\":false,\"created_at\":\"2026-11-26T01:55:00Z\"}]}\\n'\n"
    "        fi ;;\n"
    "    repos/buster14a/buster/actions/artifacts/701/zip)\n"
    "        if [[ \"$CASE\" == campaign-rerun-* ]]; then cat \"$FIXTURES/campaign-rerun-record-1.zip\"; elif [[ \"$CASE\" == campaign-* ]]; then cat \"$FIXTURES/campaign-record.zip\"; else cat \"$FIXTURES/record-1.zip\"; fi ;;\n"
    "    repos/buster14a/buster/actions/artifacts/702/zip)\n"
    "        if [[ \"$CASE\" == campaign-rerun-* ]]; then cat \"$FIXTURES/campaign-rerun-record-2.zip\"; else cat \"$FIXTURES/record-2.zip\"; fi ;;\n"
    "    repos/buster14a/buster/contents/src/buster/tools/ci/nightly.c*)\n"
    "        case \"$CASE\" in\n"
    "            wrong-worker) jq '.sha=\"0000000000000000000000000000000000000000\"' \"$FIXTURES/worker.json\" ;;\n"
    "            new-place-old-path) cat \"$FIXTURES/worker-before.json\" ;;\n"
    "            new-place-unreadable) printf '{\"message\":\"Server Error\"}'; echo 'gh: Server Error (HTTP 500)' >&2; exit 1 ;;\n"
    "            new-place-timeout) echo 'gh: Not Found (HTTP 404)' >&2; exit 124 ;;\n"
    "            new-place-malformed) printf '{\"message\":\"Not Found\",\"status\":\"404\"}' ;;\n"
    "            before-move* | neither-place) printf '{\"message\":\"Not Found\",\"status\":\"404\"}'; echo 'gh: Not Found (HTTP 404)' >&2; exit 1 ;;\n"
    "            campaign-historical*) cat \"$FIXTURES/worker-historical.json\" ;;\n"
    "            campaign-undeclared) cat \"$FIXTURES/worker-undeclared.json\" ;;\n"
    "            *) cat \"$FIXTURES/worker.json\" ;;\n"
    "        esac ;;\n"
    "    repos/buster14a/buster/contents/tools/ci/nightly.c*)\n"
    "        case \"$CASE\" in\n"
    "            before-move-wrong-blob) jq '.sha=\"0000000000000000000000000000000000000000\"' \"$FIXTURES/worker-before.json\" ;;\n"
    "            before-move-wrong-size) jq '.size+=1' \"$FIXTURES/worker-before.json\" ;;\n"
    "            before-move-new-path) cat \"$FIXTURES/worker.json\" ;;\n"
    "            before-move-narrow) cat \"$FIXTURES/worker-before-narrow.json\" ;;\n"
    "            neither-place) printf '{\"message\":\"Not Found\",\"status\":\"404\"}'; echo 'gh: Not Found (HTTP 404)' >&2; exit 1 ;;\n"
    "            *) cat \"$FIXTURES/worker-before.json\" ;;\n"
    "        esac ;;\n"
    "    *) printf 'unexpected endpoint: %s\\n' \"$endpoint\" >&2; exit 1 ;;\n"
    "esac\n"
    ;

// Where a commit has its worker, after #6269's move and before it.
static const char worker_place[] = "src/buster/tools/ci/nightly.c";
static const char worker_place_before[] = "tools/ci/nightly.c";

// NAME.json: the contents API's answer for a commit's nightly.c at `place`, with its window's hours and its campaign
// blocks' lines `blocks` (NULL: none declared).
static void write_worker(const char* name, const char* place, int start_hour, int end_hour, const char* blocks)
{
    char source_path[PATH_MAX];
    char base64_path[PATH_MAX];
    char hash_path[PATH_MAX];
    char json_path[PATH_MAX];
    snprintf(source_path, sizeof(source_path), "%s/%s.c", fixtures, name);
    snprintf(base64_path, sizeof(base64_path), "%s/%s.b64", fixtures, name);
    snprintf(hash_path, sizeof(hash_path), "%s/%s.sha", fixtures, name);
    snprintf(json_path, sizeof(json_path), "%s/%s.json", fixtures, name);
    char* source = NULL;
    if (asprintf(&source, "#define BUSTER_NIGHTLY_WINDOW_START_HOUR %d\n#define BUSTER_NIGHTLY_WINDOW_END_HOUR %d\n%s%s%s",
                 start_hour, end_hour,
                 blocks != NULL ? "static const char* const nightly_campaign_blocks[] = {\n" : "", blocks != NULL ? blocks : "",
                 blocks != NULL ? "};\n" : "") < 0)
    {
        fail("out of memory");
    }
    write_file(source_path, source);
    run_checked("base64 -w0 '%s' > '%s'", source_path, base64_path);
    run_checked("git hash-object '%s' > '%s'", source_path, hash_path);
    char* content = slurp(base64_path);
    char* blob_sha = slurp(hash_path);
    if (content == NULL || blob_sha == NULL)
    {
        fail("cannot read worker hashes");
    }
    blob_sha[strcspn(blob_sha, "\n")] = 0;
    char* json = NULL;
    if (asprintf(&json, "{\"type\":\"file\",\"encoding\":\"base64\",\"path\":\"%s\",\"content\":\"%s\",\"sha\":\"%s\",\"size\":%zu}\n",
                 place, content, blob_sha, strlen(source)) < 0)
    {
        fail("out of memory");
    }
    write_file(json_path, json);
    free(json);
    free(content);
    free(blob_sha);
    free(source);
}

static void run_case(const char* name, int expected)
{
    char calls_path[PATH_MAX];
    snprintf(calls_path, sizeof(calls_path), "%s/calls.log", fixtures);
    if (!truncate_file(calls_path))
    {
        fail("cannot clear calls");
    }
    char log_path[PATH_MAX];
    char report_path[PATH_MAX];
    char output_dir[PATH_MAX];
    snprintf(output_dir, sizeof(output_dir), "%s/%s", work, name);
    snprintf(log_path, sizeof(log_path), "%s/%s.log", work, name);
    snprintf(report_path, sizeof(report_path), "%s/report.md", output_dir);
    const char* path = getenv("PATH");
    char tool_path[PATH_MAX];
    snprintf(tool_path, sizeof(tool_path), "%s/nightly-observe", work);
    char gh_path[PATH_MAX];
    snprintf(gh_path, sizeof(gh_path), "%s/bin/gh", work);
    char nightly_path[PATH_MAX];
    snprintf(nightly_path, sizeof(nightly_path), "%s/nightly", work);
    int status = run(
        "PATH='%s/sleeping:%s' FIXTURES='%s' CASE='%s' GITHUB_REPOSITORY=buster14a/buster GITHUB_RUN_ID= "
        "NIGHTLY_OBSERVE_GH='%s' NIGHTLY_OBSERVE_SINCE=2026-11-26 NIGHTLY_OBSERVE_NOW='%s' "
        "NIGHTLY_OBSERVE_MAX_PAGES=1 NIGHTLY_OBSERVE_TEST_TOOL='%s' '%s' '%s' > '%s' 2>&1",
        work, path != NULL ? path : "", fixtures, name, gh_path, snapshot_value, nightly_path, tool_path, output_dir, log_path);
    if (status != expected)
    {
        char* log = slurp(log_path);
        fail("%s returned %d, expected %d\n%s", name, status, expected, log != NULL ? log : "");
    }
    if (!nonempty_file(report_path))
    {
        fail("%s left no explicit report", name);
    }
}

// Forty-six cycles as the December 22 capture had them (#6095): a deferred preparation and an admitted snapshot a
// cycle, each with several pages of artifacts and a full job list. Every answer is a file named after its endpoint, and
// a scenario's own directory answers before the shared one.
#define HISTORY_CYCLES 46
#define HISTORY_FIRST 10000
// The first 43 cycles measured commits from before #6269's move, whose worker is at the old place.
#define HISTORY_MOVED 43

static const char history_gh[] =
    "#!/usr/bin/env bash\n"
    "[[ \"$#\" -eq 4 && \"$1 $2 $3\" == 'api --method GET' ]] || exit 99\n"
    "endpoint=${4#repos/buster14a/buster/}\n"
    "case \"$endpoint\" in\n"
    "    contents/src/buster/tools/ci/nightly.c*)\n"
    "        sha=${endpoint##*=}\n"
    "        if ((16#${sha: -4} <= HISTORY_MOVED)); then printf '{\"message\":\"Not Found\",\"status\":\"404\"}'; echo 'gh: Not Found (HTTP 404)' >&2; exit 1; fi\n"
    "        endpoint=worker ;;\n"
    "    contents/tools/ci/nightly.c*)\n"
    "        sha=${endpoint##*=}\n"
    "        ((16#${sha: -4} <= HISTORY_MOVED)) || { echo 'a commit after the move was asked for the old place' >&2; exit 1; }\n"
    "        endpoint=worker-before ;;\n"
    "    actions/workflows/9700x.yml/runs*created=2026-12-22T19:57:02Z..*) endpoint=final ;;\n"
    "esac\n"
    "key=${endpoint//[\\/?&:=]/_}\n"
    "for directory in \"$OVERLAY\" \"$HISTORY\"; do\n"
    "    if [[ -f \"$directory/$key\" ]]; then exec cat \"$directory/$key\"; fi\n"
    "done\n"
    "[[ \"$endpoint\" != actions/workflows/9700x.yml/runs* ]] || { printf '{\"total_count\":0,\"workflow_runs\":[]}'; exit 0; }\n"
    "exit 1\n";

static void history_answer(const char* directory, const char* endpoint, const char* text)
{
    char path[PATH_MAX];
    int length = snprintf(path, sizeof(path), "%s/", directory);
    for (const char* at = endpoint; *at != 0; at += 1)
    {
        path[length] = strchr("/?&:=", *at) != NULL ? '_' : *at;
        length += 1;
    }
    path[length] = 0;
    if (!write_file(path, text))
    {
        fail("cannot write %s", path);
    }
}

static void history_time(long long instant, const char* format, char out[32])
{
    const time_t seconds = (time_t)instant;
    struct tm parts;
    if (gmtime_r(&seconds, &parts) == NULL || strftime(out, 32, format, &parts) == 0)
    {
        fail("cannot format a history date");
    }
}

typedef struct HistoryRun HistoryRun;
struct HistoryRun
{
    int cycle;
    bool admit;
    int attempt;
    const char* conclusion;
    long long id;
    long long created;
    char date[32];
    char compact[32];
    char sha[41];
};

static HistoryRun history_run(int cycle, bool admit, int attempt, const char* conclusion, long long first_midnight)
{
    HistoryRun run = {
        .cycle = cycle,
        .admit = admit,
        .attempt = attempt,
        .conclusion = conclusion,
        .id = HISTORY_FIRST + cycle * 2 + admit,
        .created = first_midnight + cycle * 86400LL + (admit ? 3684 : -5215),
    };
    history_time(first_midnight + cycle * 86400LL, "%Y-%m-%d", run.date);
    history_time(first_midnight + cycle * 86400LL, "%Y%m%d", run.compact);
    snprintf(run.sha, sizeof(run.sha), "%040x", cycle + 1);
    return run;
}

// The run's JSON; a later attempt starts and ends two hours after the one before.
static char* history_run_json(const HistoryRun* run)
{
    char created[32];
    char started[32];
    char updated[32];
    const long long start = run->created + (run->attempt - 1) * 7200;
    history_time(run->created, "%Y-%m-%dT%H:%M:%SZ", created);
    history_time(start, "%Y-%m-%dT%H:%M:%SZ", started);
    history_time(start + 851, "%Y-%m-%dT%H:%M:%SZ", updated);
    char* json = NULL;
    if (asprintf(&json,
            "{\"id\":%lld,\"run_attempt\":%d,\"event\":\"workflow_dispatch\",\"status\":\"completed\",\"conclusion\":\"%s\","
            "\"head_sha\":\"%s\",\"path\":\".github/workflows/9700x.yml\",\"head_branch\":\"nightly/%s\",\"created_at\":\"%s\","
            "\"run_started_at\":\"%s\",\"updated_at\":\"%s\",\"head_repository\":{\"id\":1421805693},"
            "\"display_title\":\"Nightly snapshot (%s) of %s [%s.9000.%d.%s]\"}",
            run->id, run->attempt, run->conclusion, run->sha, run->sha, created, started, updated, run->admit ? "admit" : "defer",
            run->sha, run->compact, run->admit ? 10001 : 1, run->admit ? "admit" : "defer") < 0)
    {
        fail("out of memory");
    }
    return json;
}

static void history_write_run(const char* directory, const HistoryRun* run)
{
    char endpoint[256];
    char started[32];
    char finished[32];
    char published[32];
    const long long start = run->created + (run->attempt - 1) * 7200;
    history_time(start + 273, "%Y-%m-%dT%H:%M:%SZ", started);
    history_time(start + 814, "%Y-%m-%dT%H:%M:%SZ", finished);
    history_time(start + 848, "%Y-%m-%dT%H:%M:%SZ", published);
    char* json = history_run_json(run);
    snprintf(endpoint, sizeof(endpoint), "actions/runs/%lld", run->id);
    history_answer(directory, endpoint, json);
    snprintf(endpoint, sizeof(endpoint), "actions/runs/%lld/attempts/%d", run->id, run->attempt);
    history_answer(directory, endpoint, json);
    free(json);
    // 102 jobs and 212 artifacts, the record among the last: a single page of either would miss evidence.
    char* pages[3] = { NULL };
    size_t lengths[3] = { 0 };
    FILE* files[3] = { NULL };
    for (int page = 0; page < 2; page += 1)
    {
        files[page] = open_memstream(&pages[page], &lengths[page]);
        fputs("{\"total_count\":102,\"jobs\":[", files[page]);
    }
    for (int i = 0; i < 102; i += 1)
    {
        fprintf(files[i / 100], "%s{\"id\":%lld,\"run_id\":%lld,\"run_attempt\":%d,\"status\":\"completed\",\"conclusion\":\"%s\",\"name\":\"",
                i % 100 != 0 ? "," : "", run->id * 10000 + run->attempt * 1000 + i, run->id, run->attempt,
                i != 101 ? "success" : run->admit ? run->conclusion : "skipped");
        fprintf(files[i / 100], i != 101 ? "Hosted item %d" : "Native tests and benchmarks on Benchpress (Ryzen 7 9700X)", i);
        fprintf(files[i / 100], "\",\"started_at\":\"%s\",\"completed_at\":\"%s\"}", started, finished);
    }
    for (int page = 0; page < 2; page += 1)
    {
        fputs("]}", files[page]);
        fclose(files[page]);
        snprintf(endpoint, sizeof(endpoint), "actions/runs/%lld/attempts/%d/jobs?&per_page=100&page=%d", run->id, run->attempt, page + 1);
        history_answer(directory, endpoint, pages[page]);
        free(pages[page]);
    }
    for (int page = 0; page < 3; page += 1)
    {
        files[page] = open_memstream(&pages[page], &lengths[page]);
        fputs("{\"total_count\":212,\"artifacts\":[", files[page]);
    }
    for (int i = 0; i < 212; i += 1)
    {
        const int record = i - 211 + run->attempt;
        fprintf(files[i / 100], "%s{\"id\":%lld,\"name\":\"", i % 100 != 0 ? "," : "", run->id * 1000 + (record > 0 ? record : 100 + i));
        fprintf(files[i / 100], record > 0 ? "coverage-record-%d" : "job-log-%d", record > 0 ? record : i);
        fprintf(files[i / 100], "\",\"expired\":false,\"created_at\":\"%s\"}", published);
    }
    for (int page = 0; page < 3; page += 1)
    {
        fputs("]}", files[page]);
        fclose(files[page]);
        snprintf(endpoint, sizeof(endpoint), "actions/runs/%lld/artifacts?&per_page=100&page=%d", run->id, page + 1);
        history_answer(directory, endpoint, pages[page]);
        free(pages[page]);
    }
    char value[128];
    char* record = replace_all(record_template, "@SHA@", run->sha);
    record = replace_all(record, "@OTHER@", "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb");
    snprintf(value, sizeof(value), "run\t%lld\n", run->id);
    record = replace_once(record, "run\t700\n", value);
    snprintf(value, sizeof(value), "attempt\t%d\n", run->attempt);
    record = replace_once(record, "attempt\t1\n", value);
    snprintf(value, sizeof(value), "%s.9000.%d.%s", run->compact, run->admit ? 10001 : 1, run->admit ? "admit" : "defer");
    record = replace_once(record, "20261126.9000.1.admit", value);
    if (!run->admit)
    {
        record = replace_once(record, "hardware\tadmit\nhardware_reason\tadmitted", "hardware\tskip\nhardware_reason\tdeferred");
        record = replace_once(record, "benchmark_result\tsuccess", "benchmark_result\tskipped");
        record = replace_once(record, "window\topen\nnative\tpassed", "window\t-\nnative\t-");
        record = replace_once(record, "outcome\tcomplete", "outcome\tdeferred");
    }
    else if (strcmp(run->conclusion, "success") != 0)
    {
        record = replace_once(record, "benchmark_result\tsuccess", "benchmark_result\tfailure");
        record = replace_once(record, "native\tpassed", "native\tstarted");
        record = replace_once(record, "outcome\tcomplete", "outcome\tblocked-native");
    }
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/record.tsv", directory);
    write_file(path, record);
    free(record);
    run_checked("cd '%s' && rm -f record.zip && zip -q -0 record.zip record.tsv && mv record.zip actions_artifacts_%lld_zip", directory, run->id * 1000 + run->attempt);
}

// A UTC day's listing: that day's admission and the evening's preparation of the next cycle, with `rerun` in place of the
// run it reruns. `total` other than 0 overstates the listing.
static void history_write_day(const char* directory, long long first_midnight, int day, const HistoryRun* rerun, int total)
{
    char date[32];
    char endpoint[256];
    history_time(first_midnight + day * 86400LL, "%Y-%m-%d", date);
    snprintf(endpoint, sizeof(endpoint), "actions/workflows/9700x.yml/runs?event=workflow_dispatch&created=%sT00:00:00Z..%sT%sZ&per_page=100&page=1",
             date, date, day == HISTORY_CYCLES - 1 ? "19:57:02" : "23:59:59");
    char* text = NULL;
    size_t length = 0;
    FILE* file = open_memstream(&text, &length);
    int count = 0;
    char* rows[2] = { NULL };
    for (int i = 0; i < 2; i += 1)
    {
        const int cycle = i == 0 ? day : day + 1;
        if (cycle >= 0 && cycle < HISTORY_CYCLES)
        {
            const HistoryRun run = history_run(cycle, i == 0, 1, "success", first_midnight);
            rows[count] = history_run_json(rerun != NULL && rerun->id == run.id ? rerun : &run);
            count += 1;
        }
    }
    fprintf(file, "{\"total_count\":%d,\"workflow_runs\":[%s%s%s]}", total != 0 ? total : count, rows[0], count == 2 ? "," : "", count == 2 ? rows[1] : "");
    fclose(file);
    history_answer(directory, endpoint, text);
    free(rows[0]);
    free(rows[1]);
    free(text);
}

// `evidence` as the artifact an observer run on `branch` retained.
static void history_write_sealed(const char* directory, const char* evidence, const char* branch)
{
    char* text = NULL;
    if (asprintf(&text, "{\"workflow_runs\":[{\"id\":5000,\"head_repository\":{\"id\":1421805693},\"head_branch\":\"%s\",\"event\":\"schedule\","
                        "\"status\":\"completed\",\"conclusion\":\"failure\",\"path\":\".github/workflows/nightly-observe.yml\"}]}", branch) < 0)
    {
        fail("out of memory");
    }
    history_answer(directory, "actions/workflows/nightly-observe.yml/runs?branch=main&per_page=20", text);
    free(text);
    history_answer(directory, "actions/runs/5000/artifacts?&per_page=100&page=1",
        "{\"total_count\":1,\"artifacts\":[{\"id\":5001,\"name\":\"nightly-evidence-5000-1\",\"expired\":false,\"created_at\":\"2026-12-22T13:30:00Z\"}]}");
    run_checked("cd '%s' && cp '%s' evidence.tsv && rm -f evidence.zip && zip -q evidence.zip evidence.tsv && mv evidence.zip actions_artifacts_5001_zip",
                directory, evidence);
}

// The sealed file with the rows of `run` that begin with `prefix` left out: all of them with a digest to match, as an
// incomplete seal would have it, or the last one alone with the digest it had, as damage would.
static char* history_hollow(const char* evidence, long long run, const char* prefix, bool sealed)
{
    char needle[64];
    snprintf(needle, sizeof(needle), "\t%lld\t1\t", run);
    const char* start = strstr(evidence, needle);
    char done[64];
    snprintf(done, sizeof(done), "done\t%lld\t", run);
    const char* end = strstr(evidence, done);
    if (start == NULL || end == NULL)
    {
        fail("no sealed run %lld", run);
    }
    start += 1;
    const char* last = NULL;
    for (const char* at = start; at < end; at = strchr(at, '\n') + 1)
    {
        last = strncmp(at, prefix, strlen(prefix)) == 0 ? at : last;
    }
    char* result = NULL;
    size_t length = 0;
    FILE* file = open_memstream(&result, &length);
    fwrite(evidence, 1, (size_t)(start - evidence), file);
    unsigned long long digest = 14695981039346656037ull;
    for (const char* at = start; at < end;)
    {
        const char* next = strchr(at, '\n') + 1;
        if (sealed ? strncmp(at, prefix, strlen(prefix)) != 0 : at != last)
        {
            fwrite(at, 1, (size_t)(next - at), file);
            for (const char* byte = at; byte < next; byte += 1)
            {
                digest = (digest ^ (unsigned char)*byte) * 1099511628211ull;
            }
        }
        at = next;
    }
    if (sealed)
    {
        fprintf(file, "%s%llu\n", done, digest);
        end = strchr(end, '\n') + 1;
    }
    fputs(end, file);
    fclose(file);
    return result;
}

static const char* history_overlay(const char* name)
{
    static char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/history-%s.answers", work, name);
    run_checked("mkdir -p '%s'", path);
    return path;
}

static pid_t history_start(const char* name, int requests)
{
    fflush(NULL);
    pid_t child = fork();
    if (child == 0)
    {
        _exit(run("PATH=\"%s/sleeping:$PATH\" HISTORY_MOVED=%d FIXTURES='%s/history' HISTORY='%s/history' OVERLAY='%s/history-%s.answers' GITHUB_REPOSITORY=buster14a/buster "
                  "GITHUB_RUN_ID=6000 NIGHTLY_OBSERVE_GH='%s/bin/history-gh' NIGHTLY_OBSERVE_SINCE=2026-11-07 NIGHTLY_OBSERVE_NOW=1797969422 "
                  "NIGHTLY_OBSERVE_MAX_REQUESTS=%d NIGHTLY_OBSERVE_TEST_TOOL='%s/nightly' '%s/nightly-observe' '%s/history-%s' > '%s/history-%s.log' 2>&1",
                  work, HISTORY_MOVED, work, work, work, name, work, requests, work, work, work, name, work, name));
    }
    if (child < 0)
    {
        fail("cannot fork");
    }
    return child;
}

static void history_finish(pid_t child, const char* name, int expected, char report[PATH_MAX])
{
    int raw = 0;
    char log[PATH_MAX];
    snprintf(log, sizeof(log), "%s/history-%s.log", work, name);
    snprintf(report, PATH_MAX, "%s/history-%s/report.md", work, name);
    if (waitpid(child, &raw, 0) != child || !WIFEXITED(raw) || WEXITSTATUS(raw) != expected)
    {
        char* text = slurp(log);
        const size_t length = text != NULL ? strlen(text) : 0;
        fail("history %s returned %d, expected %d\n%s", name, WIFEXITED(raw) ? WEXITSTATUS(raw) : -1, expected,
             text != NULL ? text + (length > 2000 ? length - 2000 : 0) : "");
    }
}

static size_t history_requests(const char* name)
{
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/history-%s/requests.tsv", work, name);
    return count_lines_containing(path, "\t");
}

static size_t history_attempts(const char* name, const char* receipt)
{
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/history-%s/observations.tsv", work, name);
    return count_lines_containing(path, receipt);
}

static void test_history(void)
{
    const long long first_midnight = 1794009600; // 2026-11-07T00:00:00Z
    char history[PATH_MAX];
    char path[PATH_MAX];
    snprintf(history, sizeof(history), "%s/history", work);
    snprintf(path, sizeof(path), "%s/bin/history-gh", work);
    run_checked("mkdir -p '%s'", history);
    if (!write_executable(path, history_gh))
    {
        fail("cannot write the history gh");
    }
    run_checked("cp '%s/worker.json' '%s/worker' && cp '%s/worker-before.json' '%s/worker-before'", fixtures, history, fixtures, history);
    char* ledger = NULL;
    size_t length = 0;
    FILE* file = open_memstream(&ledger, &length);
    fputs("# buster-nightly-ledger 1\n", file);
    for (int cycle = 0; cycle < HISTORY_CYCLES; cycle += 1)
    {
        for (int admit = 0; admit < 2; admit += 1)
        {
            const HistoryRun run = history_run(cycle, admit != 0, 1, "success", first_midnight);
            history_write_run(history, &run);
            if (admit == 0)
            {
                fprintf(file, "cycle\t%s\t%s\t9000\t%lld\n", run.date, run.sha, run.created - 2);
            }
        }
    }
    for (int day = -1; day < HISTORY_CYCLES; day += 1)
    {
        history_write_day(history, first_midnight, day, NULL, 0);
    }
    fclose(file);
    snprintf(path, sizeof(path), "%s/ledger.tsv", history);
    write_file(path, ledger);
    free(ledger);
    run_checked("cd '%s' && zip -q ledger.zip ledger.tsv && mv ledger.zip actions_artifacts_9001_zip", history);
    history_answer(history, "actions/workflows/nightly-backfill.yml/runs?branch=main&per_page=20",
        "{\"workflow_runs\":[{\"id\":9000,\"head_repository\":{\"id\":1421805693},\"head_branch\":\"main\",\"event\":\"schedule\","
        "\"path\":\".github/workflows/nightly-backfill.yml\"}]}");
    history_answer(history, "actions/runs/9000/artifacts?&per_page=100&page=1",
        "{\"total_count\":1,\"artifacts\":[{\"id\":9001,\"name\":\"nightly-ledger-window-1\",\"expired\":false,\"created_at\":\"2026-12-22T15:08:27Z\"}]}");
    history_answer(history, "actions/workflows/nightly-observe.yml/runs?branch=main&per_page=20", "{\"workflow_runs\":[]}");

    history_answer(history, "final", "{\"total_count\":0,\"workflow_runs\":[]}");

    // An exhausted budget costs the oldest cycles only, and a full one seals what later observers can reuse.
    char report[PATH_MAX];
    (void)history_overlay("exhausted");
    (void)history_overlay("full");
    const pid_t exhausted = history_start("exhausted", 320);
    const pid_t full = history_start("full", 2000);
    history_finish(exhausted, "exhausted", 2, report);
    expect_file(report, "^## Latest closed cycle: 2026-12-22 — complete-at-pin$", "an exhausted budget leaves the newest cycle its verdict");
    expect_file(report, "^## 2026-12-10 — complete-at-pin$", "every cycle read before the budget ended keeps its verdict");
    expect_file(report, "^## 2026-11-07 — awaiting-evidence$", "a cycle the budget didn't reach stays unavailable");
    expect_file(report, "^- Cycles through 2026-1[12]-[0-9]+: runs: Collection budget exhausted", "the report names the failure and its cycles");
    expect_file(report, "^Collection spent [0-9]+ of 320 requests and [0-9]+ of 720 seconds", "the report gives what was spent");
    snprintf(path, sizeof(path), "%s/history-exhausted.log", work);
    expect_file(path, "Latest closed cycle 2026-12-22: complete-at-pin", "the job's annotation names the newest cycle's verdict");
    if (history_requests("exhausted") > 320)
    {
        fail("collection spent more than its budget");
    }
    snprintf(path, sizeof(path), "%s/history-exhausted/raw/final-dispatches.json", work);
    if (!nonempty_file(path))
    {
        fail("the closing dispatch listing lost its share of the budget");
    }
    history_finish(full, "full", 0, report);
    expect_file(report, "^46 closed cycles: 46 complete, 0 known incomplete, 0 awaiting evidence", "a full budget completes the whole history");
    if (history_attempts("full", "\tfresh\t") != 92)
    {
        fail("a collection without sealed evidence didn't read all 92 runs");
    }
    if (history_attempts("full", "\t2\t8\tmachine,object,backend\t") != 2 * HISTORY_MOVED ||
        history_attempts("full", "\t2\t8\tmachine,object,backend,wavefront\t") != 2 * (HISTORY_CYCLES - HISTORY_MOVED))
    {
        fail("each cycle must be judged by its own commit's worker, before the move and after it");
    }

    char sealed[PATH_MAX];
    char partial[PATH_MAX];
    snprintf(sealed, sizeof(sealed), "%s/history-full/sealed/evidence.tsv", work);
    snprintf(partial, sizeof(partial), "%s/history-exhausted/sealed/evidence.tsv", work);
    history_write_sealed(history_overlay("reused"), sealed, "main");
    history_write_sealed(history_overlay("resumed"), partial, "main");
    // A failed rerun of an old cycle's admission, after its evidence was sealed.
    const char* overlay = history_overlay("rerun");
    const HistoryRun rerun = history_run(20, true, 2, "failure", first_midnight);
    history_write_sealed(overlay, sealed, "main");
    history_write_run(overlay, &rerun);
    history_write_day(overlay, first_midnight, 20, &rerun, 0);
    // An old day whose listing counts a row it doesn't show, and an old run whose sealed row no longer matches and whose
    // record has gone.
    overlay = history_overlay("changed");
    history_write_sealed(overlay, sealed, "main");
    history_write_day(overlay, first_midnight, 20, NULL, 3);
    char* evidence = slurp(sealed);
    char* stale = replace_once(evidence, "\t10041\t1\t", "\t10041\t2\t");
    snprintf(path, sizeof(path), "%s/stale.tsv", work);
    write_file(path, stale);
    free(stale);
    overlay = history_overlay("lost");
    history_write_sealed(overlay, path, "main");
    char endpoint[256];
    snprintf(endpoint, sizeof(endpoint), "actions/artifacts/%lld/zip", (HISTORY_FIRST + 20 * 2 + 1) * 1000LL + 1);
    history_answer(overlay, endpoint, "not a zip");
    // Runs whose sealed envelope is whole but whose record is absent, whose facts are, or that lost one row.
    char* hollow = history_hollow(evidence, 10041, "record\t", true);
    hollow = history_hollow(hollow, 10043, "fact\t", true);
    hollow = history_hollow(hollow, 10045, "fact\t", false);
    snprintf(path, sizeof(path), "%s/hollow.tsv", work);
    write_file(path, hollow);
    free(hollow);
    history_write_sealed(history_overlay("hollow"), path, "main");
    // Sealed evidence that is cut, another collector's or not main's is no evidence: the runs are read again.
    const char* const refused[] = { "cut", "foreign", "branch" };
    for (int i = 0; i < 3; i += 1)
    {
        snprintf(path, sizeof(path), "%s/refused.tsv", work);
        char* text = i == 0 ? replace_once(evidence, "end\t92\n", "") : i == 1 ? replace_once(evidence, "reader\t", "reader\t0") : strdup(evidence);
        write_file(path, text);
        free(text);
        history_write_sealed(history_overlay(refused[i]), path, i == 2 ? "topic" : "main");
    }
    free(evidence);

    const pid_t reused = history_start("reused", 300);
    const pid_t resumed = history_start("resumed", 900);
    const pid_t rerunning = history_start("rerun", 300);
    const pid_t changed = history_start("changed", 300);
    const pid_t lost = history_start("lost", 300);
    const pid_t hollowed = history_start("hollow", 300);
    pid_t refusals[3];
    for (int i = 0; i < 3; i += 1)
    {
        refusals[i] = history_start(refused[i], 60);
    }
    history_finish(reused, "reused", 0, report);
    expect_file(report, "^## Latest closed cycle: 2026-12-22 — complete-at-pin$", "sealed history leaves the budget to the newest cycle");
    expect_file(report, "Its evidence: 2 attempts read by this observation, 0 by an earlier one", "the newest cycle is never reused evidence");
    expect_file(report, "\\*\\*Historical evidence\\*\\*, collected 2026-12-22T.* by \\[observer 6000\\]", "reused evidence names its observer");
    if (history_attempts("reused", "\treused\t6000\t") != 90 || history_attempts("reused", "\tfresh\t") != 2)
    {
        fail("a sealed history wasn't reused for every settled run and no other");
    }
    snprintf(path, sizeof(path), "%s/history-reused/sealed/evidence.tsv", work);
    if (count_lines_starting(path, "run\t") != 92)
    {
        fail("reused evidence wasn't sealed again for the next observer");
    }
    history_finish(hollowed, "hollow", 0, report);
    expect_file(report, "^46 closed cycles: 46 complete", "damaged sealed runs are read again, not reused");
    snprintf(path, sizeof(path), "%s/history-hollow/notes.tsv", work);
    if (history_attempts("hollow", "\tfresh\t") != 5 || history_attempts("hollow", "\treused\t") != 87 || count_lines_starting(path, "sealed-run-") != 3)
    {
        fail("exactly the three damaged sealed runs must be read again");
    }
    char healed[PATH_MAX];
    snprintf(healed, sizeof(healed), "%s/history-hollow/sealed/evidence.tsv", work);
    if (count_lines_starting(healed, "record\t") != count_lines_starting(sealed, "record\t") ||
        count_lines_starting(healed, "fact\t") != count_lines_starting(sealed, "fact\t"))
    {
        fail("the next observer would get the damaged evidence again");
    }
    history_finish(resumed, "resumed", 0, report);
    expect_file(report, "^46 closed cycles: 46 complete", "a second observer finishes the history the first one's budget left");
    if (history_requests("full") <= 900)
    {
        fail("the resumed history's budget would have read all of it without sealed evidence");
    }
    history_finish(rerunning, "rerun", 0, report);
    expect_file(report, "^## 2026-11-27 — failed$", "a rerun replaces its cycle's sealed evidence");
    expect_file(report, "^46 closed cycles: 45 complete, 1 known incomplete, 0 awaiting evidence", "a rerun changes no other cycle");
    history_finish(changed, "changed", 2, report);
    expect_file(report, "^## 2026-11-29 — complete-at-pin$", "an incomplete listing doesn't reach cycles its day can't hold");
    expect_file(report, "^## 2026-11-28 — awaiting-evidence$", "an incomplete listing can hide the next date's preparation");
    expect_file(report, "^## 2026-11-07 — awaiting-evidence$", "an incomplete listing can hide a later run of an earlier cycle");
    history_finish(lost, "lost", 2, report);
    expect_file(report, "^## 2026-11-27 — awaiting-evidence$", "an unreadable record keeps its cycle unavailable");
    expect_file(report, "^46 closed cycles: 45 complete, 0 known incomplete, 1 awaiting evidence", "an unreadable record costs one cycle");
    for (int i = 0; i < 3; i += 1)
    {
        history_finish(refusals[i], refused[i], 2, report);
        if (history_attempts(refused[i], "\treused\t") != 0)
        {
            fail("%s sealed evidence was reused", refused[i]);
        }
        expect_file(report, "^## Latest closed cycle: 2026-12-22 — complete-at-pin$", "refused sealed evidence costs only repeated reads");
    }
}

// The measured commit's worker is at one place after #6269's move and at another before it. The second is asked for only
// when the API says that the first isn't there, and its answer passes the same checks.
static void test_moved_worker(const char* calls_path)
{
    char path[PATH_MAX];
    run_case("after-move", 0);
    expect_file_contains(calls_path, "/contents/src/buster/tools/ci/nightly.c?ref=", "a commit is asked for the present place");
    expect_file_not_matching(calls_path, "/contents/tools/ci/", "a commit from after the move was asked for the old place");
    run_case("before-move", 0);
    snprintf(path, sizeof(path), "%s/before-move/report.md", work);
    expect_file(path, "complete-at-pin", "a cycle measured before the move keeps its verdict");
    snprintf(path, sizeof(path), "%s/before-move/observations.tsv", work);
    expect_file(path, "^attempt\t700\t1\t.*\t2\t8\tmachine,object,backend\t2026-11-26\tfresh\t", "its window and blocks are its own commit's");
    snprintf(path, sizeof(path), "%s/before-move/requests.tsv", work);
    if (count_lines_containing(path, "\t1\tabsent\trepos/buster14a/buster/contents/src/buster/tools/ci/nightly.c?ref=") != 1 ||
        count_lines_containing(path, "\t1\tok\trepos/buster14a/buster/contents/tools/ci/nightly.c?ref=") != 1 ||
        count_lines_starting(path, "worker-") != 2 || count_lines_starting(calls_path, "sleep ") != 0)
    {
        fail("a commit from before the move costs one read of each place and no pause");
    }
    run_case("before-move-narrow", 1);
    snprintf(path, sizeof(path), "%s/before-move-narrow/report.md", work);
    expect_file(path, "hardware outside the original window", "a commit from before the move keeps its own narrower window");
    const char* const refused[] = {
        "before-move-wrong-blob", "before-move-wrong-size", "before-move-new-path", "new-place-old-path", "new-place-unreadable",
        "new-place-timeout", "new-place-malformed", "neither-place"
    };
    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); i += 1)
    {
        run_case(refused[i], 2);
        const bool asked = strncmp(refused[i], "new-place", 9) != 0;
        if ((count_lines_containing(calls_path, "/contents/tools/ci/") != 0) != asked)
        {
            fail("%s: only a commit without the present place is asked for the old one", refused[i]);
        }
        snprintf(path, sizeof(path), "%s/%s/notes.tsv", work, refused[i]);
        expect_file(path, "^worker-.*Immutable worker window is unavailable", "an unproven worker supplies no window");
        snprintf(path, sizeof(path), "%s/%s/report.md", work, refused[i]);
        expect_file(path, "^## 2026-11-26 — awaiting-evidence$", "an unproven worker supplies no verdict");
    }
}

int main(int argc, char** argv)
{
    char template[] = "/tmp/nightly-observe.XXXXXX";
    if (mkdtemp(template) == NULL)
    {
        fail("cannot create temporary directory");
    }
    snprintf(work, sizeof(work), "%s", template);
    snprintf(fixtures, sizeof(fixtures), "%s/fixtures", work);
    run_checked("mkdir -p '%s' '%s/bin' '%s/sleeping'", fixtures, work, work);
    char tool[PATH_MAX];
    char nightly[PATH_MAX];
    char sanitize[PATH_MAX];
    char gh[PATH_MAX];
    snprintf(tool, sizeof(tool), "%s/nightly-observe", work);
    snprintf(nightly, sizeof(nightly), "%s/nightly", work);
    snprintf(sanitize, sizeof(sanitize), "%s/nightly-sanitize", work);
    snprintf(gh, sizeof(gh), "%s/bin/gh", work);
    run_checked("clang -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing src/buster/tools/ci/nightly-observe.c -o '%s'", tool);
    run_checked("cc -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing src/buster/tools/ci/nightly.c -o '%s'", nightly);
    if (argc == 1)
    {
        run_checked("'%s' --self-test", nightly);
        run_checked("cc -std=c17 -O1 -g -Wall -Wextra -Werror -fno-strict-aliasing -fsanitize=address,undefined -fno-sanitize-recover=all src/buster/tools/ci/nightly.c -o '%s'", sanitize);
        run_checked("ASAN_OPTIONS='detect_leaks=1:abort_on_error=1' UBSAN_OPTIONS='halt_on_error=1' '%s' --self-test", sanitize);
    }
    else if (argc != 2 || strcmp(argv[1], "--glue-only") != 0)
    {
        fail("usage: nightly-observe [--glue-only]");
    }
    const char* sha = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
    const char* other = "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb";
    char* snapshot = capture("date -u -d '2026-11-26 10:00:00' +%%s");
    char* pinned = capture("date -u -d '2026-11-25 21:15:00' +%%s");
    if (snapshot == NULL || pinned == NULL)
    {
        fail("cannot compute fixture timestamps");
    }
    snprintf(snapshot_value, sizeof(snapshot_value), "%s", snapshot);
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/ledger.tsv", fixtures);
    char* ledger = NULL;
    if (asprintf(&ledger, "# buster-nightly-ledger 1\ncycle\t2026-11-26\t%s\t9000\t%s\n", sha, pinned) < 0)
    {
        fail("out of memory");
    }
    if (!write_file(path, ledger))
    {
        fail("cannot write ledger");
    }
    free(ledger);
    inside_fixtures_zip(fixtures, "ledger.zip", "ledger.tsv");
    write_file(path, "# buster-nightly-ledger 1\n");
    inside_fixtures_zip(fixtures, "empty-ledger.zip", "ledger.tsv");
    write_worker("worker", worker_place, 2, 8, "    \"machine\",\n    \"object\",\n    \"backend\",\n    \"wavefront\",\n");
    write_worker("worker-historical", worker_place, 2, 8, "    \"machine\",\n    \"object\",\n    \"backend\",\n");
    write_worker("worker-undeclared", worker_place, 2, 8, NULL);
    write_worker("worker-before", worker_place_before, 2, 8, "    \"machine\",\n    \"object\",\n    \"backend\",\n");
    write_worker("worker-before-narrow", worker_place_before, 4, 7, NULL);
    char* run1 = NULL;
    if (asprintf(&run1,
        "{\"id\":700,\"run_attempt\":1,\"event\":\"workflow_dispatch\",\"status\":\"completed\",\"conclusion\":\"success\","
        "\"head_sha\":\"%s\",\"path\":\".github/workflows/9700x.yml\",\"head_branch\":\"nightly/%s\","
        "\"created_at\":\"2026-11-26T01:15:00Z\",\"run_started_at\":\"2026-11-26T01:15:00Z\",\"updated_at\":\"2026-11-26T01:55:00Z\","
        "\"head_repository\":{\"id\":1421805693},\"display_title\":\"Nightly snapshot (admit) of %s [20261126.9000.1.admit]\"}\n",
        sha, sha, sha) < 0)
    {
        fail("out of memory");
    }
    char run1_path[PATH_MAX];
    char run2_path[PATH_MAX];
    char jobs1_path[PATH_MAX];
    char jobs2_path[PATH_MAX];
    snprintf(run1_path, sizeof(run1_path), "%s/run-1.json", fixtures);
    snprintf(run2_path, sizeof(run2_path), "%s/run-2.json", fixtures);
    snprintf(jobs1_path, sizeof(jobs1_path), "%s/jobs-1.json", fixtures);
    snprintf(jobs2_path, sizeof(jobs2_path), "%s/jobs-2.json", fixtures);
    write_file(run1_path, run1);
    char* run2 = replace_once(run1, "\"run_attempt\":1", "\"run_attempt\":2");
    run2 = replace_once(run2, "\"run_started_at\":\"2026-11-26T01:15:00Z\"", "\"run_started_at\":\"2026-11-26T02:00:00Z\"");
    run2 = replace_once(run2, "\"updated_at\":\"2026-11-26T01:55:00Z\"", "\"updated_at\":\"2026-11-26T02:30:00Z\"");
    run2 = replace_once(run2, "\"conclusion\":\"success\"", "\"conclusion\":\"failure\"");
    write_file(run2_path, run2);
    free(run2);
    const char jobs1[] =
        "{\"total_count\":1,\"jobs\":[{\"id\":1001,\"run_id\":700,\"run_attempt\":1,\"status\":\"completed\","
        "\"conclusion\":\"success\",\"name\":\"Native tests and benchmarks on Benchpress (Ryzen 7 9700X)\","
        "\"started_at\":\"2026-11-26T01:20:00Z\",\"completed_at\":\"2026-11-26T01:50:00Z\"}]}\n";
    write_file(jobs1_path, jobs1);
    char* jobs2 = replace_once(jobs1, "\"id\":1001", "\"id\":1002");
    jobs2 = replace_once(jobs2, "\"run_attempt\":1", "\"run_attempt\":2");
    jobs2 = replace_once(jobs2, "\"conclusion\":\"success\"", "\"conclusion\":\"failure\"");
    jobs2 = replace_once(jobs2, "\"started_at\":\"2026-11-26T01:20:00Z\"", "\"started_at\":\"2026-11-26T02:05:00Z\"");
    write_replaced(jobs2_path, jobs2, "\"completed_at\":\"2026-11-26T01:50:00Z\"", "\"completed_at\":\"2026-11-26T02:25:00Z\"");
    free(jobs2);
    char* record = replace_all(record_template, "@SHA@", sha);
    record = replace_all(record, "@OTHER@", other);
    snprintf(path, sizeof(path), "%s/record.tsv", fixtures);
    write_file(path, record);
    inside_fixtures_zip(fixtures, "record-1.zip", "record.tsv");
    char* campaign_record = replace_once(record, "buster-coverage-record-1", "buster-coverage-record-2");
    if (asprintf(&campaign_record, "%s%s", campaign_record, "hardware_protocol\tcampaign\n") < 0)
    {
        fail("out of memory");
    }
    char campaign_dir[PATH_MAX];
    snprintf(campaign_dir, sizeof(campaign_dir), "%s/campaign-record", fixtures);
    run_checked("mkdir -p '%s'", campaign_dir);
    snprintf(path, sizeof(path), "%s/record.tsv", campaign_dir);
    write_file(path, campaign_record);
    inside_fixtures_zip(campaign_dir, "../campaign-record.zip", "record.tsv");
    char* campaign_run = replace_once(run1, "\"updated_at\":\"2026-11-26T01:55:00Z\"", "\"updated_at\":\"2026-11-26T07:25:00Z\"");
    char campaign_run_path[PATH_MAX];
    char campaign_jobs_path[PATH_MAX];
    char campaign_rerun_run1[PATH_MAX];
    char campaign_rerun_run2[PATH_MAX];
    char campaign_rerun_jobs1[PATH_MAX];
    char campaign_rerun_jobs2[PATH_MAX];
    snprintf(campaign_run_path, sizeof(campaign_run_path), "%s/campaign-run.json", fixtures);
    snprintf(campaign_jobs_path, sizeof(campaign_jobs_path), "%s/campaign-jobs.json", fixtures);
    snprintf(campaign_rerun_run1, sizeof(campaign_rerun_run1), "%s/campaign-rerun-1.json", fixtures);
    snprintf(campaign_rerun_run2, sizeof(campaign_rerun_run2), "%s/campaign-rerun-2.json", fixtures);
    snprintf(campaign_rerun_jobs1, sizeof(campaign_rerun_jobs1), "%s/campaign-rerun-jobs-1.json", fixtures);
    snprintf(campaign_rerun_jobs2, sizeof(campaign_rerun_jobs2), "%s/campaign-rerun-jobs-2.json", fixtures);
    write_file(campaign_run_path, campaign_run);
    char* rerun_run1 = replace_once(campaign_run, "\"conclusion\":\"success\"", "\"conclusion\":\"failure\"");
    rerun_run1 = replace_once(rerun_run1, "\"updated_at\":\"2026-11-26T07:25:00Z\"", "\"updated_at\":\"2026-11-26T06:39:00Z\"");
    write_file(campaign_rerun_run1, rerun_run1);
    free(rerun_run1);
    char* rerun_run2 = replace_once(campaign_run, "\"run_attempt\":1", "\"run_attempt\":2");
    rerun_run2 = replace_once(rerun_run2, "\"run_started_at\":\"2026-11-26T01:15:00Z\"", "\"run_started_at\":\"2026-11-26T06:40:00Z\"");
    write_file(campaign_rerun_run2, rerun_run2);
    free(rerun_run2);
    write_campaign_jobs(campaign_jobs_path, false);
    write_campaign_jobs(campaign_rerun_jobs1, true);
    write_campaign_rerun_jobs2(campaign_rerun_jobs2);
    char member[PATH_MAX];
    snprintf(member, sizeof(member), "%s/record.tsv", campaign_dir);
    char* failed_campaign = replace_once(campaign_record, "benchmark_result\tsuccess", "benchmark_result\tfailure");
    failed_campaign = replace_once(failed_campaign, "outcome\tcomplete", "outcome\tfailed");
    write_file(member, failed_campaign);
    inside_fixtures_zip(campaign_dir, "../campaign-rerun-record-1.zip", "record.tsv");
    free(failed_campaign);
    char* attempt_two_campaign = replace_once(campaign_record, "attempt\t1", "attempt\t2");
    write_file(member, attempt_two_campaign);
    inside_fixtures_zip(campaign_dir, "../campaign-rerun-record-2.zip", "record.tsv");
    free(attempt_two_campaign);
    char* record2 = replace_once(record, "attempt\t1", "attempt\t2");
    record2 = replace_once(record2, "benchmark_result\tsuccess", "benchmark_result\tfailure");
    record2 = replace_once(record2, "native\tpassed", "native\tstarted");
    record2 = replace_once(record2, "outcome\tcomplete", "outcome\tblocked-native");
    snprintf(path, sizeof(path), "%s/record.tsv", fixtures);
    write_file(path, record2);
    inside_fixtures_zip(fixtures, "record-2.zip", "record.tsv");
    free(record2);
    free(record);
    free(campaign_record);
    free(campaign_run);
    if (!write_executable(gh, fake_gh))
    {
        fail("cannot write fake gh");
    }
    char sleeping_dir[PATH_MAX];
    char sleeping_sleep[PATH_MAX];
    snprintf(sleeping_dir, sizeof(sleeping_dir), "%s/sleeping", work);
    snprintf(sleeping_sleep, sizeof(sleeping_sleep), "%s/sleep", sleeping_dir);
    if (!write_executable(sleeping_sleep, "#!/bin/sh\necho \"sleep $*\" >> \"$FIXTURES/calls.log\"\n"))
    {
        fail("cannot write fake sleep");
    }
    char* calls_path = NULL;
    if (asprintf(&calls_path, "%s/calls.log", fixtures) < 0)
    {
        fail("out of memory");
    }
    // The long history shares only the built tools and the worker answer with the single-cycle cases, so both run at once.
    fflush(NULL);
    const pid_t history_tests = fork();
    if (history_tests == 0)
    {
        test_history();
        _exit(0);
    }
    if (history_tests < 0)
    {
        fail("cannot fork");
    }
    run_case("complete", 0);
    char expected_path[PATH_MAX];
    snprintf(expected_path, sizeof(expected_path), "%s/complete/report.md", work);
    expect_file(expected_path, "complete-at-pin", "exact full native record completes at the pin");
    snprintf(expected_path, sizeof(expected_path), "%s/complete/observations.tsv", work);
    expect_file(expected_path, "^attempt\t700\t1\t[0-9]+\t1001\t[0-9]+\t[0-9]+\tcomplete\tpresent\t[0-9]+\t2\t8\tmachine,object,backend,wavefront\t2026-11-26\tfresh\t0\t[0-9]+$",
        "attempt, native timestamps, worker window and campaign blocks retained");
    expect_file_contains(calls_path, "/attempts/1/jobs", "collection asks for the exact attempt jobs");
    snprintf(expected_path, sizeof(expected_path), "%s/complete/records/700-1.tsv", work);
    if (!nonempty_file(expected_path))
    {
        fail("raw coverage record not retained");
    }
    snprintf(expected_path, sizeof(expected_path), "%s/complete/raw/ledger-coordinators.json", work);
    expect_file(expected_path, "failure", "fixture used a failed coordinator");
    if (count_lines_starting(calls_path, "sleep ") != 0)
    {
        fail("a collection whose reads all succeed paused");
    }
    run_case("created-skew", 0);
    snprintf(expected_path, sizeof(expected_path), "%s/created-skew/report.md", work);
    expect_file(expected_path, "complete-at-pin", "attempt creation skew does not erase full native evidence");
    snprintf(expected_path, sizeof(expected_path), "%s/created-skew/raw/run-700-1.json", work);
    expect_file(expected_path, "2026-11-26T01:15:01Z", "original attempt creation retained unchanged");
    char complete_attempts[PATH_MAX];
    char skew_attempts[PATH_MAX];
    snprintf(complete_attempts, sizeof(complete_attempts), "%s/complete/attempts/700-1.tsv", work);
    snprintf(skew_attempts, sizeof(skew_attempts), "%s/created-skew/attempts/700-1.tsv", work);
    if (!files_equal(complete_attempts, skew_attempts))
    {
        fail("normalized facts lost the canonical run creation");
    }
    run_case("wrong-run", 2);
    run_case("wrong-attempt-metadata", 2);
    run_case("wrong-target", 2);
    run_case("invalid-created", 2);
    const char* wrong_names[] = { "wrong-run", "wrong-attempt-metadata", "wrong-target", "invalid-created" };
    for (size_t i = 0; i < 4; i += 1)
    {
        snprintf(expected_path, sizeof(expected_path), "%s/%s/notes.tsv", work, wrong_names[i]);
        expect_file(expected_path, "Attempt metadata disagrees with its run", "true attempt metadata mismatch must remain unavailable");
    }
    run_case("no-attempt", 1);
    snprintf(expected_path, sizeof(expected_path), "%s/no-attempt/report.md", work);
    expect_file(expected_path, "not-attempted", "whole missing date is not success");
    expect_file(expected_path, "no pin and no snapshot admission", "missing dates are not inferred from retained pins");
    run_case("targeted", 1);
    snprintf(expected_path, sizeof(expected_path), "%s/targeted/report.md", work);
    expect_file(expected_path, "not-attempted", "targeted work supplies no full obligation");
    run_case("api-failure", 2);
    snprintf(expected_path, sizeof(expected_path), "%s/api-failure/observations.tsv", work);
    expect_file(expected_path, "^collection\t[0-9]+\t[0-9]+\tpartial$", "API failure stays explicit");
    expect_file(expected_path, "^gap\t0000-00-00\t2026-11-27\truns-2026-11-26-1\t", "an unread day names the cycles it can hide");
    snprintf(expected_path, sizeof(expected_path), "%s/api-failure/requests.tsv", work);
    expect_file(expected_path, "^runs-2026-11-26-1\t2\tfailed\t", "a failed read is tried again");
    if (count_lines_starting(calls_path, "sleep ") != count_lines_containing(expected_path, "\t1\tfailed\t") ||
        !calls_only_sleep_or_endpoint(calls_path))
    {
        fail("each failed first read pauses 1 s before its second, and nothing else pauses");
    }
    run_case("stale", 2);
    run_case("cap", 2);
    run_case("wrong-repository", 2);
    run_case("hidden-admission", 2);
    run_case("new-admission", 2);
    run_case("bad-publication", 2);
    run_case("wrong-attempt", 2);
    run_case("wrong-worker", 2);
    test_moved_worker(calls_path);
    run_case("missing-record", 2);
    run_case("expired", 2);
    run_case("rerun", 1);
    snprintf(expected_path, sizeof(expected_path), "%s/rerun/observations.tsv", work);
    expect_file(expected_path, "^attempt\t700\t2\t", "later rerun preserved");
    expect_file_contains(calls_path, "/attempts/2/jobs", "latest jobs never substitute for earlier attempts");
    char rerun1[PATH_MAX];
    char rerun2[PATH_MAX];
    snprintf(rerun1, sizeof(rerun1), "%s/rerun/records/700-1.tsv", work);
    snprintf(rerun2, sizeof(rerun2), "%s/rerun/records/700-2.tsv", work);
    if (!nonempty_file(rerun1) || !nonempty_file(rerun2))
    {
        fail("rerun erased an original record");
    }
    run_case("inherited", 2);
    run_case("campaign-complete", 0);
    snprintf(expected_path, sizeof(expected_path), "%s/campaign-complete/report.md", work);
    expect_file(expected_path, "complete-at-pin", "all native blocks complete independently of later hosted reporting");
    snprintf(expected_path, sizeof(expected_path), "%s/campaign-complete/observations.tsv", work);
    expect_file(expected_path, "^attempt\t700\t1\t[0-9]+\t1100\t1795656000\t1795676400\tcomplete\tpresent\t",
        "campaign timing uses actual hardware, not the hosted aggregate");
    run_case("campaign-missing", 2);
    run_case("campaign-skipped", 2);
    run_case("campaign-summary-only", 2);
    run_case("campaign-dup-prepare", 0);
    snprintf(expected_path, sizeof(expected_path), "%s/campaign-dup-prepare/report.md", work);
    expect_file(expected_path, "complete-at-pin", "two distinct skipped prepare-hosted-tools jobs do not withhold a complete campaign");
    run_case("campaign-dup-prepare-three", 2);
    run_case("campaign-dup-prepare-mixed", 2);
    run_case("campaign-dup-block", 2);
    // The measured commit's own block set decides (#5838): a commit from before `wavefront` completes with its three,
    // and neither set passes for the other.
    run_case("campaign-historical", 0);
    snprintf(expected_path, sizeof(expected_path), "%s/campaign-historical/report.md", work);
    expect_file(expected_path, "complete-at-pin", "a historical campaign completes with its own commit's blocks");
    run_case("campaign-historical-extra", 2);
    run_case("campaign-undeclared", 2);
    run_case("campaign-late", 1);
    snprintf(expected_path, sizeof(expected_path), "%s/campaign-late/report.md", work);
    expect_file(expected_path, "hardware outside the original window", "a late block cannot use the hosted reporting grace");
    run_case("campaign-rerun-complete", 0);
    snprintf(expected_path, sizeof(expected_path), "%s/campaign-rerun-complete/report.md", work);
    expect_file(expected_path, "complete-at-pin", "failed-job rerun reuses independently verified prior preparation and successful blocks");
    snprintf(expected_path, sizeof(expected_path), "%s/campaign-rerun-complete/observations.tsv", work);
    expect_file(expected_path, "^attempt\t700\t2\t[0-9]+\t1100\t1795656000\t1795676400\tcomplete\tpresent\t",
        "rerun hardware timing retains the original preparation and current final block");
    snprintf(expected_path, sizeof(expected_path), "%s/campaign-rerun-complete/attempts/700-2.tsv", work);
    if (count_lines_starting(expected_path, "job") != 6)
    {
        fail("rerun does not contain exactly the latest six hardware/aggregate jobs");
    }
    expect_file_contains(calls_path, "/attempts/1/jobs", "campaign rerun reads the first attempt independently");
    expect_file_contains(calls_path, "/attempts/2/jobs", "campaign rerun reads the latest attempt independently");
    run_case("campaign-rerun-latest-failed", 2);
    run_case("campaign-rerun-wrong-attempt", 2);
    run_case("campaign-rerun-unavailable", 2);
    const char* timestamp_names[] = {
        "campaign-null-finish", "campaign-missing-finish", "campaign-reversed-times", "campaign-rerun-missing-finish"
    };
    for (size_t i = 0; i < 4; i += 1)
    {
        run_case(timestamp_names[i], 2);
        snprintf(expected_path, sizeof(expected_path), "%s/%s/notes.tsv", work, timestamp_names[i]);
        expect_file(expected_path, "Native job timestamps are invalid",
            "every successful native block needs valid ordered timestamps, including inherited jobs");
    }
    int history_status = 0;
    if (waitpid(history_tests, &history_status, 0) != history_tests || !WIFEXITED(history_status) || WEXITSTATUS(history_status) != 0)
    {
        fail("the 46-cycle history failed");
    }
    char reused_log[PATH_MAX];
    snprintf(reused_log, sizeof(reused_log), "%s/reused.log", work);
    int reuse_status = run("GITHUB_REPOSITORY=buster14a/buster '%s' '%s/complete' > '%s' 2>&1", tool, work, reused_log);
    if (reuse_status == 0)
    {
        fail("reused output directory accepted stale files");
    }
    const char* workflow = ".github/workflows/nightly-observe.yml";
    expect_file(workflow, "group: nightly-observe-.*github.run_id", "scheduled observer needs its own run-id concurrency group");
    expect_file_contains(workflow, "actions: read", "observer must read Actions evidence");
    expect_file_not_matching(workflow, "actions: write|contents: write|runs-on:.*self-hosted|workflow_run:|needs:.*(prepare|window)",
        "observer depends on coordinator or can mutate work");
    char workflow_executable[PATH_MAX];
    char workflow_invoked[PATH_MAX];
    char workflow_output[PATH_MAX];
    if (!workflow_observer_paths(workflow, workflow_executable, sizeof(workflow_executable),
            workflow_invoked, sizeof(workflow_invoked), workflow_output, sizeof(workflow_output)))
    {
        fail("observer workflow compile and invocation paths are not parseable");
    }
    if (strcmp(workflow_executable, workflow_invoked) != 0)
    {
        fail("observer workflow does not invoke its compiled tool: %s", workflow_invoked);
    }
    size_t executable_length = strlen(workflow_executable);
    size_t output_length = strlen(workflow_output);
    if (strcmp(workflow_executable, workflow_output) == 0 ||
        (executable_length > output_length && strncmp(workflow_executable, workflow_output, output_length) == 0 &&
         workflow_executable[output_length] == '/') ||
        (output_length > executable_length && strncmp(workflow_output, workflow_executable, executable_length) == 0 &&
         workflow_output[executable_length] == '/'))
    {
        fail("observer executable path collides with its report output directory: %s", workflow_output);
    }
    char report_reference[PATH_MAX + 32];
    int report_length = snprintf(report_reference, sizeof(report_reference), "%s/report.md", workflow_output);
    if (report_length < 0 || (size_t)report_length >= sizeof(report_reference) || !file_contains(workflow, report_reference))
    {
        fail("observer workflow does not read its report from the output directory");
    }
    char runner_temp[PATH_MAX];
    char workflow_tool_path[PATH_MAX];
    char workflow_output_dir[PATH_MAX];
    snprintf(runner_temp, sizeof(runner_temp), "%s/runner-temp", work);
    if (!runner_temp_path(workflow_executable, workflow_tool_path, sizeof(workflow_tool_path), runner_temp) ||
        !runner_temp_path(workflow_output, workflow_output_dir, sizeof(workflow_output_dir), runner_temp))
    {
        fail("observer workflow paths are not rooted at RUNNER_TEMP");
    }
    run_checked("mkdir -p '%s' && cp -- '%s' '%s' && : > '%s'", runner_temp, tool, workflow_tool_path, calls_path);
    char workflow_log[PATH_MAX];
    snprintf(workflow_log, sizeof(workflow_log), "%s/workflow-paths.log", work);
    const char* environment_path = getenv("PATH");
    int workflow_status = run(
        "PATH='%s/sleeping:%s' FIXTURES='%s' CASE='complete' GITHUB_REPOSITORY=buster14a/buster GITHUB_RUN_ID= "
        "NIGHTLY_OBSERVE_GH='%s' NIGHTLY_OBSERVE_SINCE=2026-11-26 NIGHTLY_OBSERVE_NOW='%s' "
        "NIGHTLY_OBSERVE_MAX_PAGES=1 NIGHTLY_OBSERVE_TEST_TOOL='%s' '%s' '%s' > '%s' 2>&1",
        work, environment_path != NULL ? environment_path : "", fixtures, gh, snapshot_value, nightly,
        workflow_tool_path, workflow_output_dir, workflow_log);
    if (workflow_status != 0)
    {
        char* log = slurp(workflow_log);
        fail("workflow-shaped observer invocation returned %d\n%s", workflow_status, log != NULL ? log : "");
    }
    char workflow_report[PATH_MAX];
    snprintf(workflow_report, sizeof(workflow_report), "%s/report.md", workflow_output_dir);
    if (!nonempty_file(workflow_report))
    {
        fail("workflow-shaped observer invocation left no report");
    }
    char* workflow_text = slurp(workflow);
    if (workflow_text == NULL || count_occurrences(workflow_text, "timezone: Europe/Madrid") != 3)
    {
        free(workflow_text);
        fail("independent observer schedules changed without fixture update");
    }
    free(workflow_text);
    expect_file_contains(workflow, "path: ${{ runner.temp }}/nightly-observe/sealed/evidence.tsv", "settled evidence must reach later observers");
    expect_file_contains(workflow, "name: nightly-evidence-${{ github.run_id }}-", "later observers find sealed evidence by its run");
    expect_file_contains(workflow, "retention-days: 90", "observer must retain original decisions and evidence");
    printf("nightly-observe: bounded collection and independent workflow fixtures passed\n");
    free(snapshot);
    free(pinned);
    free(calls_path);
    (void)run("rm -rf -- '%s'", work);
    return 0;
}
