// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// src/buster/tools/ci/vector-draw.c's collector, candidates, product waits and verdict (#2033, #2032) against separate
// fake artifact and REST services: an assignment by rank, early when enough qualified and late when every candidate
// decided or ended; a later draw's missing items; a pool of four configurations, the costliest items first; a candidate
// that takes its item and its configuration's settings, one ranked out, one that doesn't qualify; a rerun of the failed
// jobs, whose holder retakes its item or fails on a CPU that doesn't qualify; an item that waits for its
// configuration's product, from the attempt its builder last ran in, and fails when the builder ended without one,
// when no candidate can build it, or on two; and the verdict's passes, its incomplete and failed items, its products
// and its reruns. The REST fake charges each page and emits quota headers; artifact polling must never reach REST.
// Request bounds, reserve handling and complete snapshots cover #2309. No network.
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <limits.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

static char work[PATH_MAX];
static char root[PATH_MAX];
static char draw_bin[PATH_MAX];
static char output_path[PATH_MAX];
static char env_path[PATH_MAX];
static char fixture_path[PATH_MAX];
static char log_path[PATH_MAX];
static unsigned checks;

static void fail(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    fputs("vector-draw fixture: ", stderr);
    vfprintf(stderr, format, arguments);
    fputc('\n', stderr);
    va_end(arguments);
    exit(1);
}

static void pass(void)
{
    checks += 1;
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

static bool write_text(const char* path, const char* text)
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
    return write_text(path, text) && chmod(path, 0755) == 0;
}

static bool truncate_file(const char* path)
{
    return write_text(path, "");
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

static bool file_contains(const char* path, const char* needle)
{
    char* data = slurp(path);
    bool found = data != NULL && strstr(data, needle) != NULL;
    free(data);
    return found;
}

static bool file_has_line(const char* path, const char* wanted)
{
    char* data = slurp(path);
    bool found = false;
    if (data != NULL)
    {
        char* at = data;
        while (*at != 0 && !found)
        {
            char* newline = strchr(at, '\n');
            if (newline != NULL)
            {
                *newline = 0;
            }
            found = strcmp(at, wanted) == 0;
            if (newline == NULL)
            {
                break;
            }
            at = newline + 1;
        }
        free(data);
    }
    return found;
}

static long long count_lines(const char* path)
{
    char* data = slurp(path);
    long long count = 0;
    if (data != NULL)
    {
        for (size_t i = 0; data[i] != 0; i += 1)
        {
            if (data[i] == '\n')
            {
                count += 1;
            }
        }
        if (data[0] != 0 && data[strlen(data) - 1] != '\n')
        {
            count += 1;
        }
        free(data);
    }
    return count;
}

static long long number_file(const char* path)
{
    char* data = slurp(path);
    long long value = data != NULL ? strtoll(data, NULL, 10) : 0;
    free(data);
    return value;
}

static void write_number_file(const char* path, long long value)
{
    char text[64];
    snprintf(text, sizeof(text), "%lld\n", value);
    if (!write_text(path, text))
    {
        fail("cannot write %s", path);
    }
}

static char* last_value_line(const char* path, const char* key)
{
    char* result = NULL;
    char* data = slurp(path);
    if (data != NULL)
    {
        size_t key_length = strlen(key);
        char* at = data;
        while (*at != 0)
        {
            char* newline = strchr(at, '\n');
            if (newline != NULL)
            {
                *newline = 0;
            }
            if (strncmp(at, key, key_length) == 0 && at[key_length] == '=')
            {
                free(result);
                result = strdup(at + key_length + 1);
            }
            if (newline == NULL)
            {
                break;
            }
            at = newline + 1;
        }
        free(data);
    }
    return result != NULL ? result : strdup("");
}

static char* output_value(const char* key)
{
    return last_value_line(output_path, key);
}

static char* setting_value(const char* key)
{
    return last_value_line(env_path, key);
}

static void reset_output(void)
{
    if (!truncate_file(output_path))
    {
        fail("cannot clear GITHUB_OUTPUT");
    }
}

static void reset_environment_file(void)
{
    if (!truncate_file(env_path))
    {
        fail("cannot clear GITHUB_ENV");
    }
}

static void reset_calls(void)
{
    char rest_calls[PATH_MAX];
    char artifact_calls[PATH_MAX];
    char find_calls[PATH_MAX];
    snprintf(rest_calls, sizeof(rest_calls), "%s/rest-calls", fixture_path);
    snprintf(artifact_calls, sizeof(artifact_calls), "%s/artifact-calls", fixture_path);
    snprintf(find_calls, sizeof(find_calls), "%s/find-calls", fixture_path);
    if (!truncate_file(rest_calls))
    {
        fail("cannot clear fixture state");
    }
    write_number_file(artifact_calls, 0);
    write_number_file(find_calls, 0);
}

static long long rest_calls(void)
{
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/rest-calls", fixture_path);
    return count_lines(path);
}

static long long job_calls(void)
{
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/rest-calls", fixture_path);
    char* data = slurp(path);
    long long count = 0;
    if (data != NULL)
    {
        char* at = data;
        while ((at = strstr(at, "/jobs?")) != NULL)
        {
            count += 1;
            at += 6;
        }
        free(data);
    }
    return count;
}

static long long find_calls(void)
{
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/find-calls", fixture_path);
    return number_file(path);
}

static long long artifact_calls(void)
{
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/artifact-calls", fixture_path);
    return number_file(path);
}

static long long charged(const char* name)
{
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/vector-rest/%s.tsv", getenv("RUNNER_TEMP"), name);
    return count_lines(path) - 1;
}

static void append_line(const char* path, const char* text)
{
    char* old = slurp(path);
    char* combined = NULL;
    if (old == NULL)
    {
        combined = strdup(text);
    }
    else
    {
        if (asprintf(&combined, "%s%s", old, text) < 0)
        {
            combined = NULL;
        }
    }
    free(old);
    if (combined == NULL || !write_text(path, combined))
    {
        fail("cannot append %s", path);
    }
    free(combined);
}

static void expect_string(const char* actual, const char* expected, const char* message)
{
    if (actual == NULL || strcmp(actual, expected) != 0)
    {
        fail("%s: got '%s', expected '%s'", message, actual != NULL ? actual : "", expected);
    }
}

static void expect_output(const char* key, const char* expected, const char* message)
{
    char* value = output_value(key);
    expect_string(value, expected, message);
    free(value);
}

static void expect_setting(const char* key, const char* expected, const char* message)
{
    char* value = setting_value(key);
    expect_string(value, expected, message);
    free(value);
}

static void expect_log_contains(const char* needle, const char* message)
{
    if (!file_contains(log_path, needle))
    {
        char* log = slurp(log_path);
        fail("%s: %s\nlog:\n%s", message, needle, log != NULL ? log : "");
    }
}

static char* json_escape(const char* text)
{
    size_t length = strlen(text);
    char* result = malloc(length * 2 + 1);
    size_t offset = 0;
    if (result == NULL)
    {
        fail("out of memory");
    }
    for (size_t i = 0; i < length; i += 1)
    {
        char c = text[i];
        if (c == '"' || c == '\\')
        {
            result[offset++] = '\\';
            result[offset++] = c;
        }
        else if (c == '\n')
        {
            result[offset++] = '\\';
            result[offset++] = 'n';
        }
        else if (c == '\t')
        {
            result[offset++] = '\\';
            result[offset++] = 't';
        }
        else if (c == '\r')
        {
            result[offset++] = '\\';
            result[offset++] = 'r';
        }
        else
        {
            result[offset++] = c;
        }
    }
    result[offset] = 0;
    return result;
}

static void set_artifacts(int count, const char* const* names)
{
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/artifacts.json", fixture_path);
    FILE* file = fopen(path, "wb");
    if (file == NULL)
    {
        fail("cannot write %s", path);
    }
    fputs("{\"artifacts\":[", file);
    for (int i = 0; i < count; i += 1)
    {
        char* escaped = json_escape(names[i]);
        fprintf(file, "%s{\"name\":\"%s\"}", i == 0 ? "" : ",", escaped);
        free(escaped);
    }
    fputs("]}\n", file);
    if (fclose(file) != 0)
    {
        fail("cannot close %s", path);
    }
}

static void set_jobs(int listed_attempt, int count, const char* const* specs)
{
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/jobs-%d.json", fixture_path, listed_attempt);
    FILE* file = fopen(path, "wb");
    if (file == NULL)
    {
        fail("cannot write %s", path);
    }
    fputs("{\"jobs\":[", file);
    for (int i = 0; i < count; i += 1)
    {
        char* copy = strdup(specs[i]);
        char* fields[4] = { NULL, NULL, NULL, NULL };
        int field_count = 0;
        char* at = copy;
        while (field_count < 4)
        {
            fields[field_count++] = at;
            char* bar = strchr(at, '|');
            if (bar == NULL)
            {
                break;
            }
            *bar = 0;
            at = bar + 1;
        }
        for (int j = field_count; j < 4; j += 1)
        {
            fields[j] = "";
        }
        int job_attempt = atoi(fields[2]);
        const char* started = job_attempt == listed_attempt ? "2026-11-11T15:31:41Z" : "2026-11-11T15:28:15Z";
        char* name = json_escape(fields[0]);
        char* status = json_escape(fields[1]);
        char* conclusion = json_escape(fields[3]);
        fprintf(file, "%s{\"id\":%d,\"name\":\"%s\",\"status\":\"%s\",\"run_attempt\":%d,\"started_at\":\"%s\",\"conclusion\":",
            i == 0 ? "" : ",", i + 1, name, status, listed_attempt, started);
        if (fields[3][0] == 0)
        {
            fputs("null", file);
        }
        else
        {
            fprintf(file, "\"%s\"", conclusion);
        }
        fputc('}', file);
        free(name);
        free(status);
        free(conclusion);
        free(copy);
    }
    fputs("]}\n", file);
    if (fclose(file) != 0)
    {
        fail("cannot close %s", path);
    }
}

static char* draw_spec(const char* level, const char* candidate, const char* status, const char* attempt, const char* conclusion)
{
    const char* configuration = getenv("BUSTER_VECTOR_CONFIGURATIONS");
    char* result = NULL;
    if (asprintf(&result, "Tests on Ubuntu 26.04 (vector, %s, O3) / Vector draw %s, candidate %s (Clang 23, %s, O3)|%s|%s|%s",
                 configuration, level, candidate, configuration, status, attempt, conclusion) < 0)
    {
        fail("out of memory");
    }
    return result;
}

static char* collector_spec(const char* level, const char* status, const char* attempt)
{
    const char* configuration = getenv("BUSTER_VECTOR_CONFIGURATIONS");
    char* result = NULL;
    if (asprintf(&result, "Tests on Ubuntu 26.04 (vector, %s, O3) / Vector draw %s's assignment (Clang 23, %s, O3)|%s|%s",
                 configuration, level, configuration, status, attempt) < 0)
    {
        fail("out of memory");
    }
    return result;
}

static char* fuzz_draw_spec(const char* level, const char* candidate, const char* status, const char* attempt, const char* conclusion)
{
    char* result = NULL;
    if (asprintf(&result, "libFuzzer (ASan + UBSan + leaks) / Vector draw %s, candidate %s (fuzz)|%s|%s|%s",
                 level, candidate, status, attempt, conclusion) < 0)
    {
        fail("out of memory");
    }
    return result;
}

static char* fuzz_collector_spec(const char* level, const char* status, const char* attempt)
{
    char* result = NULL;
    if (asprintf(&result, "libFuzzer (ASan + UBSan + leaks) / Vector draw %s's assignment (fuzz)|%s|%s",
                 level, status, attempt) < 0)
    {
        fail("out of memory");
    }
    return result;
}

static int draw_command(const char* environment, const char* arguments)
{
    char prefix[PATH_MAX];
    if (environment != NULL && environment[0] != 0)
    {
        snprintf(prefix, sizeof(prefix), "env %s", environment);
    }
    else
    {
        snprintf(prefix, sizeof(prefix), "env");
    }
    return run("%s '%s' %s > '%s' 2>&1", prefix, draw_bin, arguments, log_path);
}

static const char fake_gh[] =
    "#!/usr/bin/env bash\n"
    "set -euo pipefail\n"
    "path='' included=0\n"
    "while [ $# -gt 0 ]; do\n"
    "    case \"$1\" in\n"
    "        api) shift ;;\n"
    "        --include) included=1; shift ;;\n"
    "        --paginate|--jq) echo 'fake gh: unaccounted pagination/filtering' >&2; exit 1 ;;\n"
    "        -H) shift 2 ;;\n"
    "        *) path=$1; shift ;;\n"
    "    esac\n"
    "done\n"
    "[ \"$included\" -eq 1 ] || { echo 'fake gh: quota headers were not requested' >&2; exit 1; }\n"
    "printf '%s\\n' \"$path\" >> \"$FIXTURE/rest-calls\"\n"
    "count=$(wc -l < \"$FIXTURE/rest-calls\")\n"
    "status=${FIXTURE_HTTP_STATUS:-200}\n"
    "page=0\n"
    "case \"$path\" in\n"
    "    */artifacts*) echo 'fake gh: REST artifact polling is forbidden' >&2; exit 1 ;;\n"
    "    */attempts/*/jobs\\?per_page=100\\&page=*)\n"
    "        attempt=${path#*/attempts/}\n"
    "        file=\"$FIXTURE/jobs-${attempt%%/*}.json\"\n"
    "        page=${path##*&page=}\n"
    "        [[ \"$page\" =~ ^[1-9][0-9]*$ ]] || exit 1\n"
    "        [ \"${FIXTURE_FAIL_PAGE:-0}\" -ne \"$page\" ] || status=503\n"
    "        ;;\n"
    "    */attempts/[0-9]*) file='' ;;\n"
    "    *) echo \"fake gh: unexpected $path\" >&2; exit 1 ;;\n"
    "esac\n"
    "printf 'HTTP/2.0 %s Fixture\\r\\n' \"$status\"\n"
    "if [ \"${FIXTURE_OMIT_HEADERS:-0}\" -eq 0 ]; then\n"
    "    printf 'X-RateLimit-Remaining: %s\\r\\nX-RateLimit-Reset: %s\\r\\n' \"${FIXTURE_REMAINING:-$((900 - count))}\" \"${FIXTURE_RESET:-4102444800}\"\n"
    "fi\n"
    "printf '\\r\\n'\n"
    "if [ \"$status\" -ne 200 ]; then printf '{\"message\":\"fixture REST failure\"}\\n'; exit 1; fi\n"
    "if [ \"$page\" -eq 0 ]; then\n"
    "    printf '{\"run_started_at\":\"2026-11-11T15:31:37Z\"}\\n'\n"
    "else\n"
    "    [ -e \"$file\" ] || { echo \"fake gh: no $file\" >&2; exit 1; }\n"
    "    jq --argjson start \"$(((page - 1) * 100))\" '{total_count: (.jobs | length), jobs: .jobs[$start:($start + 100)]}' \"$file\"\n"
    "fi\n";

static const char fake_artifacts[] =
    "#!/usr/bin/env bash\n"
    "set -euo pipefail\n"
    "if [ \"$#\" -eq 2 ] && [ \"$1\" = find ]; then\n"
    "    count=$(($(cat \"$FIXTURE/find-calls\") + 1))\n"
    "    printf '%s\\n' \"$count\" > \"$FIXTURE/find-calls\"\n"
    "    [ \"${FIXTURE_FIND_FAIL:-0}\" -eq 0 ] || { echo 'fixture Results lookup unavailable' >&2; exit 1; }\n"
    "    [ \"$count\" -gt \"${FIXTURE_FIND_MISSES:-0}\" ] || exit 0\n"
    "    { jq -r '.artifacts[].name' \"$FIXTURE/artifacts.json\"\n"
    "      if [ -n \"${FIXTURE_PRODUCT_AFTER_JOBS:-}\" ] && grep -q '/jobs?' \"$FIXTURE/rest-calls\"; then\n"
    "          printf '%s\\n' \"$FIXTURE_PRODUCT_AFTER_JOBS\"\n"
    "      fi; } | grep -Fx -- \"$2\" || true\n"
    "    exit 0\n"
    "fi\n"
    "[ \"$#\" -eq 1 ] && [ \"$1\" = list ] || exit 1\n"
    "count=$(($(cat \"$FIXTURE/artifact-calls\") + 1))\n"
    "printf '%s\\n' \"$count\" > \"$FIXTURE/artifact-calls\"\n"
    "if [ \"${FIXTURE_ARTIFACT_FAIL:-0}\" -eq 1 ] || [ \"$count\" -le \"${FIXTURE_ARTIFACT_FAILURES:-0}\" ]; then\n"
    "    echo 'fixture Results service unavailable' >&2\n"
    "    exit 1\n"
    "fi\n"
    "[ \"$count\" -ne \"${FIXTURE_ARTIFACT_EMPTY_CALL:-0}\" ] || exit 0\n"
    "if [ \"$count\" -le \"${FIXTURE_LATE_LISTINGS:-0}\" ]; then\n"
    "    jq -r '.artifacts[].name' \"$FIXTURE/artifacts.json\" | { grep -Fvx -f <(tr ' ' '\\n' <<< \"${FIXTURE_LATE:-}\") || true; }\n"
    "else\n"
    "    jq -r '.artifacts[].name' \"$FIXTURE/artifacts.json\"\n"
    "fi\n"
    "if [ -n \"${FIXTURE_PRODUCT_AFTER_JOBS:-}\" ] && grep -q '/jobs?' \"$FIXTURE/rest-calls\"; then\n"
    "    printf '%s\\n' \"$FIXTURE_PRODUCT_AFTER_JOBS\"\n"
    "fi\n";

static const char fake_cc[] =
    "#!/usr/bin/env bash\n"
    "set -euo pipefail\n"
    "output=''\n"
    "while [ $# -gt 0 ]; do\n"
    "    if [ \"$1\" = -o ]; then output=$2; shift; fi\n"
    "    shift\n"
    "done\n"
    "printf '#!/usr/bin/env bash\\nif [ \"${1:-}\" = --speed ]; then\\n%s\\nelse\\n%s\\nfi\\n' \"${FIXTURE_SPEED:-exit 2}\" \"$FIXTURE_PROBE\" > \"$output\"\n"
    "chmod +x \"$output\"\n";

static const char fake_sleep[] =
    "#!/bin/sh\n"
    "printf '%s\\n' \"$1\" >> \"$SLEEPS\"\n";

static void set_value(const char* name, const char* value)
{
    if (setenv(name, value, 1) != 0)
    {
        fail("cannot set %s", name);
    }
}

static void unset_value(const char* name)
{
    (void)unsetenv(name);
}

static void setup(void)
{
    char cwd[PATH_MAX];
    if (getcwd(cwd, sizeof(cwd)) == NULL)
    {
        fail("cannot get current directory");
    }
    snprintf(root, sizeof(root), "%s", cwd);
    snprintf(work, sizeof(work), "/tmp/vector-draw.XXXXXX");
    if (mkdtemp(work) == NULL)
    {
        fail("cannot create temporary directory");
    }
    char runner[PATH_MAX];
    snprintf(runner, sizeof(runner), "%s/runner", work);
    snprintf(fixture_path, sizeof(fixture_path), "%s/api", work);
    snprintf(output_path, sizeof(output_path), "%s/output", work);
    snprintf(env_path, sizeof(env_path), "%s/env", work);
    snprintf(log_path, sizeof(log_path), "%s/log", work);
    snprintf(draw_bin, sizeof(draw_bin), "%s/vector-draw", work);
    char bin[PATH_MAX];
    snprintf(bin, sizeof(bin), "%s/bin", work);
    if (mkdir(work, 0755) != 0 && errno != EEXIST)
    {
        fail("cannot create %s", work);
    }
    if (run("mkdir -p '%s' '%s' '%s'", runner, fixture_path, bin) != 0)
    {
        fail("cannot create fixture directories");
    }
    char probe_fixture[PATH_MAX];
    char probe_source[PATH_MAX];
    char tool_source[PATH_MAX];
    snprintf(probe_fixture, sizeof(probe_fixture), "%s/vector-probe-fixture", work);
    snprintf(probe_source, sizeof(probe_source), "%s/src/tests/tools/ci/vector-probe.c", root);
    snprintf(tool_source, sizeof(tool_source), "%s/src/buster/tools/ci/vector-draw.c", root);
    if (run("clang -std=c17 -O2 -Wall -Wextra -Werror -march=x86-64 '%s' -o '%s'", probe_source, probe_fixture) != 0 ||
        run("'%s'", probe_fixture) != 0)
    {
        fail("the deterministic speed-probe checks");
    }
    pass();
    if (run("clang -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing '%s' -o '%s'", tool_source, draw_bin) != 0)
    {
        fail("cannot build src/buster/tools/ci/vector-draw.c");
    }
    const char* every = "m1 m2 m3 m4 a1 a2 a3 a4 t1 t2 t3 t4 n1 n2 n3 n4";
    set_value("LC_ALL", "C");
    set_value("GITHUB_REPOSITORY", "buster14a/buster");
    set_value("GITHUB_RUN_ID", "7");
    set_value("BUSTER_VECTOR_CONFIGURATIONS", "none");
    set_value("BUSTER_SANITIZER_OPTIMIZATION", "3");
    set_value("BUSTER_VECTOR_ITEMS", every);
    set_value("VECTOR_DRAW_POLL", "0");
    set_value("VECTOR_DRAW_COLLECT_LIMIT", "2");
    set_value("VECTOR_DRAW_TAKE_LIMIT", "2");
    set_value("VECTOR_DRAW_PRODUCT_LIMIT", "2");
    set_value("VECTOR_DRAW_PRODUCT_POLL", "0");
    set_value("VECTOR_DRAW_SERVED_POLL", "0");
    set_value("VECTOR_DRAW_SERVED_LIMIT", "2");
    set_value("GH_TOKEN", "fixture");
    set_value("RUNNER_TEMP", runner);
    set_value("FIXTURE", fixture_path);
    set_value("GITHUB_OUTPUT", output_path);
    set_value("GITHUB_ENV", env_path);
    set_value("GITHUB_RUN_ATTEMPT", "1");
    unset_value("GITHUB_STEP_SUMMARY");
    unset_value("BUSTER_DRAW_ROW");
    unset_value("BUSTER_HOST_ARCH");
    char helper[PATH_MAX];
    char gh_path[PATH_MAX];
    snprintf(helper, sizeof(helper), "%s/artifacts", bin);
    snprintf(gh_path, sizeof(gh_path), "%s/gh", bin);
    if (!write_executable(gh_path, fake_gh) || !write_executable(helper, fake_artifacts))
    {
        fail("cannot write fake services");
    }
    set_value("VECTOR_ARTIFACT_NODE", "bash");
    set_value("VECTOR_ARTIFACT_HELPER", helper);
    const char* old_path = getenv("PATH");
    char path[PATH_MAX * 2];
    snprintf(path, sizeof(path), "%s:%s", bin, old_path != NULL ? old_path : "/usr/bin:/bin");
    set_value("PATH", path);
    reset_calls();
    reset_output();
    reset_environment_file();
}

static const char sha_one[] = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
static const char sha_other[] = "fedcba9876543210fedcba9876543210fedcba9876543210fedcba9876543210";

static void test_collector(void)
{
    const char* early_names[] = {
        "vector-O3-1-probe-1-5-yes", "vector-O3-1-probe-1-2-no", "vector-O3-1-probe-1-9-yes",
        "vector-O3-1-probe-1-3-yes", "vector-O3-1-probe-1-12-yes", "other-artifact"
    };
    set_artifacts(6, early_names);
    set_jobs(1, 0, NULL);
    reset_calls();
    draw_command(NULL, "assign 1 12 4");
    expect_output("name", "vector-O3-1-assign-1-n1x3-n2x5-n3x9-n4x12", "an early assignment by rank");
    if (strcmp(output_value("count"), "0") != 0 || strcmp(output_value("candidates"), "[]") != 0)
    {
        fail("a complete draw asks for another");
    }
    if (rest_calls() != 1 || job_calls() != 0 || charged("assign") != 1)
    {
        fail("an artifact-decided collector spends only its opening quota sample");
    }
    pass();
    const char* class_names[] = {
        "vector-O3-1-probe-1-5-yes3", "vector-O3-1-probe-1-2-no", "vector-O3-1-probe-1-9-yes1",
        "vector-O3-1-probe-1-3-yes2", "vector-O3-1-probe-1-12-yes", "vector-O3-1-probe-1-7-yes1"
    };
    set_artifacts(6, class_names);
    reset_output();
    draw_command(NULL, "assign 1 12 4");
    expect_output("name", "vector-O3-1-assign-1-n1x7-n2x9-n3x3-n4x5", "an assignment by speed class");
    pass();
    const char* degraded_names[] = {
        "vector-O3-1-probe-1-1-yes1-t400000000", "vector-O3-1-probe-1-3-yes3-t150000000",
        "vector-O3-1-probe-1-4-yes2-t100000000", "vector-O3-1-probe-1-8-yes1-t180000000",
        "vector-O3-1-probe-1-5-yes1", "vector-O3-1-probe-1-12-yes"
    };
    set_artifacts(6, degraded_names);
    reset_calls();
    draw_command(NULL, "assign 1 12 4");
    expect_output("name", "vector-O3-1-assign-1-n1x8-n2x4-n3x3-n4x1", "a degraded runner's rank");
    char assignment_path[PATH_MAX];
    snprintf(assignment_path, sizeof(assignment_path), "%s/vector-assignment", getenv("RUNNER_TEMP"));
    if (!file_has_line(assignment_path, "probe_fastest_ns\t100000000") ||
        !file_has_line(assignment_path, "probe_rank\tcandidate 1 class 1 median_ns 400000000 degraded"))
    {
        fail("timing facts are missing from the assignment");
    }
    if (rest_calls() != 1 || job_calls() != 0)
    {
        fail("timing added REST polls");
    }
    pass();
    const char* boundary_names[] = {
        "vector-O3-1-probe-1-1-yes1-t200000001", "vector-O3-1-probe-1-2-yes2-t200000000",
        "vector-O3-1-probe-1-3-yes3-t100000000", "vector-O3-1-probe-1-4-yes2-t200000001",
        "vector-O3-2-probe-1-5-yes1-t1", "vector-O3-1-probe-2-6-yes1-t1", "native-O3-1-probe-1-7-yes1-t1"
    };
    set_artifacts(7, boundary_names);
    draw_command(NULL, "assign 1 12 4");
    expect_output("name", "vector-O3-1-assign-1-n1x2-n2x3-n3x1-n4x4", "the exact degradation boundary");
    pass();
    const char* malformed_times[] = {
        "", "0", "-1", "+1", "001", "1.5", "nan", " 100", "100 ", "100\t1", "2000000001", "999999999999999999999999"
    };
    for (size_t i = 0; i < sizeof(malformed_times) / sizeof(malformed_times[0]); i += 1)
    {
        char first[256];
        snprintf(first, sizeof(first), "vector-O3-1-probe-1-1-yes1-t%s", malformed_times[i]);
        const char* names[] = {
            first, "vector-O3-1-probe-1-2-yes2-t100000000", "vector-O3-1-probe-1-3-yes1",
            "vector-O3-1-probe-1-4-yes1-t400000000"
        };
        set_artifacts(4, names);
        draw_command(NULL, "assign 1 12 4");
        expect_output("name", "vector-O3-1-assign-1-n1x2-n2x4-n3x1-n4x3", "a malformed median");
        expect_output("count", "0", "an unknown time lost an otherwise qualified candidate");
    }
    pass();
    const char* duplicates[] = {
        "vector-O3-1-probe-1-1-yes1-t1", "vector-O3-1-probe-1-1-yes1-t100000000",
        "vector-O3-1-probe-1-2-yes2-t120000000", "vector-O3-1-probe-1-2-yes2-t120000000",
        "vector-O3-1-probe-1-3-yes3-t140000000", "vector-O3-1-probe-1-4-yes3-t150000000",
        "vector-O3-1-probe-1-5-yes1-t1", "vector-O3-1-probe-1-5-no"
    };
    set_artifacts(8, duplicates);
    draw_command(NULL, "assign 1 12 4");
    expect_output("name", "vector-O3-1-assign-1-n1x2-n2x3-n3x4-n4x1", "duplicate probe records");
    if (!file_has_line(assignment_path, "probe_fastest_ns\t120000000"))
    {
        fail("a contradictory probe supplied the fastest time");
    }
    const char* reversed[] = {
        duplicates[7], duplicates[6], duplicates[5], duplicates[4],
        duplicates[3], duplicates[2], duplicates[1], duplicates[0]
    };
    set_artifacts(8, reversed);
    draw_command(NULL, "assign 1 12 4");
    expect_output("name", "vector-O3-1-assign-1-n1x2-n2x3-n3x4-n4x1", "probe listing order changes the rank");
    pass();
    if (draw_command(NULL, "assign 1 6 4") == 0)
    {
        fail("a first draw of 6 candidates for 4 items");
    }
    expect_log_contains("at least 3 per item", "a first draw of the wrong size refused without its reason");
    pass();
    const char* next_names[] = {
        "vector-O3-1-assign-1", "vector-O3-1-probe-2-5-yes", "vector-O3-1-probe-2-2-no",
        "vector-O3-1-probe-2-11-yes", "vector-O3-1-probe-2-1-no"
    };
    char* spec1 = draw_spec("2", "3", "completed", "1", "");
    char* spec2 = draw_spec("2", "4", "completed", "1", "");
    char* spec3 = draw_spec("2", "6", "in_progress", "1", "");
    const char* next_specs[] = { spec1, spec2, spec3 };
    set_artifacts(5, next_names);
    set_jobs(1, 3, next_specs);
    draw_command(NULL, "assign 2 6 4");
    expect_output("name", "vector-O3-1-assign-2-n1x5-n2x11", "an assignment once every candidate decided or ended");
    expect_output("count", "8", "the next draw's size");
    expect_output("candidates", "[1, 2, 3, 4, 5, 6, 7, 8]", "the next draw's candidates");
    free(spec1);
    free(spec2);
    free(spec3);
    pass();
    set_jobs(1, 0, NULL);
    if (draw_command(NULL, "assign 2 12 4") != 0)
    {
        fail("a collector past its limit failed");
    }
    expect_log_contains("::warning title=Vector draw::", "a collector past its limit warns");
    expect_output("name", "vector-O3-1-assign-2-n1x5-n2x11", "a collector past its limit assigns what qualified");
    pass();
    const char* second_names[] = {
        "vector-O3-1-assign-1-n1x5-n3x11", "vector-O3-1-probe-2-2-yes",
        "vector-O3-1-probe-2-7-yes", "vector-O3-1-probe-2-1-no"
    };
    set_artifacts(4, second_names);
    draw_command(NULL, "assign 2 8 5");
    expect_output("name", "vector-O3-1-assign-2-n2x2-n4x7", "a second draw's assignment");
    expect_output("count", "0", "a second draw that covers its items asks for another");
    pass();
    const char* none_names[] = { "vector-O3-1-probe-1-1-no", "vector-O3-1-probe-1-2-no" };
    set_artifacts(2, none_names);
    draw_command(NULL, "assign 1 12 4");
    expect_output("name", "vector-O3-1-assign-1", "a draw where nobody qualified");
    pass();
    set_value("BUSTER_VECTOR_CONFIGURATIONS", "none address thread memory");
    const char* pool_qualifying[] = {
        "vector-O3-1-probe-1-2-yes", "vector-O3-1-probe-1-4-yes", "vector-O3-1-probe-1-7-yes",
        "vector-O3-1-probe-1-9-yes", "vector-O3-1-probe-1-10-yes", "vector-O3-1-probe-1-13-yes",
        "vector-O3-1-probe-1-15-yes", "vector-O3-1-probe-1-20-yes", "vector-O3-1-probe-1-21-yes",
        "vector-O3-1-probe-1-22-yes", "vector-O3-1-probe-1-30-yes", "vector-O3-1-probe-1-31-yes",
        "vector-O3-1-probe-1-40-yes"
    };
    set_artifacts(13, pool_qualifying);
    set_jobs(1, 0, NULL);
    draw_command(NULL, "assign 1 48 4");
    expect_output("name", "vector-O3-1-assign-1-m1x2-m2x4-m3x7-m4x9-a1x10-a2x13-a3x15-a4x20-t1x21-t2x22-t3x30-t4x31-n1x40", "a pool's first draw by cost");
    expect_output("count", "12", "a pool's next draw");
    pass();
    const char* pool_second[] = {
        "vector-O3-1-assign-1-m1x2-m2x4-m3x7-m4x9-a1x10-a2x13-a3x15-a4x20-t1x21-t2x22-t3x30-t4x31-n1x40",
        "vector-O3-1-probe-2-3-yes", "vector-O3-1-probe-2-5-yes"
    };
    char* ended[10];
    const char* candidates_ended[] = { "1", "2", "4", "6", "7", "8", "9", "10", "11", "12" };
    for (int i = 0; i < 10; i += 1)
    {
        ended[i] = draw_spec("2", candidates_ended[i], "completed", "1", "");
    }
    set_artifacts(3, pool_second);
    set_jobs(1, 10, (const char* const*)ended);
    draw_command(NULL, "assign 2 12 5");
    expect_output("name", "vector-O3-1-assign-2-n2x3-n3x5", "a pool's second draw");
    expect_output("count", "5", "a pool's second draw's count");
    for (int i = 0; i < 10; i += 1)
    {
        free(ended[i]);
    }
    pass();
    set_value("BUSTER_VECTOR_CONFIGURATIONS", "none nothing");
    if (draw_command(NULL, "assign 1 12 4") == 0)
    {
        fail("two configurations of one initial");
    }
    set_value("BUSTER_VECTOR_CONFIGURATIONS", "none");
    set_value("BUSTER_VECTOR_ITEMS", "n1 n2 n4");
    if (draw_command(NULL, "assign 1 9 4") == 0)
    {
        fail("a configuration without its shard 3");
    }
    set_value("BUSTER_VECTOR_ITEMS", "n1 n2 n2");
    if (draw_command(NULL, "assign 1 9 4") == 0)
    {
        fail("a shard twice");
    }
    set_value("BUSTER_VECTOR_ITEMS", "m1 m2");
    if (draw_command(NULL, "assign 1 6 4") == 0)
    {
        fail("a row without its items");
    }
    set_value("BUSTER_VECTOR_ITEMS", "m1 m2 m3 m4 a1 a2 a3 a4 t1 t2 t3 t4 n1 n2 n3 n4");
    pass();
}

static void write_record_file(const char* path, const char* level, const char* candidate, const char* cpu, const char* probe)
{
    char text[2048];
    snprintf(text, sizeof(text), "level\t%s\ncandidate\t%s\nrunner\tR%s-%s\ncpu\t%s\ncpus\t4\nprobe\t%s\nmissing\tnone\n",
        level, candidate, level, candidate, cpu, probe);
    if (!write_text(path, text))
    {
        fail("cannot write record %s", path);
    }
}

static int fixture_take_env(const char* environment, const char* level, const char* candidate, const char* verdict)
{
    reset_calls();
    reset_environment_file();
    char record_path[PATH_MAX];
    snprintf(record_path, sizeof(record_path), "%s/record", work);
    write_record_file(record_path, level, candidate, "AMD EPYC 9V45", verdict);
    char arguments[2048];
    snprintf(arguments, sizeof(arguments), "take %s %s '%s' '%s'", level, candidate, verdict, record_path);
    return draw_command(environment, arguments);
}

static int fixture_take(const char* level, const char* candidate, const char* verdict)
{
    return fixture_take_env(NULL, level, candidate, verdict);
}

static char* clock_environment(const char* fixtures)
{
    char sleeps[PATH_MAX];
    char* result = NULL;
    snprintf(sleeps, sizeof(sleeps), "%s/clock/sleeps", work);
    const char* path = getenv("PATH");
    if (asprintf(&result, "SLEEPS='%s' PATH='%s/clock:%s' %s", sleeps, work, path != NULL ? path : "", fixtures) < 0)
    {
        fail("out of memory");
    }
    return result;
}

static bool sleeps_equal(const char* expected)
{
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/clock/sleeps", work);
    char* data = slurp(path);
    bool same = data != NULL;
    if (same)
    {
        for (size_t i = 0; data[i] != 0; i += 1)
        {
            if (data[i] == '\n')
            {
                data[i] = ' ';
            }
        }
        same = strcmp(data, expected) == 0;
    }
    free(data);
    return same;
}

static bool environment_file_empty(void)
{
    char* data = slurp(env_path);
    bool empty = data != NULL && data[0] == 0;
    free(data);
    return empty;
}

static char* path_environment(const char* sleeps_path, const char* fixtures)
{
    char* result = NULL;
    const char* path = getenv("PATH");
    if (asprintf(&result, "SLEEPS='%s' PATH='%s/clock:%s' %s", sleeps_path, work, path != NULL ? path : "", fixtures) < 0)
    {
        fail("out of memory");
    }
    return result;
}

static bool file_has_line_starting(const char* path, const char* prefix)
{
    char* data = slurp(path);
    bool found = false;
    if (data != NULL)
    {
        size_t length = strlen(prefix);
        char* at = data;
        while (*at != 0 && !found)
        {
            found = strncmp(at, prefix, length) == 0;
            char* newline = strchr(at, '\n');
            if (newline == NULL)
            {
                break;
            }
            at = newline + 1;
        }
    }
    free(data);
    return found;
}

static void test_candidates(void)
{
    set_value("BUSTER_VECTOR_CONFIGURATIONS", "none");
    const char* assign_names[] = { "vector-O3-1-assign-1-n1x3-n2x5-n3x9-n4x12" };
    set_artifacts(1, assign_names);
    set_jobs(1, 0, NULL);
    char clock[PATH_MAX];
    char sleeps[PATH_MAX];
    snprintf(clock, sizeof(clock), "%s/clock", work);
    snprintf(sleeps, sizeof(sleeps), "%s/clock/sleeps", work);
    if (mkdir(clock, 0755) != 0 && errno != EEXIST)
    {
        fail("cannot create clock directory");
    }
    char sleep_path[PATH_MAX];
    snprintf(sleep_path, sizeof(sleep_path), "%s/sleep", clock);
    if (!write_executable(sleep_path, fake_sleep))
    {
        fail("cannot write fake sleep");
    }
    for (int failures = 0; failures <= 1; failures += 1)
    {
        (void)truncate_file(sleeps);
        char fixtures[1024];
        snprintf(fixtures, sizeof(fixtures),
                 "FIXTURE_ARTIFACT_FAILURES=%d FIXTURE_LATE_LISTINGS=5 FIXTURE_LATE='vector-O3-1-assign-1-n1x3-n2x5-n3x9-n4x12' VECTOR_DRAW_POLL=15 VECTOR_DRAW_TAKE_LIMIT=60",
                 failures);
        char* environment = clock_environment(fixtures);
        if (fixture_take_env(environment, "1", "9", "qualified") != 0)
        {
            fail("early assignment polling failed");
        }
        free(environment);
        const char* expected = failures == 0 ? "3 3 5 5 10 " : "30 15 15 15 15 ";
        if (!sleeps_equal(expected) || rest_calls() != 0)
        {
            fail("early assignment polling or service-error backoff");
        }
        expect_setting("BUSTER_VECTOR_ITEM", "n3", "early assignment item");
    }
    pass();
    const char* probe_names[] = {
        "vector-O3-1-probe-1-3-yes", "vector-O3-1-probe-1-5-yes", "vector-O3-1-probe-1-9-yes",
        "vector-O3-1-probe-1-12-yes"
    };
    set_artifacts(4, probe_names);
    for (int failures = 0; failures <= 1; failures += 1)
    {
        (void)truncate_file(sleeps);
        reset_calls();
        reset_output();
        char fixtures[1024];
        snprintf(fixtures, sizeof(fixtures),
                 "FIXTURE_ARTIFACT_FAILURES=%d FIXTURE_LATE_LISTINGS=6 FIXTURE_LATE='vector-O3-1-probe-1-12-yes' VECTOR_DRAW_POLL=15 VECTOR_DRAW_COLLECT_LIMIT=120",
                 failures);
        char* environment = clock_environment(fixtures);
        int status = draw_command(environment, "assign 1 12 4");
        free(environment);
        if (status != 0)
        {
            fail("assign progressive backoff");
        }
        const char* expected = failures == 0 ? "3 3 5 5 10 15 " : "30 15 15 15 15 15 ";
        if (!sleeps_equal(expected))
        {
            fail("assign progressive polling");
        }
        expect_output("name", "vector-O3-1-assign-1-n1x3-n2x5-n3x9-n4x12", "progressive assign name");
    }
    pass();
    set_artifacts(1, assign_names);
    char record_path[PATH_MAX];
    snprintf(record_path, sizeof(record_path), "%s/record", work);
    if (fixture_take("1", "9", "qualified") != 0)
    {
        fail("a candidate that takes its item");
    }
    if (rest_calls() != 0 || charged("take") != 0)
    {
        fail("a first-attempt candidate uses REST");
    }
    expect_setting("BUSTER_VECTOR_ITEM", "n3", "the item a candidate takes");
    expect_setting("BUSTER_SHARD", "3", "the item's shard");
    expect_setting("BUSTER_SANITIZER", "none", "the item's configuration");
    expect_setting("BUSTER_VECTOR_SHARDS", "4", "the item's shard count");
    expect_setting("BUSTER_VECTOR_BUILDER", "0", "the item's builder flag");
    if (!file_has_line(record_path, "decision\ttook n3") || !file_contains(log_path, "Vector item n3: none, shard 3 of 4"))
    {
        fail("the take's record and costs line");
    }
    if (fixture_take("1", "3", "qualified") != 0 || strcmp(setting_value("BUSTER_VECTOR_BUILDER"), "1") != 0)
    {
        fail("item 1's holder builds its configuration's product");
    }
    free(setting_value("BUSTER_VECTOR_BUILDER"));
    if (fixture_take("1", "10", "qualified") != 0)
    {
        fail("a candidate ranked out");
    }
    if (!environment_file_empty() || !file_contains(record_path, "decision\tredraw: candidates of a higher rank took the items"))
    {
        fail("a candidate ranked out takes nothing");
    }
    if (fixture_take("1", "2", "unqualified (status 1)") != 0)
    {
        fail("a candidate that does not qualify");
    }
    if (!environment_file_empty() || !file_contains(record_path, "decision\tredraw: the CPU does not qualify"))
    {
        fail("a CPU that does not qualify takes nothing");
    }
    const char* single_probe[] = { "vector-O3-1-probe-1-3-yes" };
    set_artifacts(1, single_probe);
    if (fixture_take("1", "3", "qualified") != 0)
    {
        fail("a candidate whose collector never assigns");
    }
    if (!environment_file_empty() || !file_contains(log_path, "::warning"))
    {
        fail("a candidate without an assignment ends as a redraw");
    }
    pass();
    set_value("BUSTER_VECTOR_CONFIGURATIONS", "none address thread memory");
    const char* pool_assign[] = { "vector-O3-1-assign-1-m1x2-t3x4-a2x6" };
    set_artifacts(1, pool_assign);
    if (fixture_take("1", "4", "qualified") != 0)
    {
        fail("a pool's candidate");
    }
    expect_setting("BUSTER_SANITIZER", "thread", "a pool's candidate's configuration");
    expect_setting("BUSTER_SHARD", "3", "a pool's candidate's shard");
    expect_setting("BUSTER_VECTOR_ITEM", "t3", "a pool's candidate's item");
    if (!file_contains(log_path, "Vector item t3: thread, shard 3 of 4"))
    {
        fail("a pool's costs line");
    }
    set_value("BUSTER_VECTOR_CONFIGURATIONS", "none");
    pass();
    set_value("GITHUB_RUN_ATTEMPT", "2");
    const char* rerun_names[] = {
        "vector-O3-1-assign-1-n1x3-n2x5", "vector-O3-1-assign-2-n3x1-n4x6", "vector-O3-1-evidence-n1"
    };
    char* c1 = collector_spec("1", "completed", "1");
    char* c2 = collector_spec("2", "completed", "1");
    char* d26 = draw_spec("2", "6", "in_progress", "2", "");
    const char* rerun_specs[] = { c1, c2, d26 };
    set_artifacts(3, rerun_names);
    set_jobs(2, 3, rerun_specs);
    if (fixture_take("2", "6", "qualified") != 0)
    {
        fail("a rerun holder that qualifies");
    }
    expect_setting("BUSTER_SHARD", "4", "a rerun holder's shard");
    if (!file_has_line(record_path, "decision\ttook n4 again (assigned in attempt 1)"))
    {
        fail("a rerun holder retakes its item");
    }
    if (fixture_take("2", "6", "unqualified (status 1)") == 0)
    {
        fail("a rerun holder on a CPU that does not qualify passes");
    }
    if (!environment_file_empty() || !file_contains(log_path, "No test failed: rerun the failed jobs to draw again"))
    {
        fail("a rerun holder that does not qualify asks to draw again");
    }
    if (fixture_take("2", "7", "qualified") != 0)
    {
        fail("a rerun candidate that held nothing");
    }
    if (!environment_file_empty() || !file_contains(record_path, "decision\tredraw: it held no item"))
    {
        fail("a rerun candidate that held nothing takes nothing");
    }
    free(c1);
    free(c2);
    free(d26);
    char* c2_queued = collector_spec("2", "queued", "2");
    char* d26b = draw_spec("2", "6", "in_progress", "2", "");
    const char* full_specs[] = { c2_queued, d26b };
    set_jobs(2, 2, full_specs);
    const char* full_names[] = { "vector-O3-1-assign-2-n3x1-n4x6", "vector-O3-2-assign-2-n3x2" };
    set_artifacts(2, full_names);
    if (fixture_take("2", "2", "qualified") != 0)
    {
        fail("a candidate of a full rerun");
    }
    expect_setting("BUSTER_SHARD", "3", "a full rerun's candidate takes its new item");
    free(c2_queued);
    free(d26b);
    pass();
}


static int fixture_product_env(const char* environment, const char* configuration)
{
    reset_calls();
    reset_output();
    char arguments[256];
    snprintf(arguments, sizeof(arguments), "product %s", configuration);
    return draw_command(environment, arguments);
}

static int fixture_product(const char* configuration)
{
    return fixture_product_env(NULL, configuration);
}

static char* sha_product_name(const char* attempt, const char* configuration, const char* digest)
{
    char* result = NULL;
    if (asprintf(&result, "vector-product-O3-%s-%s-%s", attempt, configuration, digest) < 0)
    {
        fail("out of memory");
    }
    return result;
}

static char* product_pause_environment(const char* fixtures)
{
    char pauses[PATH_MAX];
    char* result = NULL;
    snprintf(pauses, sizeof(pauses), "%s/product-pauses", fixture_path);
    const char* path = getenv("PATH");
    if (asprintf(&result, "SLEEPS='%s' PATH='%s/clock:%s' %s", pauses, work, path != NULL ? path : "", fixtures) < 0)
    {
        fail("out of memory");
    }
    return result;
}

static bool product_pauses_match(const char* pauses_path, const char* expected)
{
    char expected_path[PATH_MAX];
    snprintf(expected_path, sizeof(expected_path), "%s/pauses-expected", work);
    write_text(expected_path, expected);
    char* actual = slurp(pauses_path);
    char* wanted = slurp(expected_path);
    bool same = actual != NULL && wanted != NULL && strcmp(actual, wanted) == 0;
    free(actual);
    free(wanted);
    return same;
}

static void test_products(void)
{
    set_value("BUSTER_VECTOR_CONFIGURATIONS", "none address thread memory");
    set_value("GITHUB_RUN_ATTEMPT", "1");
    char* product_thread = sha_product_name("1", "thread", sha_one);
    char* product_memory = sha_product_name("1", "memory", sha_other);
    const char* initial_assigns[] = {
        "vector-O3-1-assign-1-m1x2-t2x3", "vector-O3-1-assign-2-t1x4"
    };
    const char* initial_names[] = {
        "vector-O3-1-assign-1-m1x2-t2x3", "vector-O3-1-assign-2-t1x4", product_thread, product_memory
    };
    char* d24 = draw_spec("2", "4", "in_progress", "1", "");
    char* d12 = draw_spec("1", "2", "in_progress", "1", "");
    const char* initial_jobs[] = { d24, d12 };
    set_artifacts(4, initial_names);
    set_jobs(1, 2, initial_jobs);
    if (fixture_product("thread") != 0)
    {
        fail("a published product");
    }
    if (rest_calls() != 0 || charged("product") != 0)
    {
        fail("a published first-attempt product reads jobs");
    }
    expect_output("name", product_thread, "a published product's name");
    expect_output("digest", sha_one, "a published product's digest");
    if (find_calls() != 1)
    {
        fail("a served product took %lld lookups", find_calls());
    }
    pass();
    if (fixture_product_env("FIXTURE_FIND_MISSES=2", "thread") != 0)
    {
        fail("a listed product the lookup serves late");
    }
    if (find_calls() != 3)
    {
        fail("a late-served product's lookup count");
    }
    expect_output("name", product_thread, "a late-served product's name");
    expect_log_contains("lookup served thread's product after", "a late-served product without its wait");
    set_artifacts(4, initial_names);
    char pauses_path[PATH_MAX];
    snprintf(pauses_path, sizeof(pauses_path), "%s/product-pauses", fixture_path);
    char* environment = product_pause_environment("FIXTURE_ARTIFACT_FAILURES=2 FIXTURE_LATE_LISTINGS=4 VECTOR_DRAW_POLL=15 VECTOR_DRAW_PRODUCT_POLL=10");
    (void)truncate_file(pauses_path);
    char* late_env = NULL;
    if (asprintf(&late_env, "%s FIXTURE_LATE='%s'", environment, product_thread) < 0)
    {
        fail("out of memory");
    }
    if (fixture_product_env(late_env, "thread") != 0)
    {
        fail("product lookup backoff");
    }
    if (!product_pauses_match(pauses_path, "30\n60\n10\n"))
    {
        fail("product lookup backoff intervals");
    }
    expect_output("digest", sha_one, "backoff product digest");
    free(late_env);
    (void)truncate_file(pauses_path);
    unset_value("VECTOR_DRAW_PRODUCT_POLL");
    char* environment4 = product_pause_environment("FIXTURE_ARTIFACT_FAILURES=2 FIXTURE_LATE_LISTINGS=4 VECTOR_DRAW_POLL=15");
    if (asprintf(&late_env, "%s FIXTURE_LATE='%s'", environment4, product_thread) < 0)
    {
        fail("out of memory");
    }
    if (fixture_product_env(late_env, "thread") != 0)
    {
        fail("product lookup recovery");
    }
    if (!product_pauses_match(pauses_path, "30\n60\n4\n"))
    {
        fail("product lookup recovery intervals");
    }
    expect_output("digest", sha_one, "recovery product digest");
    set_value("VECTOR_DRAW_PRODUCT_POLL", "0");
    free(late_env);
    free(environment);
    free(environment4);
    pass();
    const char* variants[] = { "misses", "fail" };
    for (size_t i = 0; i < 2; i += 1)
    {
        int status = strcmp(variants[i], "misses") == 0
            ? fixture_product_env("FIXTURE_FIND_MISSES=1000000", "thread")
            : fixture_product_env("FIXTURE_FIND_FAIL=1", "thread");
        if (status == 0)
        {
            fail("a product the lookup never serves");
        }
        expect_log_contains("the download's lookup of it found none", "a never-served product without its reason");
        char* name = output_value("name");
        if (name[0] != 0)
        {
            fail("a never-served product was named");
        }
        free(name);
    }
    pass();
    set_artifacts(2, initial_assigns);
    if (fixture_product("thread") == 0)
    {
        fail("a product never published");
    }
    expect_log_contains("no product of thread", "an unpublished product failed without its reason");
    char* d24_complete = draw_spec("2", "4", "completed", "1", "failure");
    set_jobs(1, 1, (const char* const*)&d24_complete);
    if (fixture_product("thread") == 0)
    {
        fail("a product whose builder failed");
    }
    expect_log_contains("ended (failure) in attempt 1 without publishing", "a builder's failure without its reason");
    const char* first_assign[] = { "vector-O3-1-assign-1-m1x2-t2x3" };
    set_artifacts(1, first_assign);
    if (fixture_product("thread") == 0)
    {
        fail("a product without a builder");
    }
    expect_log_contains("no product of thread", "a builder not yet drawn fails only at the limit");
    const char* last_draw_names[] = {
        "vector-O3-1-assign-1-m1x2-t2x3", "vector-O3-1-assign-2", "vector-O3-1-assign-3", "vector-O3-1-assign-4"
    };
    set_artifacts(4, last_draw_names);
    if (fixture_product("thread") == 0)
    {
        fail("a product that no candidate can build");
    }
    expect_log_contains("No candidate holds item t1", "an unbuildable product without its reason");
    char* product_thread_other = sha_product_name("1", "thread", sha_other);
    const char* two_products[] = {
        "vector-O3-1-assign-1-m1x2-t2x3", "vector-O3-1-assign-2-t1x4", product_thread, product_thread_other
    };
    char* d24_success = draw_spec("2", "4", "completed", "1", "success");
    set_artifacts(4, two_products);
    set_jobs(1, 1, (const char* const*)&d24_success);
    if (fixture_product("thread") == 0)
    {
        fail("two products");
    }
    expect_log_contains("has 2 products of thread", "two products without their reason");
    pass();
    set_value("GITHUB_RUN_ATTEMPT", "2");
    const char* earlier_names[] = {
        "vector-O3-1-assign-1-m1x2-t2x3", "vector-O3-1-assign-2-t1x4", product_thread
    };
    char* d24_old = draw_spec("2", "4", "completed", "1", "success");
    char* d13_current = draw_spec("1", "3", "in_progress", "2", "");
    const char* earlier_jobs[] = { d24_old, d13_current };
    set_artifacts(3, earlier_names);
    set_jobs(2, 2, earlier_jobs);
    if (fixture_product("thread") != 0)
    {
        fail("an earlier attempt's product");
    }
    expect_output("digest", sha_one, "an earlier attempt's product's digest");
    char* d24_rerun = draw_spec("2", "4", "in_progress", "2", "");
    const char* rerun_jobs[] = { d24_rerun, d13_current };
    set_jobs(2, 2, rerun_jobs);
    if (fixture_product("thread") == 0)
    {
        fail("a rerun builder's earlier product");
    }
    char* product_thread_two = sha_product_name("2", "thread", sha_other);
    const char* rerun_names[] = {
        "vector-O3-1-assign-1-m1x2-t2x3", "vector-O3-1-assign-2-t1x4", product_thread, product_thread_two
    };
    set_artifacts(4, rerun_names);
    if (fixture_product("thread") != 0)
    {
        fail("a rerun builder's new product");
    }
    expect_output("digest", sha_other, "a rerun builder's new product digest");
    const char* full_names[] = {
        "vector-O3-1-assign-1-m1x2-t1x3", "vector-O3-2-assign-1-t1x5", product_thread, product_thread_two
    };
    char* d15_complete = draw_spec("1", "5", "completed", "2", "success");
    char* d13_complete = draw_spec("1", "3", "completed", "2", "success");
    const char* full_jobs[] = { d15_complete, d13_complete };
    set_artifacts(4, full_names);
    set_jobs(2, 2, full_jobs);
    if (fixture_product("thread") != 0)
    {
        fail("a full rerun's product");
    }
    expect_output("digest", sha_other, "a full rerun's product digest");
    if (fixture_product("none") == 0)
    {
        fail("a configuration without a product");
    }
    if (fixture_product("race") == 0)
    {
        fail("a configuration the row lacks");
    }
    pass();
    free(product_thread);
    free(product_thread_two);
    free(product_thread_other);
    free(product_memory);
    free(d24);
    free(d12);
    free(d24_complete);
    free(d24_success);
    free(d24_old);
    free(d13_current);
    free(d24_rerun);
    free(d15_complete);
    free(d13_complete);
}


static bool make_dirs(const char* path)
{
    char buffer[PATH_MAX];
    struct stat info;
    bool ok = strlen(path) < sizeof(buffer);
    if (ok)
    {
        memcpy(buffer, path, strlen(path) + 1);
        for (char* at = buffer + 1; *at != 0; at += 1)
        {
            if (*at == '/')
            {
                *at = 0;
                if (mkdir(buffer, 0755) != 0 && errno != EEXIST)
                {
                    ok = false;
                }
                *at = '/';
            }
        }
        ok = ok && (mkdir(buffer, 0755) == 0 || errno == EEXIST) && stat(buffer, &info) == 0 && S_ISDIR(info.st_mode);
    }
    return ok;
}

static void ledger_fixture(const char* records, const char* relative, const char* command, int requests)
{
    char directory[PATH_MAX];
    char file_path[PATH_MAX];
    snprintf(directory, sizeof(directory), "%s/%s", records, relative);
    if (!make_dirs(directory))
    {
        fail("cannot create ledger directory %s", directory);
    }
    snprintf(file_path, sizeof(file_path), "%s/%s.tsv", directory, command);
    FILE* file = fopen(file_path, "wb");
    if (file == NULL)
    {
        fail("cannot write ledger %s", file_path);
    }
    fputs("request\tstatus\tremaining\treset\tendpoint\n", file);
    for (int i = 1; i <= requests; i += 1)
    {
        fprintf(file, "%d\t200\t%d\t4102444800\trepos/buster14a/buster/actions/runs/7/attempts/1\n", i, 900 - i);
    }
    if (fclose(file) != 0)
    {
        fail("cannot close ledger %s", file_path);
    }
}

static const char* test_item_shard(const char* item)
{
    const char* at = item;
    while (*at >= 'a' && *at <= 'z')
    {
        at += 1;
    }
    return at;
}

static const char* current_row_prefix(void)
{
    static char buffer[128];
    const char* draw_row = getenv("BUSTER_DRAW_ROW");
    if (draw_row != NULL && draw_row[0] != 0)
    {
        snprintf(buffer, sizeof(buffer), "%s", draw_row);
    }
    else
    {
        const char* arch = getenv("BUSTER_HOST_ARCH");
        if (arch == NULL || arch[0] == 0)
        {
            arch = "vector";
        }
        const char* optimization = getenv("BUSTER_SANITIZER_OPTIMIZATION");
        snprintf(buffer, sizeof(buffer), "%s-O%s", arch, optimization != NULL ? optimization : "3");
    }
    return buffer;
}

static void evidence_fixture(const char* records, const char* at, const char* item, const char* level, const char* candidate,
                             const char* decision, const char* product)
{
    char chosen_decision[512];
    char chosen_product[512];
    if (decision == NULL)
    {
        snprintf(chosen_decision, sizeof(chosen_decision), "took %s", item);
    }
    else
    {
        snprintf(chosen_decision, sizeof(chosen_decision), "%s", decision);
    }
    if (product == NULL)
    {
        snprintf(chosen_product, sizeof(chosen_product), "%s %s", strcmp(test_item_shard(item), "1") == 0 ? "built" : "installed", sha_one);
    }
    else
    {
        snprintf(chosen_product, sizeof(chosen_product), "%s", product);
    }
    char directory[PATH_MAX];
    char record_path[PATH_MAX];
    snprintf(directory, sizeof(directory), "%s/%s-%s-evidence-%s", records, current_row_prefix(), at, item);
    if (!make_dirs(directory))
    {
        fail("cannot create evidence directory");
    }
    snprintf(record_path, sizeof(record_path), "%s/record", directory);
    write_record_file(record_path, level, candidate, "Intel Xeon 8370C", "qualified");
    char* extra = NULL;
    if (asprintf(&extra,
                 "decision\t%s\ntarget\t-march=x86-64-v4\nhost-vector\t1\nkernels\ttest-link: passed\nitem\t%s\nconfiguration\t%s\nshard\t%s\nproduct\t%s\nsuite\tpassed\n",
                 chosen_decision, item, getenv("BUSTER_VECTOR_CONFIGURATIONS"), test_item_shard(item), chosen_product) < 0)
    {
        fail("out of memory");
    }
    append_line(record_path, extra);
    free(extra);
    char relative[PATH_MAX];
    snprintf(relative, sizeof(relative), "%s-%s-rest-draw-%s-%s", current_row_prefix(), at, level, candidate);
    ledger_fixture(records, relative, "take", 0);
    if (strncmp(chosen_product, "installed ", 10) == 0)
    {
        ledger_fixture(records, relative, "product", 0);
    }
}

static void remove_lines_starting(const char* path, const char* prefix)
{
    char* data = slurp(path);
    if (data == NULL)
    {
        fail("cannot read %s", path);
    }
    size_t prefix_length = strlen(prefix);
    char* output = malloc(strlen(data) + 1);
    size_t offset = 0;
    char* at = data;
    while (*at != 0)
    {
        char* newline = strchr(at, '\n');
        size_t length = newline != NULL ? (size_t)(newline - at + 1) : strlen(at);
        if (strncmp(at, prefix, prefix_length) != 0)
        {
            memcpy(output + offset, at, length);
            offset += length;
        }
        if (newline == NULL)
        {
            break;
        }
        at = newline + 1;
    }
    output[offset] = 0;
    write_text(path, output);
    free(output);
    free(data);
}

static void replace_line_starting(const char* path, const char* prefix, const char* replacement)
{
    remove_lines_starting(path, prefix);
    if (replacement != NULL)
    {
        append_line(path, replacement);
    }
}

static int fixture_verdict(const char* records)
{
    reset_calls();
    char arguments[PATH_MAX + 32];
    snprintf(arguments, sizeof(arguments), "verdict %s", records);
    return draw_command(NULL, arguments);
}

static void test_verdict_basic(void)
{
    char records[PATH_MAX];
    snprintf(records, sizeof(records), "%s/records", work);
    set_value("BUSTER_VECTOR_CONFIGURATIONS", "none");
    run("rm -rf -- '%s'", records);
    char draw_dir[PATH_MAX];
    char assign_one[PATH_MAX];
    snprintf(draw_dir, sizeof(draw_dir), "%s/vector-O3-1-draw-1-3", records);
    snprintf(assign_one, sizeof(assign_one), "%s/vector-O3-1-assign-1-n1x3-n2x5-n3x9", records);
    make_dirs(draw_dir);
    make_dirs(assign_one);
    char record_path[PATH_MAX];
    snprintf(record_path, sizeof(record_path), "%s/record", draw_dir);
    write_record_file(record_path, "1", "3", "AMD EPYC 9V45", "qualified");
    append_line(record_path, "decision\ttook n1\n");
    ledger_fixture(records, "vector-O3-1-rest-collect-1", "assign", 1);
    ledger_fixture(records, "vector-O3-1-rest-draw-1-3", "take", 0);
    set_value("GITHUB_RUN_ATTEMPT", "1");
    evidence_fixture(records, "1", "n1", "1", "3", NULL, NULL);
    evidence_fixture(records, "1", "n2", "1", "5", NULL, NULL);
    evidence_fixture(records, "1", "n3", "1", "9", NULL, NULL);
    if (fixture_verdict(records) == 0)
    {
        fail("an item without a holder passes");
    }
    expect_log_contains("incomplete: no qualifying CPU drawn for item(s) n4", "an unheld item is incomplete");
    char assign_dir[PATH_MAX];
    snprintf(assign_dir, sizeof(assign_dir), "%s/vector-O3-1-assign-2-n4x2", records);
    make_dirs(assign_dir);
    ledger_fixture(records, "vector-O3-1-rest-collect-2", "assign", 0);
    evidence_fixture(records, "1", "n4", "2", "2", NULL, NULL);
    if (fixture_verdict(records) != 0)
    {
        fail("every item's holder passing fails");
    }
    expect_log_contains("| n4 | none | 4 | 2 | 2 | 1 | Intel Xeon 8370C | installed 0123456789ab | passed |", "the verdict's table");
    expect_log_contains("| 1 | 1 | 3 | AMD EPYC 9V45 | qualified | took n1 |", "the verdict's draws");
    expect_log_contains("Counted **2 REST requests**", "the verdict includes its own quota sample in the request count");
    expect_log_contains("Hard first-attempt ceiling: **16** (480 at 30 runs/hour).", "the PR request ceiling leaves room at thirty runs per hour");
    pass();
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/vector-O3-1-rest-collect-2/assign.tsv", records);
    (void)unlink(path);
    if (fixture_verdict(records) == 0)
    {
        fail("an assignment without its REST ledger passes");
    }
    expect_log_contains("REST accounting is incomplete", "missing request evidence is not reported");
    ledger_fixture(records, "vector-O3-1-rest-collect-2", "assign", 0);
    pass();
    snprintf(path, sizeof(path), "%s/vector-O3-1-rest-draw-1-5/product.tsv", records);
    (void)unlink(path);
    if (fixture_verdict(records) == 0)
    {
        fail("a passing product consumer without its request ledger passes");
    }
    expect_log_contains("REST accounting is incomplete", "missing product request evidence is not reported");
    ledger_fixture(records, "vector-O3-1-rest-draw-1-5", "product", 0);
    snprintf(path, sizeof(path), "%s/vector-O3-1-rest-collect-2/assign.tsv", records);
    (void)truncate_file(path);
    if (fixture_verdict(records) == 0)
    {
        fail("an empty ledger passes as zero requests");
    }
    expect_log_contains("invalid REST ledger", "an empty ledger was not rejected");
    ledger_fixture(records, "vector-O3-1-rest-collect-2", "assign", 0);
    pass();
}

static void test_verdict_evidence(void)
{
    char records[PATH_MAX];
    snprintf(records, sizeof(records), "%s/records", work);
    char evidence_record[PATH_MAX];
    snprintf(evidence_record, sizeof(evidence_record), "%s/vector-O3-1-evidence-n2/record", records);
    set_value("BUSTER_VECTOR_CONFIGURATIONS", "none");
    set_value("GITHUB_RUN_ATTEMPT", "1");
    evidence_fixture(records, "1", "n2", "1", "6", NULL, NULL);
    if (fixture_verdict(records) == 0)
    {
        fail("another candidate's evidence passes");
    }
    expect_log_contains("Item(s) n2 have no single passing", "another candidate's evidence fails the item");
    evidence_fixture(records, "1", "n2", "1", "5", NULL, NULL);
    remove_lines_starting(evidence_record, "kernels");
    if (fixture_verdict(records) == 0)
    {
        fail("evidence without the kernels passes");
    }
    const char* fields[] = { "cpu\t", "target\t" };
    for (int i = 0; i < 2; i += 1)
    {
        evidence_fixture(records, "1", "n2", "1", "5", NULL, NULL);
        remove_lines_starting(evidence_record, fields[i]);
        if (fixture_verdict(records) == 0)
        {
            fail("evidence without %s passes", fields[i]);
        }
    }
    evidence_fixture(records, "1", "n2", "1", "5", NULL, NULL);
    replace_line_starting(evidence_record, "kernels\t", "kernels\ttest-link: failed\n");
    if (fixture_verdict(records) == 0)
    {
        fail("a failed kernel test passes");
    }
    evidence_fixture(records, "1", "n2", "1", "5", NULL, NULL);
    evidence_fixture(records, "1", "n1", "1", "3", "took n1", "installed 0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef");
    if (fixture_verdict(records) == 0)
    {
        fail("an item 1 that installed its product passes");
    }
    evidence_fixture(records, "1", "n1", "1", "3", "took n1", "built");
    if (fixture_verdict(records) == 0)
    {
        fail("a product without its digest passes");
    }
    evidence_fixture(records, "1", "n1", "1", "3", NULL, NULL);
    char built_product[128];
    snprintf(built_product, sizeof(built_product), "built %s", sha_one);
    evidence_fixture(records, "1", "n2", "1", "5", "took n2", built_product);
    if (fixture_verdict(records) == 0)
    {
        fail("an item that built its own product passes");
    }
    evidence_fixture(records, "1", "n2", "1", "5", NULL, NULL);
    if (fixture_verdict(records) != 0)
    {
        fail("the restored evidence fails");
    }
    pass();
    char n3_dir[PATH_MAX];
    snprintf(n3_dir, sizeof(n3_dir), "%s/vector-O3-1-evidence-n3", records);
    run("rm -rf -- '%s'", n3_dir);
    set_value("GITHUB_RUN_ATTEMPT", "2");
    if (fixture_verdict(records) == 0)
    {
        fail("a failed item passes");
    }
    evidence_fixture(records, "2", "n3", "1", "9", "took n3 again (assigned in attempt 1)", NULL);
    if (fixture_verdict(records) != 0)
    {
        fail("a rerun holder's pass fails");
    }
    expect_log_contains("| n3 | none | 3 | 1 | 9 | 2 | Intel Xeon 8370C |", "the rerun's row");
    set_value("GITHUB_RUN_ATTEMPT", "3");
    char assign3[PATH_MAX];
    snprintf(assign3, sizeof(assign3), "%s/vector-O3-3-assign-1-n1x1-n2x2-n3x3-n4x4", records);
    make_dirs(assign3);
    ledger_fixture(records, "vector-O3-3-rest-collect-1", "assign", 1);
    if (fixture_verdict(records) == 0)
    {
        fail("a full rerun passes on an earlier attempt's executions");
    }
    evidence_fixture(records, "3", "n1", "1", "1", NULL, NULL);
    evidence_fixture(records, "3", "n2", "1", "2", NULL, NULL);
    evidence_fixture(records, "3", "n3", "1", "3", NULL, NULL);
    evidence_fixture(records, "3", "n4", "1", "4", NULL, NULL);
    if (fixture_verdict(records) != 0)
    {
        fail("a full rerun's executions fail");
    }
    pass();
    run("rm -rf -- '%s'", records);
    set_value("BUSTER_VECTOR_CONFIGURATIONS", "none thread");
    set_value("GITHUB_RUN_ATTEMPT", "1");
    char pool_assign[PATH_MAX];
    snprintf(pool_assign, sizeof(pool_assign), "%s/vector-O3-1-assign-1-t1x1-t2x2-t3x3-t4x4-n1x5-n2x6-n3x7-n4x8", records);
    make_dirs(pool_assign);
    ledger_fixture(records, "vector-O3-1-rest-collect-1", "assign", 1);
    const char* pool_items[] = { "t1", "t2", "t3", "t4", "n1", "n2", "n3", "n4" };
    for (int i = 0; i < 8; i += 1)
    {
        set_value("BUSTER_VECTOR_CONFIGURATIONS", pool_items[i][0] == 't' ? "thread" : "none");
        char candidate[16];
        snprintf(candidate, sizeof(candidate), "%d", i + 1);
        evidence_fixture(records, "1", pool_items[i], "1", candidate, NULL, NULL);
    }
    set_value("BUSTER_VECTOR_CONFIGURATIONS", "none thread");
    if (fixture_verdict(records) != 0)
    {
        fail("a pool's executions fail");
    }
    expect_log_contains("| t3 | thread | 3 | 1 | 3 | 1 |", "a pool's table");
    set_value("BUSTER_VECTOR_CONFIGURATIONS", "none");
    evidence_fixture(records, "1", "t3", "1", "3", NULL, NULL);
    set_value("BUSTER_VECTOR_CONFIGURATIONS", "none thread");
    if (fixture_verdict(records) == 0)
    {
        fail("an item's evidence of another configuration passes");
    }
    set_value("BUSTER_VECTOR_CONFIGURATIONS", "none");
}


static char* unrelated_job(int index)
{
    char* result = NULL;
    if (asprintf(&result, "unrelated %d|completed|1|success", index) < 0)
    {
        fail("out of memory");
    }
    return result;
}

static void test_verdict_snapshots(void)
{
    char records[PATH_MAX];
    char assignment_path[PATH_MAX];
    snprintf(records, sizeof(records), "%s/records", work);
    snprintf(assignment_path, sizeof(assignment_path), "%s/vector-assignment", getenv("RUNNER_TEMP"));
    set_value("BUSTER_VECTOR_CONFIGURATIONS", "none");
    set_value("GITHUB_RUN_ATTEMPT", "1");
    const char* flaky_probes[] = {
        "vector-O3-1-probe-1-5-yes", "vector-O3-1-probe-1-9-yes", "vector-O3-1-probe-1-3-yes",
        "vector-O3-1-probe-1-12-yes"
    };
    set_artifacts(4, flaky_probes);
    set_jobs(1, 0, NULL);
    reset_calls();
    reset_output();
    char sleeps_path[PATH_MAX];
    snprintf(sleeps_path, sizeof(sleeps_path), "%s/clock/sleeps", work);
    (void)truncate_file(sleeps_path);
    char* environment = path_environment(sleeps_path,
        "FIXTURE_ARTIFACT_FAILURES=3 FIXTURE_ARTIFACT_EMPTY_CALL=4 VECTOR_DRAW_POLL=2 VECTOR_DRAW_POLL_LIMIT=5 VECTOR_DRAW_COLLECT_LIMIT=600");
    if (draw_command(environment, "assign 1 12 4") != 0)
    {
        fail("a failing listing's assignment");
    }
    free(environment);
    if (!sleeps_equal("4 5 5 2 "))
    {
        fail("a failing listing's back-off");
    }
    expect_output("name", "vector-O3-1-assign-1-n1x3-n2x5-n3x9-n4x12", "the assignment after the back-off");
    if (rest_calls() != 2 || job_calls() != 1)
    {
        fail("artifact retries consume REST requests");
    }
    pass();
    char** many = calloc(201, sizeof(char*));
    if (many == NULL)
    {
        fail("out of memory");
    }
    many[0] = draw_spec("1", "3", "completed", "1", "failure");
    for (int i = 2; i <= 101; i += 1)
    {
        many[i - 1] = unrelated_job(i);
    }
    const char* assign_name[] = { "vector-O3-1-assign-1-n1x3" };
    set_jobs(1, 101, (const char* const*)many);
    set_artifacts(1, assign_name);
    if (fixture_product("none") == 0)
    {
        fail("a completed builder without its product");
    }
    expect_log_contains("ended (failure) in attempt 1 without publishing", "a paginated builder failure lost its reason");
    if (rest_calls() != 2 || charged("product") != 2)
    {
        fail("both jobs pages were not counted");
    }
    char rest_path[PATH_MAX];
    snprintf(rest_path, sizeof(rest_path), "%s/rest-calls", fixture_path);
    if (!file_contains(rest_path, "page=1") || !file_contains(rest_path, "page=2"))
    {
        fail("the paginated jobs snapshot skipped a page");
    }
    pass();
    if (fixture_product_env("FIXTURE_FAIL_PAGE=2", "none") == 0)
    {
        fail("a missing product with a failed jobs page");
    }
    expect_log_contains("no product of none", "a partial jobs snapshot decided the builder ended");
    if (rest_calls() != 2 || charged("product") != 2)
    {
        fail("a failed jobs page or retry escaped the allowance");
    }
    char product_ledger[PATH_MAX];
    snprintf(product_ledger, sizeof(product_ledger), "%s/vector-rest/product.tsv", getenv("RUNNER_TEMP"));
    if (!file_has_line_starting(product_ledger, "2\t503\t"))
    {
        fail("the failed page was not charged");
    }
    pass();
    for (int i = 102; i <= 201; i += 1)
    {
        many[i - 1] = unrelated_job(i);
    }
    set_jobs(1, 201, (const char* const*)many);
    if (fixture_product("none") == 0)
    {
        fail("an unpublished product after an over-budget jobs snapshot");
    }
    expect_log_contains("no product of none", "a truncated over-budget snapshot decided builder completion");
    if (rest_calls() != 2 || charged("product") != 2)
    {
        fail("a product waiter exceeded two jobs pages");
    }
    if (artifact_calls() <= 2)
    {
        fail("the repeated artifact wait was not exercised");
    }
    pass();
    for (int i = 0; i < 201; i += 1)
    {
        free(many[i]);
    }
    free(many);
    const char* ended_names[] = { "vector-O3-1-assign-1-n1x3", "vector-O3-1-builder-none-ended" };
    set_artifacts(2, ended_names);
    if (fixture_product("none") == 0)
    {
        fail("an ended builder without its product");
    }
    expect_log_contains("ended (publication finished)", "the builder-ended marker did not explain failure");
    if (rest_calls() != 0 || charged("product") != 0)
    {
        fail("a builder-ended marker still lists jobs");
    }
    pass();
    char* completed_spec = draw_spec("1", "3", "completed", "1", "success");
    set_jobs(1, 1, (const char* const*)&completed_spec);
    set_artifacts(1, assign_name);
    char* product_after = sha_product_name("1", "none", sha_one);
    char* after_env = NULL;
    if (asprintf(&after_env, "FIXTURE_PRODUCT_AFTER_JOBS=%s", product_after) < 0)
    {
        fail("out of memory");
    }
    if (fixture_product_env(after_env, "none") != 0)
    {
        fail("a product published between artifact and jobs reads");
    }
    free(after_env);
    expect_output("digest", sha_one, "the refreshed product's digest");
    if (artifact_calls() < 2 || rest_calls() != 1)
    {
        fail("the product snapshot was not refreshed after the completed status");
    }
    free(completed_spec);
    free(product_after);
    pass();
    const char* guard_probe[] = { "vector-O3-1-probe-1-3-yes" };
    const char* modes[] = { "reserve", "headers" };
    for (int i = 0; i < 2; i += 1)
    {
        set_artifacts(1, guard_probe);
        set_jobs(1, 0, NULL);
        reset_calls();
        reset_output();
        const char* env = strcmp(modes[i], "reserve") == 0
            ? "FIXTURE_REMAINING=100 VECTOR_DRAW_COLLECT_LIMIT=0"
            : "FIXTURE_OMIT_HEADERS=1 VECTOR_DRAW_COLLECT_LIMIT=0";
        if (draw_command(env, "assign 1 12 4") != 0)
        {
            fail("a REST guard blocked an artifact-derived assignment");
        }
        expect_log_contains(strcmp(modes[i], "reserve") == 0 ? "preserving the REST reserve" : "lacks valid quota headers",
                            "a REST guard response reason");
        expect_output("name", "vector-O3-1-assign-1-n1x3", "a REST guard blocked an artifact-derived assignment");
        if (rest_calls() != 1 || job_calls() != 0)
        {
            fail("a REST guard allowed another request");
        }
        pass();
    }
    reset_calls();
    reset_output();
    if (draw_command("FIXTURE_HTTP_STATUS=503 FIXTURE_ARTIFACT_FAIL=1 VECTOR_DRAW_COLLECT_LIMIT=0", "assign 1 12 4") == 0)
    {
        fail("a collector published an assignment without any successful artifact read");
    }
    char* output_data = slurp(output_path);
    if (output_data == NULL || output_data[0] != 0 || !file_contains(log_path, "no complete artifact listing"))
    {
        fail("a failed artifact read published partial output");
    }
    free(output_data);
    if (rest_calls() != 1 || charged("assign") != 1)
    {
        fail("a failed quota sample was not charged");
    }
    pass();
    reset_calls();
    reset_output();
    const char* level_two_probes[] = {
        "vector-O3-1-probe-2-1-yes", "vector-O3-1-probe-2-2-yes", "vector-O3-1-probe-2-3-yes", "vector-O3-1-probe-2-4-yes"
    };
    set_artifacts(4, level_two_probes);
    if (draw_command("VECTOR_DRAW_COLLECT_LIMIT=0", "assign 2 4 4") == 0)
    {
        fail("a later draw assigned without its earlier assignment");
    }
    output_data = slurp(output_path);
    if (output_data == NULL || output_data[0] != 0 || !file_contains(log_path, "earlier assignment is missing or ambiguous"))
    {
        fail("an unknown earlier assignment was treated as empty");
    }
    free(output_data);
    if (rest_calls() != 0)
    {
        fail("missing assignment polling reached REST");
    }
    pass();
    set_value("GITHUB_RUN_ATTEMPT", "2");
    char* product_none = sha_product_name("1", "none", sha_one);
    const char* rerun_artifacts[] = { "vector-O3-1-assign-1-n1x3-n2x5", product_none };
    char* rc1 = collector_spec("1", "completed", "1");
    char* rd13 = draw_spec("1", "3", "completed", "1", "success");
    char* rd15 = draw_spec("1", "5", "in_progress", "2", "");
    const char* rerun_specs[] = { rc1, rd13, rd15 };
    set_artifacts(2, rerun_artifacts);
    set_jobs(2, 3, rerun_specs);
    if (fixture_take_env("FIXTURE_REMAINING=100", "1", "5", "qualified") == 0)
    {
        fail("a rate-limited rerun reused its earlier assignment");
    }
    if (!environment_file_empty() || !file_contains(log_path, "refusing an earlier assignment"))
    {
        fail("the rerun assignment failure was not explicit");
    }
    if (rest_calls() != 1 || job_calls() != 0)
    {
        fail("a rerun candidate consumed its reserve");
    }
    if (fixture_product_env("FIXTURE_REMAINING=100", "none") == 0)
    {
        fail("a rate-limited rerun reused its earlier product");
    }
    output_data = slurp(output_path);
    if (output_data == NULL || output_data[0] != 0 || !file_contains(log_path, "refusing an earlier product"))
    {
        fail("the rerun product failure was not explicit");
    }
    free(output_data);
    if (rest_calls() != 1 || job_calls() != 0)
    {
        fail("a rerun product waiter consumed its reserve");
    }
    pass();
    char* many2[101];
    many2[0] = strdup(rc1);
    many2[1] = strdup(rd13);
    many2[2] = strdup(rd15);
    for (int i = 4; i <= 101; i += 1)
    {
        many2[i - 1] = unrelated_job(i);
    }
    set_jobs(2, 101, (const char* const*)many2);
    if (fixture_take("1", "5", "qualified") != 0)
    {
        fail("a rerun with a complete two-page identity");
    }
    expect_setting("BUSTER_VECTOR_ITEM", "n2", "a rerun's item");
    if (rest_calls() != 3)
    {
        fail("a rerun failed to charge its metadata and both job pages");
    }
    if (fixture_take_env("FIXTURE_FAIL_PAGE=2", "1", "5", "qualified") == 0)
    {
        fail("a rerun reused an assignment from a partial jobs page");
    }
    if (!environment_file_empty() || rest_calls() != 3)
    {
        fail("a partial rerun snapshot wrote a decision or retried");
    }
    pass();
    char jobs_file[PATH_MAX];
    char invalid_file[PATH_MAX];
    snprintf(jobs_file, sizeof(jobs_file), "%s/jobs-2.json", fixture_path);
    snprintf(invalid_file, sizeof(invalid_file), "%s/invalid-jobs", work);
    if (run("jq '.jobs[100].id = .jobs[0].id' '%s' > '%s' && mv -- '%s' '%s'", jobs_file, invalid_file, invalid_file, jobs_file) != 0)
    {
        fail("cannot corrupt job id");
    }
    if (fixture_take("1", "5", "qualified") == 0)
    {
        fail("a duplicated job across pages established rerun identity");
    }
    if (!environment_file_empty() || rest_calls() != 3)
    {
        fail("a duplicate jobs snapshot wrote an assignment");
    }
    set_jobs(2, 3, rerun_specs);
    if (run("jq '.jobs[0].started_at = \"not-a-timestamp\"' '%s' > '%s' && mv -- '%s' '%s'", jobs_file, invalid_file, invalid_file, jobs_file) != 0)
    {
        fail("cannot corrupt job timestamp");
    }
    if (fixture_take("1", "5", "qualified") == 0)
    {
        fail("a malformed job timestamp established a carried-over collector");
    }
    if (!environment_file_empty())
    {
        fail("a malformed timestamp wrote an assignment");
    }
    if (fixture_product("none") == 0)
    {
        fail("a malformed jobs snapshot reused an old product");
    }
    output_data = slurp(output_path);
    if (output_data == NULL || output_data[0] != 0)
    {
        fail("a malformed jobs snapshot wrote a product");
    }
    free(output_data);
    pass();
    for (int i = 0; i < 101; i += 1)
    {
        free(many2[i]);
    }
    free(rc1);
    free(rd13);
    free(rd15);
    free(product_none);
    run("rm -rf -- '%s'", records);
    set_value("GITHUB_RUN_ATTEMPT", "1");
    char dir1[PATH_MAX];
    char dir2[PATH_MAX];
    char dir3[PATH_MAX];
    char dir4[PATH_MAX];
    snprintf(dir1, sizeof(dir1), "%s/vector-O3-1-assign-1-n1x3-n2x5-n3x9-n4x12", records);
    snprintf(dir2, sizeof(dir2), "%s/vector-O3-1-assign-2", records);
    snprintf(dir3, sizeof(dir3), "%s/vector-O3-1-assign-3", records);
    snprintf(dir4, sizeof(dir4), "%s/vector-O3-1-assign-4", records);
    make_dirs(dir1);
    make_dirs(dir2);
    make_dirs(dir3);
    make_dirs(dir4);
    ledger_fixture(records, "vector-O3-1-rest-collect-1", "assign", 3);
    for (int level = 2; level <= 4; level += 1)
    {
        char relative[256];
        snprintf(relative, sizeof(relative), "vector-O3-1-rest-collect-%d", level);
        ledger_fixture(records, relative, "assign", 2);
    }
    const char* items[] = { "n1", "n2", "n3", "n4" };
    const char* candidates[] = { "3", "5", "9", "12" };
    for (int i = 0; i < 4; i += 1)
    {
        char draw_dir[PATH_MAX];
        char draw_record[PATH_MAX];
        snprintf(draw_dir, sizeof(draw_dir), "%s/vector-O3-1-draw-1-%s", records, candidates[i]);
        make_dirs(draw_dir);
        snprintf(draw_record, sizeof(draw_record), "%s/record", draw_dir);
        write_record_file(draw_record, "1", candidates[i], "AMD EPYC 9V45", "qualified");
        char decision[128];
        snprintf(decision, sizeof(decision), "decision\ttook %s\n", items[i]);
        append_line(draw_record, decision);
        evidence_fixture(records, "1", items[i], "1", candidates[i], NULL, NULL);
        char relative[256];
        snprintf(relative, sizeof(relative), "vector-O3-1-rest-draw-1-%s", candidates[i]);
        ledger_fixture(records, relative, "take", 0);
        if (i != 0)
        {
            ledger_fixture(records, relative, "product", 2);
        }
    }
    if (fixture_verdict(records) != 0)
    {
        fail("a complete plain run at its request ceiling");
    }
    expect_log_contains("Counted **16 REST requests**", "the complete run lost its counted budget");
    expect_log_contains("Hard first-attempt ceiling: **16** (480 at 30 runs/hour).", "the complete run lost its thirty-run bound");
    ledger_fixture(records, "vector-O3-1-rest-draw-1-5", "product", 3);
    if (fixture_verdict(records) == 0)
    {
        fail("a plain run exceeding its request ceiling passed");
    }
    expect_log_contains("REST request ceiling exceeded: 17 > 16", "the aggregate request ceiling was not enforced");
    pass();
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

static bool copy_file_content(const char* source, const char* destination)
{
    char* data = slurp(source);
    bool ok = data != NULL && write_text(destination, data);
    free(data);
    return ok;
}

static char* record_field(const char* key)
{
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/vector-draw/record", getenv("RUNNER_TEMP"));
    char* data = slurp(path);
    char* result = NULL;
    size_t key_length = strlen(key);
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
            if (strncmp(at, key, key_length) == 0 && at[key_length] == '\t')
            {
                result = strdup(at + key_length + 1);
                break;
            }
            if (newline == NULL)
            {
                break;
            }
            at = newline + 1;
        }
        free(data);
    }
    return result != NULL ? result : strdup("");
}

static void test_native(void)
{
    set_value("BUSTER_HOST_ARCH", "native");
    set_value("BUSTER_VECTOR_CONFIGURATIONS", "none");
    set_value("GITHUB_RUN_ATTEMPT", "1");
    char* product_thread = sha_product_name("1", "thread", sha_one);
    const char* take_names[] = {
        "vector-O3-1-assign-1-n1x4", "native-O3-1-assign-1-n1x3-n2x5-n3x9-n4x12"
    };
    set_artifacts(2, take_names);
    set_jobs(1, 0, NULL);
    if (fixture_take("1", "3", "qualified") != 0)
    {
        fail("a native row's candidate that takes its item");
    }
    expect_setting("BUSTER_VECTOR_ITEM", "n1", "a native row's item");
    expect_setting("BUSTER_VECTOR_BUILDER", "0", "a native row's item 1 builds no product");
    if (fixture_take("1", "4", "qualified") != 0)
    {
        fail("a native candidate the vector row's assignment names");
    }
    if (!environment_file_empty())
    {
        fail("the vector row's assignment names a native row's candidate");
    }
    if (fixture_take_env("BUSTER_HOST_ARCH=x86-64", "1", "3", "qualified") == 0)
    {
        fail("a row the draws have none of");
    }
    char records[PATH_MAX];
    snprintf(records, sizeof(records), "%s/records", work);
    run("rm -rf -- '%s'", records);
    char assign_dir[PATH_MAX];
    snprintf(assign_dir, sizeof(assign_dir), "%s/native-O3-1-assign-1-n1x3-n2x5-n3x9-n4x12", records);
    make_dirs(assign_dir);
    ledger_fixture(records, "native-O3-1-rest-collect-1", "assign", 1);
    const char* items[] = { "n1", "n2", "n3", "n4" };
    const char* candidates[] = { "3", "5", "9", "12" };
    char built_product[256];
    snprintf(built_product, sizeof(built_product), "built %s", sha_one);
    for (int i = 0; i < 4; i += 1)
    {
        char draw_dir[PATH_MAX];
        char draw_record[PATH_MAX];
        snprintf(draw_dir, sizeof(draw_dir), "%s/native-O3-1-draw-1-%s", records, candidates[i]);
        make_dirs(draw_dir);
        snprintf(draw_record, sizeof(draw_record), "%s/record", draw_dir);
        write_record_file(draw_record, "1", candidates[i], "AMD EPYC 9V45", "qualified");
        char decision[128];
        snprintf(decision, sizeof(decision), "decision\ttook %s\n", items[i]);
        append_line(draw_record, decision);
        char evidence_decision[128];
        snprintf(evidence_decision, sizeof(evidence_decision), "took %s", items[i]);
        evidence_fixture(records, "1", items[i], "1", candidates[i], evidence_decision, built_product);
    }
    if (fixture_verdict(records) != 0)
    {
        fail("a native row whose every item built its compiler");
    }
    char installed_product[256];
    snprintf(installed_product, sizeof(installed_product), "installed %s", sha_one);
    evidence_fixture(records, "1", "n3", "1", "9", "took n3", installed_product);
    if (fixture_verdict(records) == 0)
    {
        fail("a native item that installed a product passes");
    }
    unset_value("BUSTER_HOST_ARCH");
    free(product_thread);
    pass();
}

static void job_evidence_fixture(const char* records, const char* item, const char* level, const char* candidate, const char* suite)
{
    char draw_dir[PATH_MAX];
    char evidence_dir[PATH_MAX];
    char draw_record[PATH_MAX];
    char evidence_record[PATH_MAX];
    const char* prefix = current_row_prefix();
    snprintf(draw_dir, sizeof(draw_dir), "%s/%s-1-draw-%s-%s", records, prefix, level, candidate);
    snprintf(evidence_dir, sizeof(evidence_dir), "%s/%s-1-evidence-%s", records, prefix, item);
    make_dirs(draw_dir);
    make_dirs(evidence_dir);
    snprintf(draw_record, sizeof(draw_record), "%s/record", draw_dir);
    write_record_file(draw_record, level, candidate, "AMD EPYC 9V45", "qualified");
    char decision[128];
    snprintf(decision, sizeof(decision), "decision\ttook %s\n", item);
    append_line(draw_record, decision);
    snprintf(evidence_record, sizeof(evidence_record), "%s/record", evidence_dir);
    if (!copy_file_content(draw_record, evidence_record))
    {
        fail("cannot copy the job draw record");
    }
    char* extra = NULL;
    if (asprintf(&extra, "item\t%s\nconfiguration\tfuzz\nshard\t%s\nsuite\t%s\n", item, test_item_shard(item), suite) < 0)
    {
        fail("out of memory");
    }
    append_line(evidence_record, extra);
    free(extra);
    char relative[256];
    snprintf(relative, sizeof(relative), "%s-1-rest-draw-%s-%s", prefix, level, candidate);
    ledger_fixture(records, relative, "take", 0);
}

static void test_job_draws(void)
{
    set_value("BUSTER_DRAW_ROW", "fuzz");
    set_value("GITHUB_RUN_ATTEMPT", "1");
    set_value("BUSTER_VECTOR_CONFIGURATIONS", "none");
    const char* fuzz_probes[] = {
        "fuzz-1-probe-1-2-yes", "fuzz-1-probe-1-3-yes", "fuzz-1-probe-1-1-no",
        "native-O3-1-probe-1-1-yes", "vector-O3-1-probe-1-1-yes"
    };
    set_artifacts(5, fuzz_probes);
    set_jobs(1, 0, NULL);
    reset_output();
    if (draw_command(NULL, "assign 1 6 4") != 0)
    {
        fail("a job's collector");
    }
    expect_output("name", "fuzz-1-assign-1-fl1x2-fw1x3", "a job's assignment");
    expect_output("count", "0", "a job's assignment count");
    if (draw_command(NULL, "assign 1 5 4") == 0)
    {
        fail("a first draw of a job's two items with 5 candidates");
    }
    reset_output();
    const char* late_probes[] = {
        "fuzz-1-probe-1-1-no", "fuzz-1-probe-1-2-no", "native-O3-1-probe-1-1-yes"
    };
    char* vector_draw = draw_spec("1", "3", "completed", "1", "success");
    const char* raw_native_draw = "Tests on Ubuntu 26.04 (native, none, O3) / Vector draw 1, candidate 3 (Clang 23, none, O3)|completed|1|success";
    const char* other_jobs[] = { vector_draw, raw_native_draw };
    set_artifacts(3, late_probes);
    set_jobs(1, 2, other_jobs);
    if (draw_command(NULL, "assign 1 6 4") != 0)
    {
        fail("a job's late collector");
    }
    expect_log_contains("::warning", "other rows' ended candidates decided a job's draw");
    expect_output("name", "fuzz-1-assign-1", "a job's draw without a holder");
    expect_output("count", "8", "a job's draw without a holder count");
    reset_output();
    char* own_ended[4];
    for (int i = 0; i < 4; i += 1)
    {
        char candidate[16];
        snprintf(candidate, sizeof(candidate), "%d", i + 3);
        own_ended[i] = fuzz_draw_spec("1", candidate, "completed", "1", "failure");
    }
    const char* own_jobs[] = { own_ended[0], own_ended[1], own_ended[2], own_ended[3], raw_native_draw };
    set_jobs(1, 5, own_jobs);
    if (draw_command(NULL, "assign 1 6 4") != 0)
    {
        fail("a job's collector whose candidates all decided");
    }
    if (file_contains(log_path, "::warning"))
    {
        fail("a job's own ended candidate did not decide its draw");
    }
    expect_output("name", "fuzz-1-assign-1", "a job's own ended candidate decides its draw");
    free(vector_draw);
    for (int i = 0; i < 4; i += 1)
    {
        free(own_ended[i]);
    }
    pass();
    const char* take_names[] = { "fuzz-1-assign-1-fl1x2-fw1x3", "native-O3-1-assign-1-n1x2" };
    set_artifacts(2, take_names);
    if (fixture_take("1", "2", "qualified") != 0)
    {
        fail("a job's candidate that takes its item");
    }
    expect_setting("BUSTER_VECTOR_ITEM", "fl1", "a job's item");
    expect_setting("BUSTER_SHARD", "1", "a job's item shard");
    expect_setting("BUSTER_VECTOR_SHARDS", "1", "a job's item shards");
    expect_setting("BUSTER_VECTOR_BUILDER", "0", "a job's item builder");
    if (file_contains(env_path, "BUSTER_SANITIZER="))
    {
        fail("a job's item sets a sanitizer");
    }
    expect_setting("BUSTER_DRAW_CONFIGURATION", "fuzz", "a job's item's configuration");
    if (!file_contains(log_path, "Vector item fl1: fuzz, shard 1 of 1"))
    {
        fail("a job's item line");
    }
    if (fixture_take("1", "3", "qualified") != 0)
    {
        fail("a job's candidate that takes the Wavefront item");
    }
    expect_setting("BUSTER_VECTOR_ITEM", "fw1", "a job's Wavefront item");
    if (!file_contains(log_path, "Vector item fw1: fuzz, shard 1 of 1"))
    {
        fail("a job's Wavefront item line");
    }
    set_value("GITHUB_RUN_ATTEMPT", "2");
    char* own_collector = fuzz_collector_spec("1", "completed", "1");
    const char* raw_native_assign = "Tests on Ubuntu 26.04 (native, none, O3) / Vector draw 1's assignment (Clang 23, none, O3)|completed|2";
    const char* rerun_jobs[] = { own_collector, raw_native_assign };
    set_jobs(2, 2, rerun_jobs);
    if (fixture_take("1", "2", "qualified") != 0)
    {
        fail("a job's holder that reruns");
    }
    expect_setting("BUSTER_VECTOR_ITEM", "fl1", "a job's rerun holder item");
    char record_path[PATH_MAX];
    snprintf(record_path, sizeof(record_path), "%s/record", work);
    if (!file_contains(record_path, "decision\ttook fl1 again (assigned in attempt 1)"))
    {
        fail("a job's holder retakes its item in a rerun");
    }
    free(own_collector);
    set_value("GITHUB_RUN_ATTEMPT", "1");
    pass();
    char records[PATH_MAX];
    snprintf(records, sizeof(records), "%s/records", work);
    run("rm -rf -- '%s'", records);
    char assign_dir[PATH_MAX];
    snprintf(assign_dir, sizeof(assign_dir), "%s/fuzz-1-assign-1", records);
    make_dirs(assign_dir);
    ledger_fixture(records, "fuzz-1-rest-collect-1", "assign", 1);
    char native_other[PATH_MAX];
    snprintf(native_other, sizeof(native_other), "%s/native-O3-1-assign-1-n1x3", records);
    make_dirs(native_other);
    if (fixture_verdict(records) == 0)
    {
        fail("a job's verdict without its item");
    }
    expect_log_contains("incomplete: no qualifying CPU drawn for item(s) fl1 fw1", "a job's items without a holder");
    char assign_two[PATH_MAX];
    snprintf(assign_two, sizeof(assign_two), "%s/fuzz-1-assign-2-fl1x3-fw1x4", records);
    make_dirs(assign_two);
    ledger_fixture(records, "fuzz-1-rest-collect-2", "assign", 0);
    job_evidence_fixture(records, "fl1", "2", "3", "passed");
    job_evidence_fixture(records, "fw1", "2", "4", "passed");
    if (fixture_verdict(records) != 0)
    {
        fail("a job whose items passed on their holders' CPUs");
    }
    expect_log_contains("## Vector row (fuzz), attempt 1", "a job's verdict title");
    expect_log_contains("| fl1 | fuzz | 1 | 2 | 3 | 1 | AMD EPYC 9V45 | none - | passed |", "a job's linker verdict table row");
    expect_log_contains("| fw1 | fuzz | 1 | 2 | 4 | 1 | AMD EPYC 9V45 | none - | passed |", "a job's Wavefront verdict table row");
    job_evidence_fixture(records, "fw1", "2", "4", "failed");
    if (fixture_verdict(records) == 0)
    {
        fail("a job's item whose steps failed passes");
    }
    unset_value("BUSTER_DRAW_ROW");
    pass();
}

static void test_wavefront_draw(void)
{
    set_value("BUSTER_DRAW_ROW", "wavefront");
    set_value("BUSTER_DRAW_CONFIGURATIONS", "wavefront");
    set_value("GITHUB_RUN_ATTEMPT", "1");
    set_value("BUSTER_VECTOR_CONFIGURATIONS", "none");
    const char* probes[] = {
        "wavefront-1-probe-1-1-yes", "wavefront-1-probe-1-2-no", "wavefront-1-probe-1-3-yes", "wavefront-1-probe-1-5-yes",
        "fuzz-1-probe-1-2-yes", "vector-O3-1-probe-1-2-yes"
    };
    set_artifacts(6, probes);
    set_jobs(1, 0, NULL);
    reset_output();
    if (draw_command(NULL, "assign 1 9 4") != 0)
    {
        fail("the wavefront gates' collector");
    }
    expect_output("name", "wavefront-1-assign-1-w1x1-w3x3-w2x5", "the wavefront gates' assignment");
    expect_output("count", "0", "the wavefront gates' assignment count");
    if (draw_command(NULL, "assign 1 8 4") == 0)
    {
        fail("a first draw of the three wavefront items with 8 candidates");
    }
    const char* assign_names[] = { "wavefront-1-assign-1-w1x1-w3x3-w2x5", "fuzz-1-assign-1-fl1x1" };
    set_artifacts(2, assign_names);
    if (fixture_take("1", "1", "qualified") != 0)
    {
        fail("the wavefront candidate that takes its item");
    }
    expect_setting("BUSTER_VECTOR_ITEM", "w1", "the wavefront item");
    expect_setting("BUSTER_SHARD", "1", "the wavefront item shard");
    expect_setting("BUSTER_VECTOR_SHARDS", "3", "the wavefront item shards");
    expect_setting("BUSTER_VECTOR_BUILDER", "0", "the wavefront item builder");
    if (file_contains(env_path, "BUSTER_SANITIZER="))
    {
        fail("the wavefront item sets a sanitizer");
    }
    expect_setting("BUSTER_DRAW_CONFIGURATION", "wavefront", "the wavefront item's configuration");
    if (!file_contains(log_path, "Vector item w1: wavefront, shard 1 of 3"))
    {
        fail("the wavefront item's line");
    }
    if (fixture_take("1", "3", "qualified") != 0)
    {
        fail("the wavefront candidate that takes w3");
    }
    expect_setting("BUSTER_VECTOR_ITEM", "w3", "the second wavefront item");
    expect_setting("BUSTER_DRAW_CONFIGURATION", "wavefront", "the second wavefront item's configuration");
    // On runs that run the sanitizer configurations, the wavefront row holds w1 to w3, m1 and t1 (#5467, #5966).
    set_value("BUSTER_DRAW_CONFIGURATIONS", "wavefront memory thread");
    const char* san_probes[] = {
        "wavefront-1-probe-1-1-yes", "wavefront-1-probe-1-2-no", "wavefront-1-probe-1-4-yes",
        "wavefront-1-probe-1-7-yes", "wavefront-1-probe-1-9-yes", "wavefront-1-probe-1-12-yes", "fuzz-1-probe-1-3-yes"
    };
    set_artifacts(7, san_probes);
    set_jobs(1, 0, NULL);
    reset_output();
    if (draw_command(NULL, "assign 1 15 4") != 0)
    {
        fail("the wavefront sanitizer collector");
    }
    expect_output("name", "wavefront-1-assign-1-w1x1-w3x4-w2x7-m1x9-t1x12", "the wavefront sanitizer assignment");
    expect_output("count", "0", "the wavefront sanitizer assignment count");
    if (draw_command(NULL, "assign 1 14 4") == 0)
    {
        fail("a first draw of the five wavefront items with 14 candidates");
    }
    if (!file_contains(log_path, "at least 3 per item (w1 w3 w2 m1 t1)"))
    {
        fail("the wavefront sanitizer refused draw unexplained");
    }
    const char* san_assign[] = { "wavefront-1-assign-1-w1x1-w3x4-w2x7-m1x9-t1x12" };
    set_artifacts(1, san_assign);
    if (fixture_take("1", "9", "qualified") != 0)
    {
        fail("the wavefront MSan candidate that takes m1");
    }
    expect_setting("BUSTER_VECTOR_ITEM", "m1", "the wavefront MSan item");
    expect_setting("BUSTER_SHARD", "1", "the wavefront MSan item shard");
    expect_setting("BUSTER_VECTOR_SHARDS", "1", "the wavefront MSan item shards");
    expect_setting("BUSTER_VECTOR_BUILDER", "0", "the wavefront MSan item builder");
    expect_setting("BUSTER_DRAW_CONFIGURATION", "memory", "the wavefront MSan item's configuration");
    if (!file_contains(log_path, "Vector item m1: memory, shard 1 of 1"))
    {
        fail("the wavefront MSan item's line");
    }
    if (fixture_take("1", "12", "qualified") != 0)
    {
        fail("the wavefront TSan candidate that takes t1");
    }
    expect_setting("BUSTER_VECTOR_ITEM", "t1", "the wavefront TSan item");
    expect_setting("BUSTER_DRAW_CONFIGURATION", "thread", "the wavefront TSan item's configuration");
    if (!file_contains(log_path, "Vector item t1: thread, shard 1 of 1"))
    {
        fail("the wavefront TSan item's line");
    }
    set_value("BUSTER_DRAW_CONFIGURATIONS", "wavefront address");
    if (draw_command(NULL, "assign 1 3 4") == 0)
    {
        fail("an unknown wavefront configuration list was accepted");
    }
    unset_value("BUSTER_DRAW_CONFIGURATIONS");
    unset_value("BUSTER_DRAW_ROW");
    pass();
}

static void test_regressions_draw(void)
{
    set_value("BUSTER_DRAW_ROW", "regressions");
    set_value("GITHUB_RUN_ATTEMPT", "1");
    set_value("BUSTER_VECTOR_CONFIGURATIONS", "none");
    const char* probes[] = {
        "regressions-1-probe-1-1-yes", "regressions-1-probe-1-2-no", "regressions-1-probe-1-4-yes",
        "regressions-1-probe-1-7-yes", "regressions-1-probe-1-9-yes", "fuzz-1-probe-1-3-yes"
    };
    set_artifacts(6, probes);
    set_jobs(1, 0, NULL);
    reset_output();
    if (draw_command(NULL, "assign 1 9 4") != 0)
    {
        fail("the regressions' collector");
    }
    expect_output("name", "regressions-1-assign-1-r1x1-r2x4-r3x7", "the regressions' three items");
    expect_output("count", "0", "the regressions' first draw count");
    if (draw_command(NULL, "assign 1 8 4") == 0)
    {
        fail("a first draw of the regressions' three items with 8 candidates");
    }
    expect_log_contains("at least 3 per item (r1 r2 r3)", "the regressions' refused draw unexplained");
    const char* assign_names[] = { "regressions-1-assign-1-r1x1-r2x4-r3x7" };
    set_artifacts(1, assign_names);
    if (fixture_take("1", "4", "qualified") != 0)
    {
        fail("a regressions candidate that takes its item");
    }
    expect_setting("BUSTER_VECTOR_ITEM", "r2", "a regressions item");
    expect_setting("BUSTER_SHARD", "2", "a regressions item shard");
    expect_setting("BUSTER_VECTOR_SHARDS", "3", "a regressions item shards");
    expect_setting("BUSTER_VECTOR_BUILDER", "0", "a regressions item builder");
    expect_setting("BUSTER_DRAW_CONFIGURATION", "regressions", "a regressions item configuration");
    if (!file_contains(log_path, "Vector item r2: regressions, shard 2 of 3"))
    {
        fail("a regressions item's line");
    }
    unset_value("BUSTER_DRAW_ROW");
    pass();
}


static int probe_run_env(const char* environment)
{
    reset_output();
    reset_environment_file();
    return draw_command(environment, "probe 2 5");
}

static void expect_record_field(const char* key, const char* expected, const char* message)
{
    char* value = record_field(key);
    expect_string(value, expected, message);
    free(value);
}

static void expect_speed_class(const char* expected, const char* message)
{
    char* speed = output_value("speed");
    char* dash = strchr(speed, '-');
    if (dash != NULL)
    {
        *dash = 0;
    }
    expect_string(speed, expected, message);
    free(speed);
}

static const char fake_timeout[] =
    "#!/usr/bin/env bash\n"
    "set -euo pipefail\n"
    "[ \"$#\" -eq 4 ] && [ \"$1\" = --kill-after=1s ] && [ \"$2\" = 3s ] && [ \"$4\" = --speed ] || exit 99\n"
    "exit 124\n";

static int stub_probe_run(const char* probe_body, const char* speed_body)
{
    set_value("FIXTURE_PROBE", probe_body);
    if (speed_body != NULL)
    {
        set_value("FIXTURE_SPEED", speed_body);
    }
    else
    {
        unset_value("FIXTURE_SPEED");
    }
    return probe_run_env(NULL);
}

static void test_probe(void)
{
    char cpuinfo[PATH_MAX];
    snprintf(cpuinfo, sizeof(cpuinfo), "%s/cpuinfo", work);
    write_text(cpuinfo, "processor\t: 0\nmodel name\t: Fixture CPU 9000\nmodel name\t: Fixture CPU 9001\n");
    set_value("VECTOR_DRAW_CPUINFO", cpuinfo);
    set_value("GITHUB_RUN_ATTEMPT", "2");
    set_value("BUSTER_VECTOR_CONFIGURATIONS", "none");
    unset_value("BUSTER_DRAW_ROW");
    if (probe_run_env(NULL) != 0)
    {
        fail("the probe");
    }
    char* answer = output_value("verdict");
    if (strcmp(answer, "qualified") != 0 && strcmp(answer, "unqualified") != 0)
    {
        fail("the probe's verdict: %s", answer);
    }
    char* probe_value = record_field("probe");
    char* first_word = strdup(probe_value);
    char* space = strchr(first_word, ' ');
    if (space != NULL)
    {
        *space = 0;
    }
    expect_string(first_word, answer, "the record's verdict isn't the output's");
    free(first_word);
    char features_path[PATH_MAX];
    char installed_path[PATH_MAX];
    char record_path[PATH_MAX];
    snprintf(features_path, sizeof(features_path), "%s/vector-draw/features", getenv("RUNNER_TEMP"));
    snprintf(installed_path, sizeof(installed_path), "%s/installed-features", work);
    snprintf(record_path, sizeof(record_path), "%s/vector-draw/record", getenv("RUNNER_TEMP"));
    if (strcmp(answer, "qualified") == 0 && !file_has_line(record_path, "missing\tnone"))
    {
        fail("a qualified CPU that misses a feature");
    }
    if (!file_has_line(record_path, "level\t2") || !file_has_line(record_path, "candidate\t5"))
    {
        fail("the probe's draw and candidate");
    }
    if (!file_has_line(record_path, "cpu\tFixture CPU 9000") || file_contains(record_path, "Fixture CPU 9001"))
    {
        fail("the probe's CPU, the first model name");
    }
    char* speed = output_value("speed");
    expect_speed_class("3", "an unranked CPU's speed class");
    char* speed_line = NULL;
    if (asprintf(&speed_line, "speed\t%s", speed) < 0)
    {
        fail("out of memory");
    }
    if (!file_has_line(record_path, speed_line))
    {
        fail("the probe's speed line");
    }
    free(speed_line);
    free(speed);
    free(probe_value);
    const char* models[] = {
        "AMD EPYC 9V45 96-Core Processor|1",
        "Intel(R) Xeon(R) 6973P-C|2",
        "AMD EPYC 9V74 80-Core Processor|2",
        "INTEL(R) XEON(R) PLATINUM 8573C|3"
    };
    for (int i = 0; i < 4; i += 1)
    {
        char* copy = strdup(models[i]);
        char* bar = strchr(copy, '|');
        *bar = 0;
        const char* expected_class = bar + 1;
        char text[512];
        snprintf(text, sizeof(text), "processor\t: 0\nmodel name\t: %s\n", copy);
        write_text(cpuinfo, text);
        if (probe_run_env(NULL) != 0)
        {
            fail("the probe on a %s", copy);
        }
        expect_speed_class(expected_class, "the probe's speed class");
        free(copy);
    }
    write_text(cpuinfo, "processor\t: 0\nmodel name\t: Fixture CPU 9000\nmodel name\t: Fixture CPU 9001\n");
    if (probe_run_env(NULL) != 0)
    {
        fail("the restored probe");
    }
    free(answer);
    answer = output_value("verdict");
    expect_output("prefix", "vector-O3-2", "a row's probe names its attempt's records");
    expect_output("product", "vector-product-O3-2", "a row's probe names its product");
    char* probe_binary = setting_value("BUSTER_VECTOR_PROBE");
    if (access(probe_binary, X_OK) != 0)
    {
        fail("the probe a product install runs again");
    }
    if (strcmp(answer, "qualified") == 0 && !file_has_line(features_path, "avx512vbmi2\tyes"))
    {
        fail("a qualified probe's answers");
    }
    char rest_probe[PATH_MAX];
    snprintf(rest_probe, sizeof(rest_probe), "%s/vector-rest/probe.tsv", getenv("RUNNER_TEMP"));
    struct stat info;
    if (stat(rest_probe, &info) == 0)
    {
        fail("the probe keeps a REST ledger");
    }
    if (strcmp(answer, "qualified") == 0)
    {
        if (run("'%s' > '%s'", probe_binary, installed_path) != 0)
        {
            fail("the product install ISA recheck");
        }
        if (!files_equal(features_path, installed_path))
        {
            fail("timing changed the product identity features");
        }
        if (file_has_line_starting(installed_path, "speed"))
        {
            fail("the product install probe runs timing");
        }
    }
    free(probe_binary);
    set_value("BUSTER_DRAW_ROW", "fuzz");
    if (probe_run_env(NULL) != 0)
    {
        fail("a job's probe");
    }
    expect_output("prefix", "fuzz-2", "a job's probe names its own records");
    set_value("BUSTER_DRAW_ROW", "x86-64");
    if (probe_run_env(NULL) == 0)
    {
        fail("a job the table has none of");
    }
    unset_value("BUSTER_DRAW_ROW");
    free(answer);
    pass();
    char stub_dir[PATH_MAX];
    char stub_cc[PATH_MAX];
    char stub_timeout[PATH_MAX];
    snprintf(stub_dir, sizeof(stub_dir), "%s/stub-cc", work);
    make_dirs(stub_dir);
    snprintf(stub_cc, sizeof(stub_cc), "%s/cc", stub_dir);
    snprintf(stub_timeout, sizeof(stub_timeout), "%s/timeout", stub_dir);
    if (!write_executable(stub_cc, fake_cc))
    {
        fail("cannot write stub cc");
    }
    const char* old_path = getenv("PATH");
    char stub_path[PATH_MAX * 2];
    snprintf(stub_path, sizeof(stub_path), "%s:%s", stub_dir, old_path != NULL ? old_path : "/usr/bin:/bin");
    set_value("PATH", stub_path);
    const char* valid_probe = "printf 'x86-64-v4\\tyes\\navx512f\\tyes\\n'";
    if (stub_probe_run(valid_probe, NULL) != 0)
    {
        fail("a stub probe that qualifies");
    }
    expect_output("verdict", "qualified", "a CPU with every feature qualifies");
    expect_record_field("probe", "qualified", "a CPU with every feature qualifies in the record");
    expect_record_field("missing", "none", "a CPU with every feature qualifies without missing features");
    expect_output("speed", "3", "a failed timer changes a qualified CPU");
    expect_record_field("speed_ns", "unknown", "a failed timer's record speed");
    const char* measured_speed =
        "printf 'speed_sample_1_ns\\t110\\nspeed_sample_2_ns\\t100\\nspeed_sample_3_ns\\t120\\nspeed_rounds\\t16777216\\nspeed_checksum\\t42\\nspeed_ns\\t110\\n'";
    if (stub_probe_run(valid_probe, measured_speed) != 0)
    {
        fail("a measured stub probe");
    }
    expect_output("speed", "3-t110", "a measured stub probe's speed");
    expect_record_field("speed_ns", "110", "a measured stub probe's median");
    expect_record_field("speed_sample_3_ns", "120", "a measured stub probe's sample");
    const char* malformed[] = {
        "", "0", "-1", "+1", "001", "1.5", "nan", " 100", "100 ", "100\t1", "2000000001", "999999999999999999999999"
    };
    for (size_t i = 0; i < sizeof(malformed) / sizeof(malformed[0]); i += 1)
    {
        char* speed_text = NULL;
        if (asprintf(&speed_text, "printf 'speed_ns\\t%s\\n'", malformed[i]) < 0)
        {
            fail("out of memory");
        }
        if (stub_probe_run(valid_probe, speed_text) != 0)
        {
            fail("a probe with an invalid measurement");
        }
        free(speed_text);
        expect_output("verdict", "qualified", "a malformed measurement lost qualification");
        expect_output("speed", "3", "a malformed measurement was used");
        expect_record_field("speed_ns", "unknown", "a malformed measurement's record speed");
    }
    if (stub_probe_run(valid_probe, "printf 'speed_ns\\t110\\nspeed_ns\\t110\\n'") != 0)
    {
        fail("a probe with duplicate medians");
    }
    expect_output("speed", "3", "duplicate medians were accepted");
    expect_record_field("speed_ns", "unknown", "duplicate medians were recorded as known");
    if (stub_probe_run(valid_probe, "printf 'speed_ns\\t110\\n'; exit 2") != 0)
    {
        fail("a failed measured probe");
    }
    expect_output("verdict", "qualified", "a failing measured probe lost qualification");
    expect_output("speed", "3", "a failing measured probe supplied a time");
    expect_record_field("speed_status", "2", "a failing measured probe's status");
    if (!write_executable(stub_timeout, fake_timeout))
    {
        fail("cannot write timeout stub");
    }
    if (stub_probe_run(valid_probe, NULL) != 0)
    {
        fail("a timed-out measured probe");
    }
    expect_output("verdict", "qualified", "a timeout changed qualification");
    expect_output("speed", "3", "a timeout supplied a time");
    expect_record_field("speed_status", "124", "a timeout's status");
    (void)unlink(stub_timeout);
    if (stub_probe_run("printf 'x86-64-v4\\tyes\\navx512vbmi\\tno\\nxsave\\tno\\n'; exit 1", NULL) != 0)
    {
        fail("a stub probe that finds features missing");
    }
    expect_output("verdict", "unqualified", "a CPU whose OS masks features");
    expect_record_field("probe", "unqualified (status 1)", "a CPU whose OS masks features in the record");
    expect_record_field("missing", "avx512vbmi xsave", "a CPU whose OS masks missing features");
    expect_record_field("speed_status", "skipped", "timing ran on an unqualified CPU");
    if (stub_probe_run("kill -ILL $$", NULL) != 0)
    {
        fail("a stub probe that stops");
    }
    expect_output("verdict", "unqualified", "a CPU that can't run the probe");
    expect_record_field("probe", "unqualified (status 132)", "a CPU that can't run the probe's status");
    expect_record_field("missing", "unknown: the probe stopped", "a CPU that can't run the probe's missing features");
    unset_value("VECTOR_DRAW_CPUINFO");
    set_value("PATH", old_path != NULL ? old_path : "/usr/bin:/bin");
    pass();
}


static int fixture_settle(void)
{
    reset_calls();
    return draw_command(NULL, "settle");
}

static void test_settle(void)
{
    set_value("GITHUB_RUN_ATTEMPT", "1");
    set_value("BUSTER_VECTOR_CONFIGURATIONS", "none");
    unset_value("BUSTER_DRAW_ROW");
    char product_name[256];
    snprintf(product_name, sizeof(product_name), "vector-product-O3-1-none-%s", sha_one);
    const char* complete[] = {
        "vector-O3-1-probe-1-3-yes", "vector-O3-1-probe-1-4-no", "vector-O3-1-assign-1-n1x3",
        "vector-O3-1-rest-collect-1", "vector-O3-1-assign-2", "vector-O3-1-rest-collect-2",
        "vector-O3-1-draw-1-3", "vector-O3-1-rest-draw-1-3", "vector-O3-1-draw-1-4",
        "vector-O3-1-rest-draw-1-4", "vector-O3-1-evidence-n1", product_name
    };
    set_artifacts(12, complete);
    char settle_ledger[PATH_MAX];
    snprintf(settle_ledger, sizeof(settle_ledger), "%s/vector-rest/settle.tsv", getenv("RUNNER_TEMP"));
    (void)unlink(settle_ledger);
    if (fixture_settle() != 0)
    {
        fail("a complete listing");
    }
    struct stat info;
    if (artifact_calls() != 1 || rest_calls() != 0 || stat(settle_ledger, &info) == 0)
    {
        fail("a complete listing waits, asks REST or keeps a ledger");
    }
    pass();
    const char* late_values[] = {
        "vector-O3-1-rest-draw-1-3",
        "vector-O3-1-rest-collect-2",
        "vector-O3-1-rest-draw-1-4 vector-O3-1-rest-collect-1"
    };
    for (int i = 0; i < 3; i += 1)
    {
        set_value("FIXTURE_LATE", late_values[i]);
        set_value("FIXTURE_LATE_LISTINGS", "2");
        if (fixture_settle() != 0)
        {
            fail("a listing that names %s late", late_values[i]);
        }
        if (artifact_calls() != 3 || !file_contains(log_path, "requires after ") || !file_contains(log_path, "(3 listings)"))
        {
            fail("the wait for %s", late_values[i]);
        }
    }
    unset_value("FIXTURE_LATE");
    unset_value("FIXTURE_LATE_LISTINGS");
    set_value("FIXTURE_ARTIFACT_FAILURES", "2");
    if (fixture_settle() != 0 || artifact_calls() != 3)
    {
        fail("a wait through failed listings");
    }
    unset_value("FIXTURE_ARTIFACT_FAILURES");
    pass();
    set_value("FIXTURE_LATE", "vector-O3-1-rest-draw-1-3");
    set_value("FIXTURE_LATE_LISTINGS", "1000000");
    set_value("VECTOR_DRAW_SERVED_LIMIT", "1");
    if (fixture_settle() != 0)
    {
        fail("a wait past its limit fails");
    }
    expect_log_contains("::warning title=Vector draw::after ", "a missing ledger past the limit has no warning");
    expect_log_contains("the run's listing still lacks vector-O3-1-rest-draw-1-3; the verdict", "a missing ledger past the limit unnamed");
    unset_value("FIXTURE_LATE");
    unset_value("FIXTURE_LATE_LISTINGS");
    set_value("FIXTURE_ARTIFACT_FAIL", "1");
    if (fixture_settle() != 0)
    {
        fail("a wait without a listing fails");
    }
    expect_log_contains("::warning title=Vector draw::no listing of the run's artifacts succeeded", "a wait without a listing unexplained");
    unset_value("FIXTURE_ARTIFACT_FAIL");
    set_value("VECTOR_DRAW_SERVED_LIMIT", "2");
    pass();
    const char* plus_others[] = {
        "vector-O3-1-probe-1-3-yes", "vector-O3-1-probe-1-4-no", "vector-O3-1-assign-1-n1x3",
        "vector-O3-1-rest-collect-1", "vector-O3-1-assign-2", "vector-O3-1-rest-collect-2",
        "vector-O3-1-draw-1-3", "vector-O3-1-rest-draw-1-3", "vector-O3-1-draw-1-4",
        "vector-O3-1-rest-draw-1-4", "vector-O3-1-evidence-n1", product_name,
        "native-O3-1-draw-1-5", "native-O3-1-assign-1-n1x5", "fuzz-1-draw-1-1"
    };
    set_artifacts(15, plus_others);
    if (fixture_settle() != 0 || artifact_calls() != 1)
    {
        fail("another row's record waited for");
    }
    const char* plus_rerun[] = {
        "vector-O3-1-probe-1-3-yes", "vector-O3-1-probe-1-4-no", "vector-O3-1-assign-1-n1x3",
        "vector-O3-1-rest-collect-1", "vector-O3-1-assign-2", "vector-O3-1-rest-collect-2",
        "vector-O3-1-draw-1-3", "vector-O3-1-rest-draw-1-3", "vector-O3-1-draw-1-4",
        "vector-O3-1-rest-draw-1-4", "vector-O3-1-evidence-n1", product_name,
        "vector-O3-1-draw-1-7", "vector-O3-2-draw-2-6", "vector-O3-2-rest-draw-2-6"
    };
    set_artifacts(15, plus_rerun);
    set_value("GITHUB_RUN_ATTEMPT", "2");
    if (fixture_settle() != 0 || artifact_calls() != 1)
    {
        fail("a rerun waited for an earlier attempt's ledgers");
    }
    set_value("FIXTURE_LATE", "vector-O3-2-rest-draw-2-6");
    set_value("FIXTURE_LATE_LISTINGS", "1");
    if (fixture_settle() != 0 || artifact_calls() != 2)
    {
        fail("a rerun's own ledger not waited for");
    }
    unset_value("FIXTURE_LATE");
    unset_value("FIXTURE_LATE_LISTINGS");
    if (draw_command(NULL, "settle extra") == 0)
    {
        fail("settle with an argument");
    }
    pass();
    char** fuzz_names = calloc(64, sizeof(char*));
    if (fuzz_names == NULL)
    {
        fail("out of memory");
    }
    fuzz_names[0] = strdup("fuzz-1-assign-1-fl1x1-fw1x3");
    fuzz_names[1] = strdup("fuzz-1-rest-collect-1");
    fuzz_names[2] = strdup("fuzz-1-evidence-fl1");
    fuzz_names[3] = strdup("fuzz-1-evidence-fw1");
    int count = 4;
    for (int candidate = 1; candidate <= 9; candidate += 1)
    {
        char* draw_name = NULL;
        char* rest_name = NULL;
        char* probe_name = NULL;
        if (asprintf(&draw_name, "fuzz-1-draw-1-%d", candidate) < 0 ||
            asprintf(&rest_name, "fuzz-1-rest-draw-1-%d", candidate) < 0 ||
            asprintf(&probe_name, "fuzz-1-probe-1-%d-%s", candidate, candidate % 2 == 1 ? "yes" : "no") < 0)
        {
            fail("out of memory");
        }
        fuzz_names[count++] = draw_name;
        fuzz_names[count++] = rest_name;
        fuzz_names[count++] = probe_name;
    }
    set_value("BUSTER_DRAW_ROW", "fuzz");
    set_value("GITHUB_RUN_ATTEMPT", "1");
    set_artifacts(count, (const char* const*)fuzz_names);
    set_value("FIXTURE_LATE", "fuzz-1-rest-draw-1-1");
    set_value("FIXTURE_LATE_LISTINGS", "1");
    if (fixture_settle() != 0 || artifact_calls() != 2)
    {
        fail("the fuzz row's late ledger");
    }
    if (!file_contains(log_path, "requires after ") || !file_contains(log_path, "(2 listings)"))
    {
        fail("the fuzz row's wait unreported");
    }
    unset_value("FIXTURE_LATE");
    unset_value("FIXTURE_LATE_LISTINGS");
    unset_value("BUSTER_DRAW_ROW");
    for (int i = 0; i < count; i += 1)
    {
        free(fuzz_names[i]);
    }
    free(fuzz_names);
    pass();
}


int main(void)
{
    setup();
    test_collector();
    test_candidates();
    test_products();
    test_verdict_basic();
    test_verdict_evidence();
    test_verdict_snapshots();
    test_native();
    test_job_draws();
    test_wavefront_draw();
    test_regressions_draw();
    test_probe();
    test_settle();
    printf("vector-draw fixture: %u checks passed\n", checks);
    return 0;
}
