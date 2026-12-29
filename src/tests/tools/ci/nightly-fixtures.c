// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Network-free tests of main's nightly measurements (#1207): src/buster/tools/ci/nightly.c's self-test, optimized and
// with ASan/UBSan, and src/buster/tools/ci/nightly-worker.c's glue against a fake `gh` and a local Git history with
// merges.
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

static char root[PATH_MAX];
static char work[PATH_MAX];
static char fixtures[PATH_MAX];
static char fixtures_main[PATH_MAX];
static char history[PATH_MAX];
static char remote_path[PATH_MAX];
static char worker_bin[PATH_MAX];
static char nightly_bin[PATH_MAX];
static char nightly_sanitize[PATH_MAX];
static char output_path[PATH_MAX];
static char summary_path[PATH_MAX];
static char evidence_work[PATH_MAX];
static char evidence_log[PATH_MAX];
static char env_vars[32768];
static char epoch_hash[64];
static char merge_hash[64];
static char docs_hash[64];
static char head_hash[64];
static char inside_hash[64];
static char tree_hash[64];
static char later_hash[64];
static char repository_name[256];
static int evidence_counter;
static int sanitizer_status;

static void fail(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    fputs("src/tests/tools/ci/nightly-worker.c: ", stderr);
    vfprintf(stderr, format, arguments);
    fputc('\n', stderr);
    va_end(arguments);
    exit(1);
}

static void format_text(char* out, size_t capacity, const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    int length = vsnprintf(out, capacity, format, arguments);
    va_end(arguments);
    if (length < 0 || (size_t)length >= capacity)
    {
        fail("formatted text too long");
    }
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

static bool nonempty_file(const char* path)
{
    struct stat info;
    return stat(path, &info) == 0 && info.st_size > 0;
}

static void remove_file(const char* path)
{
    if (unlink(path) != 0 && errno != ENOENT)
    {
        fail("cannot remove %s", path);
    }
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

static char* shell_quote(const char* value)
{
    size_t length = strlen(value);
    char* result = malloc(length * 4 + 3);
    size_t offset = 0;
    if (result == NULL)
    {
        fail("out of memory");
    }
    result[offset++] = '\'';
    for (size_t i = 0; i < length; i += 1)
    {
        if (value[i] == '\'')
        {
            memcpy(result + offset, "'\\''", 4);
            offset += 4;
        }
        else
        {
            result[offset++] = value[i];
        }
    }
    result[offset++] = '\'';
    result[offset] = 0;
    return result;
}

static void env_clear(void)
{
    env_vars[0] = 0;
}

static void env_add(const char* name, const char* value)
{
    char* quoted = shell_quote(value != NULL ? value : "");
    size_t used = strlen(env_vars);
    format_text(env_vars + used, sizeof(env_vars) - used, "%s=%s ", name, quoted);
    free(quoted);
}

static int run_env(const char* directory, const char* command)
{
    int result;
    if (directory != NULL && directory[0] != 0)
    {
        result = run("cd '%s' && %s%s", directory, env_vars, command);
    }
    else
    {
        result = run("%s%s", env_vars, command);
    }
    return result;
}

static char* format_alloc(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    int length = vsnprintf(NULL, 0, format, arguments);
    va_end(arguments);
    char* result = NULL;
    if (length >= 0)
    {
        result = malloc((size_t)length + 1);
        if (result != NULL)
        {
            va_list copy;
            va_start(copy, format);
            (void)vsnprintf(result, (size_t)length + 1, format, copy);
            va_end(copy);
        }
    }
    return result;
}

static void expect_line(const char* path, const char* wanted, const char* message)
{
    char* data = slurp(path);
    bool found = false;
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
            if (strcmp(at, wanted) == 0)
            {
                found = true;
                break;
            }
            if (newline == NULL)
            {
                break;
            }
            at = newline + 1;
        }
    }
    if (!found)
    {
        fail("%s: expected line '%s'\n%s", message, wanted, data != NULL ? data : "");
    }
    free(data);
}

static size_t regex_count_lines(const char* path, const char* pattern)
{
    regex_t expression;
    if (regcomp(&expression, pattern, REG_EXTENDED | REG_NEWLINE) != 0)
    {
        fail("invalid regex: %s", pattern);
    }
    char* data = slurp(path);
    size_t count = 0;
    if (data != NULL)
    {
        char* at = data;
        while (*at != 0)
        {
            char* newline = strchr(at, '\n');
            size_t length = newline != NULL ? (size_t)(newline - at) : strlen(at);
            char saved = newline != NULL ? '\0' : '\0';
            if (newline != NULL)
            {
                *newline = 0;
            }
            if (regexec(&expression, at, 0, NULL, 0) == 0)
            {
                count += 1;
            }
            (void)saved;
            if (newline == NULL)
            {
                break;
            }
            *newline = '\n';
            at = newline + 1;
            (void)length;
        }
    }
    free(data);
    regfree(&expression);
    return count;
}

static void expect_match(const char* path, const char* pattern, const char* message)
{
    if (regex_count_lines(path, pattern) == 0)
    {
        char* data = slurp(path);
        fail("%s: %s\n%s", message, pattern, data != NULL ? data : "");
    }
}

static void expect_no_match(const char* path, const char* pattern, const char* message)
{
    if (regex_count_lines(path, pattern) != 0)
    {
        char* data = slurp(path);
        fail("%s: %s\n%s", message, pattern, data != NULL ? data : "");
    }
}

static void expect_count(const char* path, const char* pattern, size_t expected, const char* message)
{
    size_t actual = regex_count_lines(path, pattern);
    if (actual != expected)
    {
        char* data = slurp(path);
        fail("%s: count %zu != %zu for %s\n%s", message, actual, expected, pattern, data != NULL ? data : "");
    }
}

static size_t count_nonempty_lines(const char* path)
{
    char* data = slurp(path);
    size_t count = 0;
    if (data != NULL)
    {
        char* at = data;
        while (*at != 0)
        {
            char* newline = strchr(at, '\n');
            size_t length = newline != NULL ? (size_t)(newline - at) : strlen(at);
            if (length > 0)
            {
                count += 1;
            }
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

static void jobs_response(const char* input, const char* run_id, const char* output)
{
    if (run("jq --argjson run %s '.total_count = (.jobs | length) | .jobs |= (to_entries | map(.value + {id: (.key + 1), run_id: $run}))' '%s' > '%s'",
            run_id, input, output) != 0)
    {
        fail("jobs_response failed");
    }
}

static char* madrid(const char* when)
{
    char* result = capture("TZ='Europe/Madrid' date -d '%s' +%%s", when);
    if (result == NULL)
    {
        fail("cannot compute Madrid time");
    }
    return result;
}

static void git_at(const char* when, const char* arguments)
{
    if (run("GIT_AUTHOR_DATE='@%s +0000' GIT_COMMITTER_DATE='@%s +0000' git -C '%s' -c user.name=t -c user.email=t@example.com %s",
            when, when, history, arguments) != 0)
    {
        fail("git command failed: %s", arguments);
    }
}

static void tool_checks(const char* binary)
{
    if (run("'%s' --self-test", binary) != 0 ||
        run("'%s' worker-window < src/buster/tools/ci/nightly.c > '%s-worker-current.tsv'", binary, binary) != 0)
    {
        fail("nightly self-test or window reader failed");
    }
    char current[PATH_MAX];
    char unknown_input[PATH_MAX];
    char unknown_output[PATH_MAX];
    format_text(current, sizeof(current), "%s-worker-current.tsv", binary);
    format_text(unknown_input, sizeof(unknown_input), "%s-worker-unknown.tsv", binary);
    format_text(unknown_output, sizeof(unknown_output), "%s-worker-unknown.tsv", binary);
    expect_line(current, "worker-window\t2\t8", "the source reader recognizes the actual current worker");
    expect_line(current, "worker-probes\t1", "and that it measures probes (#4428)");
    expect_line(current, "worker-blocks\tmachine,object,backend,wavefront", "and its campaign's blocks (#5838)");
    if (run("printf 'unknown historical source\\n' | '%s' worker-window > '%s'", binary, unknown_output) != 0)
    {
        fail("historical window reader failed");
    }
    expect_line(unknown_output, "worker-window\t-\t-", "unrecognized historical source stays unknown");
    expect_line(unknown_output, "worker-probes\t0", "and measures no probes");
    expect_line(unknown_output, "worker-blocks\t-", "and declares no campaign blocks");
    (void)unknown_input;
}

static int evidence_command(const char* directory, bool suppress_stderr)
{
    evidence_counter += 1;
    format_text(evidence_work, sizeof(evidence_work), "%s/evidence-%d", work, evidence_counter);
    truncate_file(output_path);
    char command[PATH_MAX * 4];
    format_text(command, sizeof(command), "BUSTER_SOURCE_ROOT='%s' '%s' evidence '%s' > '%s'%s",
             root, worker_bin, evidence_work, evidence_log, suppress_stderr ? " 2> /dev/null" : "");
    return run_env(directory, command);
}

static const char fake_gh[] =
    "#!/usr/bin/env bash\n"
    "set -euo pipefail\n"
    "printf '%s\\n' \"$*\" >> \"$FIXTURES/calls.log\"\n"
    "printf '%s %s\\n' \"${GH_TOKEN:-none}\" \"$*\" >> \"$FIXTURES/tokens.log\"\n"
    "# An expired branch token: GitHub rejects every call made with it. One without access to the repository: every call,\n"
    "# the repository's own included, is a 404.\n"
    "if [ \"${GH_TOKEN:-}\" = expired-token ]; then\n"
    "    printf '{\"message\":\"Bad credentials\",\"status\":\"401\"}\\n'\n"
    "    printf 'gh: Bad credentials (HTTP 401)\\n' >&2\n"
    "    exit 1\n"
    "fi\n"
    "if [ \"${GH_TOKEN:-}\" = outsider-token ]; then\n"
    "    printf '{\"message\":\"Not Found\",\"status\":\"404\"}\\n'\n"
    "    printf 'gh: Not Found (HTTP 404)\\n' >&2\n"
    "    exit 1\n"
    "fi\n"
    "if [ \"$1\" = workflow ]; then\n"
    "    exit 0\n"
    "fi\n"
    "[ \"$1\" = api ]\n"
    "shift\n"
    "method=GET jq_filter='' endpoint='' fields=''\n"
    "while [ \"$#\" -gt 0 ]; do\n"
    "    case \"$1\" in\n"
    "        --paginate) shift ;;\n"
    "        -X) method=$2; shift 2 ;;\n"
    "        -f) fields=\"$fields $2\"; shift 2 ;;\n"
    "        --jq) jq_filter=$2; shift 2 ;;\n"
    "        *) endpoint=$1; shift ;;\n"
    "    esac\n"
    "done\n"
    "answer()\n"
    "{\n"
    "    if [ -n \"$jq_filter\" ]; then\n"
    "        jq -r \"$jq_filter\" \"$1\"\n"
    "    else\n"
    "        cat \"$1\"\n"
    "    fi\n"
    "}\n"
    "fixture=''\n"
    "empty=''\n"
    "case \"$method $endpoint\" in\n"
    "    \"GET repos/buster14a/buster/actions/workflows/9700x.yml/runs?event=\"*)\n"
    "        event=${endpoint#*event=}; fixture=\"$FIXTURES/runs-${event%%&*}.json\"; empty='{\"workflow_runs\":[]}' ;;\n"
    "    \"GET repos/buster14a/buster/actions/workflows/9700x.yml/runs?head_sha=\"*)\n"
    "        sha=${endpoint#*head_sha=}; fixture=\"$FIXTURES/runs-head-${sha%%&*}.json\"; empty='{\"workflow_runs\":[]}' ;;\n"
    "    \"GET repos/buster14a/buster/actions/workflows/nightly-backfill.yml/runs\"*)\n"
    "        fixture=\"$FIXTURES/coordinator-runs.json\"; empty='{\"workflow_runs\":[]}' ;;\n"
    "    \"GET repos/buster14a/buster/actions/runs/\"*/jobs*)\n"
    "        run=${endpoint#repos/buster14a/buster/actions/runs/}; fixture=\"$FIXTURES/jobs-${run%%/*}.json\"; empty='{\"total_count\":0,\"jobs\":[]}' ;;\n"
    "    \"GET repos/buster14a/buster/actions/runs/\"*/artifacts*)\n"
    "        run=${endpoint#repos/buster14a/buster/actions/runs/}; fixture=\"$FIXTURES/artifacts-${run%%/*}.json\"; empty='{\"artifacts\":[]}' ;;\n"
    "    \"GET repos/buster14a/buster/actions/runs/\"[0-9]*)\n"
    "        run=${endpoint##*/}; fixture=\"$FIXTURES/run-$run.json\" ;;\n"
    "    \"GET repos/buster14a/buster/actions/artifacts/\"*/zip)\n"
    "        id=${endpoint#repos/buster14a/buster/actions/artifacts/}; fixture=\"$FIXTURES/artifact-${id%%/*}.zip\" ;;\n"
    "    \"GET repos/buster14a/buster/commits/\"*/pulls)\n"
    "        sha=${endpoint#repos/buster14a/buster/commits/}; fixture=\"$FIXTURES/pulls-${sha%%/*}.json\"; empty='[]' ;;\n"
    "    \"GET repos/buster14a/buster/git/matching-refs/heads/nightly/\")\n"
    "        fixture=\"$FIXTURES/refs.json\"; empty='[]' ;;\n"
    "    \"GET repos/buster14a/buster/git/ref/heads/nightly/\"*)\n"
    "        fixture=\"$FIXTURES/ref-${endpoint##*/}.json\" ;;\n"
    "    \"POST repos/buster14a/buster/git/refs\")\n"
    "        # $FIXTURES/refuse-SHA: the workflow token may not create that commit's branch, as GitHub refused some on\n"
    "        # 2026-11-05.\n"
    "        sha=${fields##* sha=}\n"
    "        if [ -f \"$FIXTURES/refuse-${sha%% *}\" ] && [ \"${GH_TOKEN:-}\" != branch-token ]; then\n"
    "            printf '{\"message\":\"Resource not accessible by integration\",\"status\":\"403\"}\\n'\n"
    "            printf 'gh: Resource not accessible by integration (HTTP 403)\\n' >&2\n"
    "            exit 1\n"
    "        fi\n"
    "        # $FIXTURES/flaky-SHA: one transient failure, then success.\n"
    "        if [ -f \"$FIXTURES/flaky-${sha%% *}\" ]; then\n"
    "            rm -f \"$FIXTURES/flaky-${sha%% *}\"\n"
    "            printf '{\"message\":\"Server Error\",\"status\":\"502\"}\\n'\n"
    "            printf 'gh: Server Error (HTTP 502)\\n' >&2\n"
    "            exit 1\n"
    "        fi\n"
    "        printf '{}\\n'; exit 0 ;;\n"
    "    \"GET repos/buster14a/buster\")\n"
    "        printf '{\"id\":1421805693}\\n' > \"$FIXTURES/repository.json\"\n"
    "        answer \"$FIXTURES/repository.json\"; exit 0 ;;\n"
    "    \"DELETE repos/buster14a/buster/git/refs/heads/nightly/\"*)\n"
    "        # $FIXTURES/gone-SHA: someone else deleted that branch first.\n"
    "        if [ -f \"$FIXTURES/gone-${endpoint##*/}\" ]; then\n"
    "            printf '{\"message\":\"Not Found\",\"status\":\"404\"}\\n'\n"
    "            printf 'gh: Not Found (HTTP 404)\\n' >&2\n"
    "            exit 1\n"
    "        fi\n"
    "        printf '{}\\n'; exit 0 ;;\n"
    "    \"POST repos/buster14a/buster/actions/runs/\"*/cancel)\n"
    "        # $FIXTURES/uncancellable-RUN: GitHub refuses that run's cancel.\n"
    "        run=${endpoint#repos/buster14a/buster/actions/runs/}\n"
    "        if [ -f \"$FIXTURES/uncancellable-${run%%/*}\" ]; then\n"
    "            printf '{\"message\":\"Cannot cancel a workflow run that is completed.\",\"status\":\"409\"}\\n'\n"
    "            printf 'gh: Cannot cancel a workflow run that is completed. (HTTP 409)\\n' >&2\n"
    "            exit 1\n"
    "        fi\n"
    "        printf '{}\\n'; exit 0 ;;\n"
    "    \"GET repos/buster14a/buster/git/ref/heads/gh-readonly-queue/main/\"*)\n"
    "        fixture=\"$FIXTURES/queue-ref-${endpoint##*/}.json\" ;;\n"
    "    \"GET repos/buster14a/buster/compare/\"*)\n"
    "        sha=${endpoint#repos/buster14a/buster/compare/}; fixture=\"$FIXTURES/compare-${sha%%...*}.json\" ;;\n"
    "    *)\n"
    "        printf 'fake gh: unexpected %s %s\\n' \"$method\" \"$endpoint\" >&2; exit 1 ;;\n"
    "esac\n"
    "# A fixture FILE.N answers the endpoint's Nth call instead, and FILE.N.fail makes that call fail.\n"
    "if [ -n \"$fixture\" ]; then\n"
    "    key=$(basename \"$fixture\")\n"
    "    count=$(( $(cat \"$FIXTURES/count-$key\" 2> /dev/null || echo 0) + 1 ))\n"
    "    printf '%s\\n' \"$count\" > \"$FIXTURES/count-$key\"\n"
    "    if [ -f \"$fixture.partial\" ]; then\n"
    "        cat \"$fixture\" # A valid first page, followed by a transport failure.\n"
    "        exit 1\n"
    "    fi\n"
    "    if [ -f \"$fixture.$count.fail\" ]; then\n"
    "        printf '{\"message\":\"Server Error\",\"status\":\"502\"}\\n'\n"
    "        printf 'gh: Server Error (HTTP 502)\\n' >&2\n"
    "        exit 1\n"
    "    elif [ -f \"$fixture.$count\" ]; then\n"
    "        fixture=\"$fixture.$count\"\n"
    "    fi\n"
    "fi\n"
    "if [ -f \"$fixture\" ]; then\n"
    "    answer \"$fixture\"\n"
    "elif [ -n \"$empty\" ]; then\n"
    "    printf '%s\\n' \"$empty\" > \"$FIXTURES/empty.json\"\n"
    "    answer \"$FIXTURES/empty.json\"\n"
    "else\n"
    "    # As gh does, a failed call prints the response's body on standard output too.\n"
    "    printf '{\"message\":\"Not Found\",\"documentation_url\":\"https://docs.github.com/rest\",\"status\":\"404\"}\\n'\n"
    "    printf 'gh: Not Found (HTTP 404)\\n' >&2\n"
    "    exit 1\n"
    "fi\n"
    ;


static void build_full_jobs(const char* path, const char* odd, const char* conclusion)
{
    FILE* file = fopen(path, "wb");
    if (file == NULL)
    {
        fail("cannot write %s", path);
    }
    fputs("{\"jobs\":[", file);
    if (strcmp(odd, "performance") != 0)
    {
        fprintf(file, "{\"name\":\"First-party performance readers\",\"status\":\"completed\",\"conclusion\":\"%s\"},",
                strcmp(odd, "performance-failed") == 0 ? "failure" : "success");
    }
    fputs("{\"name\":\"Tests on Ubuntu 26.04 (vector, none address thread memory, O3) / Tests on Ubuntu 26.04 (Clang 23, ${{ inputs.host_arch }}, ${{ inputs.sanitizer }}, O${{ inputs.optimization }}, shard ${{ matrix.shard }} of ${{ inputs.shards }})\",\"status\":\"completed\",\"conclusion\":\"skipped\"},", file);
    fputs("{\"name\":\"Tests on Ubuntu 26.04 (vector, none address thread memory, O3) / Vector draw 1, candidate 3 (Clang 23, none address thread memory, O3)\",\"status\":\"completed\",\"conclusion\":\"success\"},", file);
    if (strcmp(odd, "vector") != 0)
    {
        fprintf(file, "{\"name\":\"Tests on Ubuntu 26.04 (vector, none address thread memory, O3) / Vector row verdict (Clang 23, none address thread memory, O3)\",\"status\":\"completed\",\"conclusion\":\"%s\"},",
                strcmp(odd, "vector-failed") == 0 ? "failure" : "success");
    }
    fputs("{\"name\":\"libFuzzer (ASan + UBSan + leaks) / Vector draw 1, candidate 5 (fuzz)\",\"status\":\"completed\",\"conclusion\":\"success\"},", file);
    fputs("{\"name\":\"libFuzzer (ASan + UBSan + leaks) / Vector draw 2, candidate ${{ matrix.candidate }} (${{ inputs.row }})\",\"status\":\"completed\",\"conclusion\":\"skipped\"},", file);
    if (strcmp(odd, "fuzz") != 0)
    {
        fputs("{\"name\":\"libFuzzer (ASan + UBSan + leaks) / Vector row verdict (fuzz)\",\"status\":\"completed\",\"conclusion\":\"success\"},", file);
    }
    fputs("{\"name\":\"Wavefront gates / Vector draw 1, candidate 2 (wavefront)\",\"status\":\"completed\",\"conclusion\":\"success\"},", file);
    if (strcmp(odd, "wavefront") != 0)
    {
        fprintf(file, "{\"name\":\"Wavefront gates / Vector row verdict (wavefront)\",\"status\":\"completed\",\"conclusion\":\"%s\"},",
                strcmp(odd, "wavefront-failed") == 0 ? "failure" : "success");
    }
    if (strcmp(odd, "hosts-v3-1") != 0)
    {
        fprintf(file, "{\"name\":\"Other hosts / Linux x86-64 AVX2 (v3-1)\",\"status\":\"completed\",\"conclusion\":\"%s\"},",
                strcmp(odd, "hosts-v3-1-failed") == 0 ? "failure" : "success");
    }
    if (strcmp(odd, "hosts-v3-2") != 0)
    {
        fprintf(file, "{\"name\":\"Other hosts / Linux x86-64 AVX2 (v3-2)\",\"status\":\"completed\",\"conclusion\":\"%s\"},",
                strcmp(odd, "hosts-v3-2-failed") == 0 ? "failure" : "success");
    }
    if (strcmp(odd, "hosts-v3-3") != 0)
    {
        fprintf(file, "{\"name\":\"Other hosts / Linux x86-64 AVX2 (v3-3)\",\"status\":\"completed\",\"conclusion\":\"%s\"},",
                strcmp(odd, "hosts-v3-3-failed") == 0 ? "failure" : "success");
    }
    if (strcmp(odd, "hosts-v3-4") != 0)
    {
        fprintf(file, "{\"name\":\"Other hosts / Linux x86-64 AVX2 (v3-4)\",\"status\":\"completed\",\"conclusion\":\"%s\"},",
                strcmp(odd, "hosts-v3-4-failed") == 0 ? "failure" : "success");
    }
    if (strcmp(odd, "hosts-v3-5") != 0)
    {
        fprintf(file, "{\"name\":\"Other hosts / Linux x86-64 AVX2 (v3-5)\",\"status\":\"completed\",\"conclusion\":\"%s\"},",
                strcmp(odd, "hosts-v3-5-failed") == 0 ? "failure" : "success");
    }
    if (strcmp(odd, "hosts-v3-6") != 0)
    {
        fprintf(file, "{\"name\":\"Other hosts / Linux x86-64 AVX2 (v3-6)\",\"status\":\"completed\",\"conclusion\":\"%s\"},",
                strcmp(odd, "hosts-v3-6-failed") == 0 ? "failure" : "success");
    }
    fputs("{\"name\":\"Native tests and benchmarks on Benchpress (Ryzen 7 9700X)\",\"status\":\"completed\",\"conclusion\":\"skipped\"},", file);
    if (strcmp(odd, "no-auxiliary") == 0)
    {
        fputs("{\"name\":\"Auxiliary (build.yml)\",\"status\":\"completed\",\"conclusion\":\"skipped\"},", file);
    }
    else
    {
        fputs("{\"name\":\"Auxiliary (build.yml) / Fresh, incremental, failed and switched builds (Clang 23, native) / Vector draw 1, candidate 2 (regressions)\",\"status\":\"completed\",\"conclusion\":\"success\"},", file);
        fputs("{\"name\":\"Auxiliary (build.yml) / Fresh, incremental, failed and switched builds (Clang 23, native) / Vector draw 2's assignment (${{ inputs.row }})\",\"status\":\"completed\",\"conclusion\":\"skipped\"},", file);
        fprintf(file, "{\"name\":\"Auxiliary (build.yml) / Fresh, incremental, failed and switched builds (Clang 23, native) / Vector row verdict (regressions)\",\"status\":\"completed\",\"conclusion\":\"%s\"},",
                strcmp(odd, "build-failed") == 0 ? "failure" : "success");
        fputs("{\"name\":\"Auxiliary (build.yml) / build.sh's now() under decimal points other than a period\",\"status\":\"completed\",\"conclusion\":\"success\"},", file);
    }
    fprintf(file, "{\"name\":\"Build and execute on Ryzen 7 9700X\",\"status\":\"in_progress\",\"conclusion\":null}]}\n");
    (void)conclusion;
    if (fclose(file) != 0)
    {
        fail("cannot close %s", path);
    }
}

static char* rev_parse(const char* repo, const char* revision)
{
    char* result = capture("git -C '%s' rev-parse %s", repo, revision);
    if (result == NULL)
    {
        fail("cannot resolve %s", revision);
    }
    result[strcspn(result, "\n")] = 0;
    return result;
}

static void git_init_history(void)
{
    if (run("git init -q --bare '%s' && git -C '%s' config uploadpack.allowFilter true && "
            "git init -q -b main '%s' && mkdir -p '%s/src/buster/tools/ci' '%s/src' '%s/docs'",
            remote_path, remote_path, history, history, history, history) != 0 ||
        !write_file((format_alloc("%s/README.md", history)), "root\n"))
    {
        fail("cannot initialize history");
    }
    if (run("git -C '%s' add -A", history) != 0)
    {
        fail("cannot add root");
    }
    git_at("1793700000", "commit -q -m root");
    char* path = format_alloc("%s/src/buster/tools/ci/nightly.c", history);
    write_file(path, "#define BUSTER_NIGHTLY_WINDOW_START_HOUR 4\n#define BUSTER_NIGHTLY_WINDOW_END_HOUR 7\n");
    free(path);
    run("git -C '%s' add -A", history);
    git_at("1793700100", "commit -q -m epoch");
    char* value = rev_parse(history, "HEAD");
    format_text(epoch_hash, sizeof(epoch_hash), "%s", value);
    free(value);
    run("git -C '%s' checkout -q -b feature", history);
    path = format_alloc("%s/src/a.c", history);
    write_file(path, "one\n");
    free(path);
    run("git -C '%s' add -A", history);
    git_at("1793700200", "commit -q -m inside-1");
    value = rev_parse(history, "HEAD");
    format_text(inside_hash, sizeof(inside_hash), "%s", value);
    free(value);
    path = format_alloc("%s/src/b.c", history);
    write_file(path, "two\n");
    free(path);
    run("git -C '%s' add -A", history);
    git_at("1793700300", "commit -q -m inside-2");
    run("git -C '%s' checkout -q main", history);
    git_at("1793700400", "merge -q --no-ff -m merge feature");
    value = rev_parse(history, "HEAD");
    format_text(merge_hash, sizeof(merge_hash), "%s", value);
    free(value);
    path = format_alloc("%s/docs/x.md", history);
    write_file(path, "docs\n");
    free(path);
    run("git -C '%s' add -A", history);
    git_at("1793700500", "commit -q -m docs");
    value = rev_parse(history, "HEAD");
    format_text(docs_hash, sizeof(docs_hash), "%s", value);
    free(value);
    path = format_alloc("%s/src/c.c", history);
    write_file(path, "code\n");
    free(path);
    path = format_alloc("%s/src/buster/tools/ci/nightly.c", history);
    write_file(path, "#define BUSTER_NIGHTLY_WINDOW_START_HOUR 2\n#define BUSTER_NIGHTLY_WINDOW_END_HOUR 8\n#define BUSTER_NIGHTLY_WORKER_PROBES 1\n"
        "static const char* const nightly_campaign_blocks[] = {\n    \"machine\",\n    \"object\",\n    \"backend\",\n    \"wavefront\",\n};\n");
    free(path);
    run("mkdir -p '%s/.github/workflows'", history);
    path = format_alloc("%s/.github/workflows/9700x.yml", history);
    write_file(path, "on:\n  workflow_dispatch:\n    inputs:\n      paired_base:\n        type: string\n");
    free(path);
    run("git -C '%s' add -A", history);
    git_at("1793700600", "commit -q -m code");
    value = rev_parse(history, "HEAD");
    format_text(head_hash, sizeof(head_hash), "%s", value);
    free(value);
    run("git -C '%s' -c push.negotiate=false push -q '%s' main", history, remote_path);
    char* tree = capture("git -C '%s' rev-parse %s^{tree}", history, head_hash);
    if (tree != NULL)
    {
        tree[strcspn(tree, "\n")] = 0;
        format_text(tree_hash, sizeof(tree_hash), "%s", tree);
    }
    free(tree);
}

static void expect_output_line(const char* line, const char* message)
{
    expect_line(output_path, line, message);
}

static void jq_flags(const char* filter, const char* input, const char* output, const char* flags)
{
    char program[PATH_MAX];
    format_text(program, sizeof(program), "%s/filter.jq", work);
    write_file(program, filter);
    if (run("jq %s -f '%s' '%s' > '%s'", flags, program, input, output) != 0)
    {
        fail("jq transform failed");
    }
}

static void jq_transform(const char* filter, const char* input, const char* output)
{
    jq_flags(filter, input, output, "-c");
}

static const char* errors_log_path(void)
{
    static char path[PATH_MAX];
    format_text(path, sizeof(path), "%s/reuse-errors.log", work);
    return path;
}

static void reuse_case(const char* expected, const char* message)
{
    char* now = madrid("2026-11-04 04:10");
    truncate_file(output_path);
    env_clear();
    env_add("NIGHTLY_NOW", now);
    free(now);
    env_add("GITHUB_EVENT_NAME", "workflow_dispatch");
    env_add("GITHUB_SHA", docs_hash);
    env_add("EVIDENCE_PURPOSE", "backlog");
    env_add("EVIDENCE_HARDWARE", "admit");
    env_add("EVIDENCE_SNAPSHOT", head_hash);
    char command[PATH_MAX * 4];
    char reuse_dir[PATH_MAX];
    char log[PATH_MAX];
    char errors[PATH_MAX];
    format_text(reuse_dir, sizeof(reuse_dir), "%s/reuse", work);
    format_text(log, sizeof(log), "%s/reuse.log", work);
    format_text(errors, sizeof(errors), "%s/reuse-errors.log", work);
    format_text(command, sizeof(command), "BUSTER_SOURCE_ROOT='%s' '%s' evidence '%s' > '%s' 2> '%s'",
             root, worker_bin, reuse_dir, log, errors);
    int status = run_env(history, command);
    if (status != 0)
    {
        char* error_text = slurp(errors);
        fail("%s: reuse worker failed (%d)\n%s", message, status, error_text != NULL ? error_text : "");
    }
    char expected_hosted[256];
    format_text(expected_hosted, sizeof(expected_hosted), "hosted=%s", expected);
    expect_output_line(expected_hosted, message);
    if (strcmp(expected, "reused") == 0)
    {
        expect_output_line("hosted_source=100", "reuse names the verified run");
    }
    else
    {
        expect_output_line("hosted_source=", "incomplete or unsuccessful evidence names no reusable run");
    }
}

static void reuse_rejected(const char* message)
{
    reuse_case("run", message);
    char jobs_path[PATH_MAX];
    char hosted_path[PATH_MAX];
    format_text(jobs_path, sizeof(jobs_path), "%s/reuse/jobs.tsv", work);
    format_text(hosted_path, sizeof(hosted_path), "%s/reuse/hosted.tsv", work);
    if (nonempty_file(jobs_path))
    {
        fail("unverified job facts escaped: %s", message);
    }
    expect_no_match(hosted_path, "^job\t", "no partial job facts reach the hosted predicate");
}

static void write_run_json(const char* path, const char* id, const char* attempt, const char* event,
                           const char* status, const char* conclusion, const char* sha, const char* branch,
                           const char* created, const char* updated, const char* repo_id, const char* title)
{
    char* text = NULL;
    if (asprintf(&text,
        "{\"workflow_runs\":[{\"id\":%s,\"run_attempt\":%s,\"event\":\"%s\",\"status\":\"%s\",\"conclusion\":%s,"
        "\"head_sha\":\"%s\",\"path\":\".github/workflows/9700x.yml\",\"head_branch\":\"%s\","
        "\"created_at\":\"%s\",\"updated_at\":\"%s\",\"head_repository\":{\"id\":%s},\"display_title\":%s}]}\n",
        id, attempt, event, status, conclusion, sha, branch, created, updated, repo_id, title) < 0)
    {
        fail("out of memory");
    }
    write_file(path, text);
    free(text);
}

static void write_jobs_800(void)
{
    char raw[PATH_MAX];
    char output[PATH_MAX];
    format_text(raw, sizeof(raw), "%s/jobs-800.raw", work);
    format_text(output, sizeof(output), "%s/jobs-800.json", fixtures);
    FILE* file = fopen(raw, "wb");
    if (file == NULL)
    {
        fail("cannot write jobs-800");
    }
    fputs("{\"jobs\":[", file);
    const char* arches[] = { "x86-64", "native" };
    for (size_t i = 0; i < 2; i += 1)
    {
        for (int shard = 1; shard <= 4; shard += 1)
        {
            fprintf(file,
                "{\"name\":\"Tests on Ubuntu 26.04 (Clang 23, %s, none, O3, shard %d of 4)\",\"status\":\"completed\",\"conclusion\":\"success\"},",
                arches[i], shard);
        }
    }
    fputs("{\"name\":\"Tests on Ubuntu 26.04 (Clang 23, native, thread, O3, shard 2 of 4)\",\"status\":\"completed\",\"conclusion\":\"failure\"}]}\n", file);
    fclose(file);
    jobs_response(raw, "800", output);
}

static void push_checks(const char* nightly_setting)
{
    if (strcmp(nightly_setting, "on") == 0)
    {
        expect_output_line("scope=plain", "a main push in the nightly mode runs the plain rows");
    }
    else
    {
        expect_output_line("scope=full", "a main push before the nightly mode runs the full sanitizer and fuzz scope");
    }
    expect_output_line("hosted=run", "every main push runs its own hosted suite");
    expect_output_line("hosted_source=", "PR evidence never replaces main hosted coverage");
    expect_output_line("retired=false", "nightly mode never retires a main push");
}

static void evidence_success(const char* directory, bool suppress_stderr)
{
    if (evidence_command(directory, suppress_stderr) != 0)
    {
        fail("evidence run failed in %s", directory);
    }
}

static void coverage_case(const char* run_id, int expected, const char* auxiliary)
{
    char calls[PATH_MAX];
    char log[PATH_MAX];
    format_text(calls, sizeof(calls), "%s/calls.log", fixtures);
    format_text(log, sizeof(log), "%s/coverage.log", work);
    truncate_file(calls);
    truncate_file(summary_path);
    run("rm -f '%s'/count-*", fixtures);
    env_clear();
    env_add("AUXILIARY", auxiliary != NULL ? auxiliary : ",build,");
    env_add("GITHUB_RUN_ID", run_id);
    env_add("NIGHTLY_SLEEP", "0");
    env_add("NIGHTLY_COVERAGE_TRIES", "2");
    char output[PATH_MAX];
    format_text(output, sizeof(output), "%s/coverage-%s", work, run_id);
    char command[PATH_MAX * 4];
    format_text(command, sizeof(command), "BUSTER_SOURCE_ROOT='%s' '%s' coverage '%s' > '%s' 2>&1",
             root, worker_bin, output, log);
    int status = run_env(root, command);
    if (status != expected)
    {
        char* data = slurp(log);
        fail("coverage of run %s: expected %d, got %d\n%s", run_id, expected, status, data != NULL ? data : "");
    }
}

static bool file_contains(const char* path, const char* needle)
{
    char* data = slurp(path);
    bool found = data != NULL && strstr(data, needle) != NULL;
    free(data);
    return found;
}

static bool regex_whole(const char* text, const char* pattern)
{
    regex_t expression;
    bool ok = regcomp(&expression, pattern, REG_EXTENDED) == 0;
    if (ok)
    {
        ok = regexec(&expression, text, 0, NULL, 0) == 0;
        regfree(&expression);
    }
    return ok;
}

static char* identity_get(const char* identity_step)
{
    truncate_file(output_path);
    char log[PATH_MAX];
    format_text(log, sizeof(log), "%s/identity.log", work);
    char* old = getenv("PATH");
    char command[PATH_MAX * 2];
    format_text(command, sizeof(command), "bash -eo pipefail '%s' > '%s' 2>&1 || true", identity_step, log);
    env_add("PATH", format_alloc("%s/identity-bin:%s", work, old != NULL ? old : "/usr/bin:/bin"));
    run_env(root, command);
    char* data = slurp(output_path);
    char* result = strdup("");
    if (data != NULL)
    {
        char* at = data;
        while (*at != 0)
        {
            if (strncmp(at, "host=", 5) == 0)
            {
                free(result);
                result = strdup(at + 5);
                result[strcspn(result, "\n")] = 0;
                break;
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
    return result;
}

static int string_compare(const void* left, const void* right)
{
    return strcmp(*(const char* const*)left, *(const char* const*)right);
}

static void sequence_case_run(const char* sequence, const char* start, const char* deadline, const char* bound,
                              const char* fake_now)
{
    char work_log[PATH_MAX];
    format_text(work_log, sizeof(work_log), "%s/work.log", sequence);
    truncate_file(output_path);
    truncate_file(work_log);
    DIR* directory = opendir(sequence);
    if (directory == NULL)
    {
        fail("cannot open sequence directory");
    }
    char* steps[64];
    size_t step_count = 0;
    struct dirent* entry = readdir(directory);
    while (entry != NULL)
    {
        if (strncmp(entry->d_name, "step-", 5) == 0 && strlen(entry->d_name) > 8 &&
            strcmp(entry->d_name + strlen(entry->d_name) - 3, ".sh") == 0 && step_count < 64)
        {
            steps[step_count++] = strdup(entry->d_name);
        }
        entry = readdir(directory);
    }
    closedir(directory);
    qsort(steps, step_count, sizeof(char*), string_compare);
    char current[PATH_MAX];
    format_text(current, sizeof(current), "%s/current.sh", sequence);
    for (size_t i = 0; i < step_count; i += 1)
    {
        char step_path[PATH_MAX];
        format_text(step_path, sizeof(step_path), "%s/%s", sequence, steps[i]);
        if (run("sed 's#/proc/cpuinfo#%s/cpuinfo#' '%s' > '%s'", work, step_path, current) != 0)
        {
            fail("cannot prepare sequence step");
        }
        char old_path[PATH_MAX];
        const char* path = getenv("PATH");
        format_text(old_path, sizeof(old_path), "%s/bin:%s/clock:%s/identity-bin:%s", sequence, work, work, path != NULL ? path : "");
        env_clear();
        env_add("FAKE_NOW", fake_now);
        env_add("WINDOW_START", start);
        env_add("WINDOW_DEADLINE", deadline);
        env_add("WINDOW_OVERRIDE", "false");
        env_add("BOUND", bound);
        int minutes = atoi(bound) - 5;
        char minutes_text[32];
        format_text(minutes_text, sizeof(minutes_text), "%d", minutes);
        env_add("JOB_MINUTES", minutes_text);
        env_add("PATH", old_path);
        int status = run_env(NULL, format_alloc("bash -eo pipefail '%s' > /dev/null 2>&1", current));
        if (status != 0)
        {
            break;
        }
        free(steps[i]);
        steps[i] = NULL;
    }
    for (size_t i = 0; i < step_count; i += 1)
    {
        free(steps[i]);
    }
}

static void queue_record_command(const char* test_result, const char* fuzz_result, const char* qualification_result)
{
    char candidate[PATH_MAX];
    format_text(candidate, sizeof(candidate), "%s/candidate", work);
    truncate_file(output_path);
    env_clear();
    env_add("RECORD_REPOSITORY", "1421805693");
    env_add("RECORD_RUN", "42");
    env_add("RECORD_ATTEMPT", "1");
    env_add("RECORD_EVENT", "merge_group");
    env_add("RECORD_MODE", "on");
    env_add("RECORD_CODE", "true");
    env_add("RECORD_MEASURE", "all");
    env_add("CHANGES_OUTPUTS", "{\"code\":\"true\",\"performance\":\"true\",\"measure\":\"all\"}");
    env_add("RECORD_CHANGES_RESULT", "success");
    env_add("RECORD_EVIDENCE_RESULT", "success");
    env_add("RECORD_SCOPE", "full");
    env_add("RECORD_HOSTED", "run");
    env_add("RECORD_HARDWARE", "skip");
    env_add("RECORD_HARDWARE_REASON", "merge-group");
    env_add("RECORD_TEST_RESULT", test_result);
    env_add("RECORD_FUZZ_RESULT", fuzz_result);
    env_add("RECORD_BENCHMARK_RESULT", "skipped");
    env_add("RECORD_QUALIFICATION_RESULT", qualification_result);
    char output[PATH_MAX];
    format_text(output, sizeof(output), "%s/queue-record", work);
    if (run_env(candidate, format_alloc("BUSTER_SOURCE_ROOT='%s' '%s' record '%s' > /dev/null", root, worker_bin, output)) != 0)
    {
        fail("queue record command failed");
    }
}

static void run_coordinator(const char* output_dir, const char* phase, const char* mode)
{
    truncate_file(output_path);
    char log[PATH_MAX];
    format_text(log, sizeof(log), "%s/coordinate.log", work);
    char command[PATH_MAX * 4];
    format_text(command, sizeof(command),
             "BUSTER_SOURCE_ROOT='%s' '%s' coordinate '%s' --phase %s --mode %s > '%s' 2>&1",
             root, worker_bin, output_dir, phase, mode, log);
    int status = run_env(root, command);
    if (status != 0)
    {
        char* data = slurp(log);
        fail("the coordinator failed (%d)\n%s", status, data != NULL ? data : "");
    }
}

static char* output_value(const char* key)
{
    char* data = slurp(output_path);
    char* result = NULL;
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
            *newline = '\n';
            at = newline + 1;
        }
    }
    free(data);
    return result != NULL ? result : strdup("");
}

static char* first_field_value(const char* path, const char* key)
{
    char* data = slurp(path);
    char* result = strdup("");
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
            if (strncmp(at, key, key_length) == 0 && at[key_length] == '\t')
            {
                free(result);
                result = strdup(at + key_length + 1);
                char* tab = strchr(result, '\t');
                if (tab != NULL)
                {
                    *tab = 0;
                }
                break;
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
    return result;
}

static void run_wakeup_case(const char* name, int iterations)
{
    char calls[PATH_MAX];
    char dir[PATH_MAX];
    format_text(calls, sizeof(calls), "%s/calls.log", fixtures);
    format_text(dir, sizeof(dir), "%s/%s", work, name);
    run("rm -f '%s'/count-*", fixtures);
    truncate_file(calls);
    char iter_text[32];
    format_text(iter_text, sizeof(iter_text), "%d", iterations);
    char* now = madrid("2026-11-04 04:20");
    env_clear();
    env_add("PATH", format_alloc("%s/sleeping:%s", work, getenv("PATH") != NULL ? getenv("PATH") : ""));
    env_add("GITHUB_RUN_ID", "9500");
    env_add("NIGHTLY_NOW", now);
    free(now);
    env_add("NIGHTLY_ITERATIONS", iter_text);
    env_add("NIGHTLY_SLEEP", "90");
    env_add("NIGHTLY_SNAPSHOT", head_hash);
    env_add("NIGHTLY_PENDING", "buster-nightly-pending-1 0");
    run_coordinator(dir, "window", "run");
    expect_no_match(calls, "hardware=admit", "a point lookup cannot bypass the full listing still showing an active run");
    char count_text[32];
    format_text(count_text, sizeof(count_text), "%d", iterations);
    expect_count(calls, "actions/workflows/9700x.yml/runs\\?event=workflow_dispatch", (size_t)iterations,
                 "waking still requires another full listing");
    (void)count_text;
}

static char* append_text(char* text, const char* more)
{
    size_t a = text != NULL ? strlen(text) : 0;
    size_t b = strlen(more);
    char* result = realloc(text, a + b + 1);
    if (result == NULL)
    {
        fail("out of memory");
    }
    memcpy(result + a, more, b + 1);
    return result;
}

static void filter_out_containing(const char* input, const char* output, const char* needle)
{
    char* data = slurp(input);
    if (data == NULL)
    {
        fail("cannot read %s", input);
    }
    FILE* file = fopen(output, "wb");
    if (file == NULL)
    {
        fail("cannot write %s", output);
    }
    char* at = data;
    while (*at != 0)
    {
        char* newline = strchr(at, '\n');
        if (newline != NULL)
        {
            *newline = 0;
        }
        if (strstr(at, needle) == NULL)
        {
            fputs(at, file);
            fputc('\n', file);
        }
        if (newline == NULL)
        {
            break;
        }
        at = newline + 1;
    }
    fclose(file);
    free(data);
}

static void concatenate_files(const char* output, const char* first, const char* second)
{
    FILE* file = fopen(output, "wb");
    if (file == NULL)
    {
        fail("cannot write %s", output);
    }
    const char* inputs[] = { first, second };
    for (size_t i = 0; i < 2; i += 1)
    {
        if (inputs[i] == NULL)
        {
            continue;
        }
        char* data = slurp(inputs[i]);
        if (data != NULL)
        {
            fputs(data, file);
            free(data);
        }
    }
    fclose(file);
}

static int plan_pending_run(const char* binary, const char* facts, const char* pending, const char* now_text,
                            const char* extra, const char* output_file)
{
    char states[PATH_MAX];
    char ledger[PATH_MAX];
    char report[PATH_MAX];
    format_text(states, sizeof(states), "%s/handoff-window/states.tsv", work);
    format_text(ledger, sizeof(ledger), "%s/handoff-window/ledger.tsv", work);
    format_text(report, sizeof(report), "%s/pending-report.md", work);
    char* command = format_alloc(
        "'%s' plan --states '%s' --ledger '%s' --facts '%s' --now '%s' --main '%s' --mode run --coordinator 9740 --pending '%s' --report '%s' %s > '%s'",
        binary, states, ledger, facts, now_text, head_hash, pending, report, extra != NULL ? extra : "", output_file);
    int status = run_env(root, command);
    free(command);
    return status;
}

static void check_v2_ledger(const char* path)
{
    char* data = slurp(path);
    bool ok = data != NULL;
    if (data != NULL)
    {
        char* at = data;
        while (*at != 0 && ok)
        {
            char* newline = strchr(at, '\n');
            if (newline != NULL)
            {
                *newline = 0;
            }
            if (strncmp(at, "run\t", 4) == 0)
            {
                char* copy = strdup(at);
                int fields = 1;
                char* cursor = copy;
                char* last_fields[18];
                last_fields[0] = copy;
                char* tab = strchr(cursor, '\t');
                while (tab != NULL)
                {
                    *tab = 0;
                    cursor = tab + 1;
                    if (fields < 18)
                    {
                        last_fields[fields] = cursor;
                    }
                    fields += 1;
                    tab = strchr(cursor, '\t');
                }
                if (fields != 18 || strcmp(last_fields[16], "-") != 0 || strcmp(last_fields[17], "-") != 0)
                {
                    ok = false;
                }
                free(copy);
            }
            if (newline == NULL)
            {
                break;
            }
            at = newline + 1;
        }
    }
    if (!ok)
    {
        fail("a version 1 ledger's run rows gain their moves and paired base\n%s", data != NULL ? data : "");
    }
    free(data);
}

int main(void)
{
    char template[] = "/tmp/nightly-fixtures.XXXXXX";
    if (mkdtemp(template) == NULL)
    {
        fail("cannot create temporary directory");
    }
    format_text(work, sizeof(work), "%s", template);
    if (getcwd(root, sizeof(root)) == NULL)
    {
        fail("cannot get cwd");
    }
    format_text(fixtures, sizeof(fixtures), "%s/fixtures", work);
    format_text(fixtures_main, sizeof(fixtures_main), "%s", fixtures);
    format_text(history, sizeof(history), "%s/history", work);
    format_text(remote_path, sizeof(remote_path), "%s/remote.git", work);
    format_text(worker_bin, sizeof(worker_bin), "%s/nightly-worker", work);
    format_text(nightly_bin, sizeof(nightly_bin), "%s/nightly", work);
    format_text(nightly_sanitize, sizeof(nightly_sanitize), "%s/nightly-sanitize", work);
    format_text(output_path, sizeof(output_path), "%s/output", work);
    format_text(summary_path, sizeof(summary_path), "%s/summary", work);
    format_text(evidence_log, sizeof(evidence_log), "%s/evidence.log", work);
    unsetenv("NIGHTLY_TEST_TOOL");
    if (run("mkdir -p '%s/bin' '%s/fixtures'", work, work) != 0)
    {
        fail("cannot create work directories");
    }
    char sanitized_log[PATH_MAX];
    format_text(sanitized_log, sizeof(sanitized_log), "%s/sanitized.log", work);
    sanitizer_status = run("cc -std=c17 -O1 -g -Wall -Wextra -Werror -fno-strict-aliasing -fsanitize=address,undefined -fno-sanitize-recover=all src/buster/tools/ci/nightly.c -o '%s' > '%s' 2>&1",
                          nightly_sanitize, sanitized_log);
    if (sanitizer_status == 0)
    {
        run("ASAN_OPTIONS='detect_leaks=1:abort_on_error=1' UBSAN_OPTIONS='halt_on_error=1' '%s' --self-test >> '%s' 2>&1",
            nightly_sanitize, sanitized_log);
        tool_checks(nightly_sanitize);
    }
    if (run("cc -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing src/buster/tools/ci/nightly.c -o '%s'", nightly_bin) != 0)
    {
        fail("cannot compile nightly.c");
    }
    tool_checks(nightly_bin);
    if (run("clang -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing src/buster/tools/ci/nightly-worker.c -o '%s'", worker_bin) != 0)
    {
        fail("cannot compile nightly-worker.c");
    }
    char gh_path[PATH_MAX];
    format_text(gh_path, sizeof(gh_path), "%s/bin/gh", work);
    if (!write_executable(gh_path, fake_gh))
    {
        fail("cannot write fake gh");
    }
    setenv("FIXTURES", fixtures, 1);
    setenv("NIGHTLY_GH", gh_path, 1);
    setenv("GH_TOKEN", "workflow-token", 1);
    setenv("GITHUB_REPOSITORY", "buster14a/buster", 1);
    setenv("GITHUB_OUTPUT", output_path, 1);
    setenv("GITHUB_STEP_SUMMARY", summary_path, 1);
    setenv("GITHUB_RUN_ID", "9000", 1);
    setenv("GITHUB_SHA", "", 1);
    format_text(repository_name, sizeof(repository_name), "1421805693");
    git_init_history();
    setenv("NIGHTLY_REMOTE", remote_path, 1);
    char performance_remote[PATH_MAX];
    format_text(performance_remote, sizeof(performance_remote), "%s/no-such-remote.git", work);
    setenv("NIGHTLY_PERFORMANCE_REMOTE", performance_remote, 1);
    char fixture_file[PATH_MAX];
    char log_file[PATH_MAX];
    format_text(fixture_file, sizeof(fixture_file), "%s/calls.log", fixtures);
    truncate_file(fixture_file);
    char* madrid_now = NULL;
    const char* drafts[] = { "true", "false", "" };
    for (size_t i = 0; i < 3; i += 1)
    {
        char* call_log = NULL;
        (void)call_log;
        format_text(log_file, sizeof(log_file), "%s/calls.log", fixtures);
        truncate_file(log_file);
        env_clear();
        env_add("GITHUB_EVENT_NAME", "pull_request");
        env_add("GITHUB_SHA", head_hash);
        env_add("EVIDENCE_DRAFT", drafts[i]);
        if (evidence_command(history, false) != 0)
        {
            fail("pull request evidence failed");
        }
        expect_output_line("scope=plain", "a pull request runs the plain rows");
        expect_output_line("hosted=run", "its own");
        expect_output_line("hardware=skip", "a pull request keeps off the 9700X");
        expect_output_line("hardware_reason=pull-request", "and says why");
        expect_output_line("native=-", "a pull request runs no native correctness");
        expect_output_line("measurement=-", "and no measurements");
        if (getenv("NIGHTLY_TEST_TOOL") == NULL)
        {
            char glue[PATH_MAX];
            char built[PATH_MAX];
            format_text(glue, sizeof(glue), "%s/nightly-glue", work);
            format_text(built, sizeof(built), "%s/nightly", evidence_work);
            if (run("cp '%s' '%s'", built, glue) != 0)
            {
                fail("cannot copy nightly test tool");
            }
            setenv("NIGHTLY_TEST_TOOL", glue, 1);
        }
    }
    expect_no_match(fixture_file, "commits/|actions/", "a pull request reads no API");
    const char* merge_revisions[] = { merge_hash, docs_hash, head_hash };
    for (size_t i = 0; i < 2; i += 1)
    {
        env_clear();
        env_add("GITHUB_EVENT_NAME", "merge_group");
        env_add("GITHUB_SHA", merge_revisions[i]);
        if (evidence_command(history, false) != 0)
        {
            fail("merge group evidence failed");
        }
        expect_output_line("scope=full", "a merge-queue candidate runs every hosted row and the fuzz campaigns");
        expect_output_line("hosted=run", "its own");
        expect_output_line("hosted_source=", "reusing no run");
        expect_output_line("hardware=skip", "a merge-queue candidate keeps off the 9700X");
        expect_output_line("hardware_reason=merge-group", "and says why");
        expect_output_line("native=-", "a candidate runs no native correctness");
        expect_output_line("measurement=-", "and no measurements");
        expect_output_line("retired=false", "and is never retired");
    }
    expect_no_match(fixture_file, "commits/|actions/", "a merge-queue candidate reads no API");
    const char* unsupported_events[] = { "pull_request_target", "workflow_run", "repository_dispatch" };
    for (size_t i = 0; i < 3; i += 1)
    {
        env_clear();
        env_add("GITHUB_EVENT_NAME", unsupported_events[i]);
        env_add("GITHUB_SHA", head_hash);
        if (evidence_command(history, true) == 0)
        {
            fail("the evidence job accepted a %s run", unsupported_events[i]);
        }
        expect_no_match(output_path, "hardware=admit", "an unsupported event admits no hardware");
    }
    env_clear();
    env_add("GITHUB_EVENT_NAME", "schedule");
    env_add("GITHUB_SHA", head_hash);
    env_add("EVIDENCE_NIGHTLY", "on");
    evidence_success(history, false);
    expect_output_line("retired=true", "the nightly mode retires the daily run");
    env_clear();
    env_add("GITHUB_EVENT_NAME", "schedule");
    env_add("GITHUB_SHA", head_hash);
    env_add("EVIDENCE_NIGHTLY", "");
    evidence_success(history, false);
    expect_output_line("retired=false", "without the nightly mode the daily run runs");
    expect_output_line("scope=full", "the daily run runs every row");
    expect_output_line("hardware=admit", "and is admitted");
    char worktree[PATH_MAX];
    format_text(worktree, sizeof(worktree), "%s/main-push", work);
    for (size_t i = 0; i < 3; i += 1)
    {
        if (run("git -C '%s' worktree add -q --detach '%s' '%s'", history, worktree, merge_revisions[i]) != 0)
        {
            fail("cannot create main push worktree");
        }
        env_clear();
        env_add("GITHUB_EVENT_NAME", "push");
        env_add("GITHUB_SHA", merge_revisions[i]);
        env_add("EVIDENCE_NIGHTLY", "on");
        evidence_success(worktree, false);
        push_checks("on");
        expect_output_line("hardware=skip", "and keeps off the 9700X");
        expect_output_line("hardware_reason=deferred", "deferring it to the window");
        env_clear();
        env_add("GITHUB_EVENT_NAME", "push");
        env_add("GITHUB_SHA", merge_revisions[i]);
        env_add("EVIDENCE_NIGHTLY", "");
        evidence_success(worktree, false);
        expect_output_line("scope=full", "before the nightly mode a main push runs every hosted row");
        expect_output_line("hardware=admit", "and qualifies on hardware");
        run("git -C '%s' worktree remove '%s'", history, worktree);
    }
    char* other = capture("printf 'other' | sha1sum | cut -c 1-40");
    madrid_now = madrid("2026-11-04 12:00");
    setenv("NIGHTLY_NOW", madrid_now, 1);
    truncate_file(fixture_file);
    env_clear();
    env_add("GITHUB_EVENT_NAME", "push");
    env_add("GITHUB_SHA", head_hash);
    env_add("EVIDENCE_NIGHTLY", "");
    evidence_success(history, false);
    expect_output_line("native=run", "before the nightly mode a push runs native correctness");
    expect_output_line("hardware=admit", "and is admitted");
    expect_output_line("native_source=", "reusing no pull request's run");
    env_clear();
    env_add("GITHUB_EVENT_NAME", "push");
    env_add("GITHUB_SHA", head_hash);
    env_add("EVIDENCE_NIGHTLY", "on");
    evidence_success(history, false);
    expect_output_line("native=-", "in the nightly mode a push runs no native correctness here");
    expect_output_line("measurement=-", "and no measurements");
    expect_output_line("native_source=", "reusing no pull request's run either");
    expect_no_match(fixture_file, "pulls|actions/", "a push looks up no pull request run");
    char runs_head_merge[PATH_MAX];
    format_text(runs_head_merge, sizeof(runs_head_merge), "%s/runs-head-%s.json", fixtures, merge_hash);
    write_run_json(runs_head_merge, "800", "1", "push", "completed", "\"failure\"", merge_hash, "main",
                   "2026-11-03T10:00:00Z", "2026-11-03T11:00:00Z", repository_name, "\"merge\"");
    write_jobs_800();
    char* ten_forty = madrid("2026-11-04 04:10");
    env_clear();
    env_add("NIGHTLY_NOW", ten_forty);
    env_add("GITHUB_EVENT_NAME", "workflow_dispatch");
    env_add("GITHUB_SHA", merge_hash);
    env_add("EVIDENCE_PURPOSE", "backlog");
    env_add("EVIDENCE_HARDWARE", "admit");
    env_add("EVIDENCE_SNAPSHOT", head_hash);
    evidence_success(history, false);
    expect_output_line("hosted=reused", "a backlog run reuses its commit's plain rows, whatever its sanitizer rows did");
    expect_output_line("hosted_source=800", "naming the run");
    expect_output_line("hardware=admit", "inside the window it is admitted");
    expect_output_line("scope=plain", "a backlog run is in the plain scope");
    char* start_madrid = madrid("2026-11-04 02:00");
    char* end_madrid = madrid("2026-11-04 08:00");
    char* expected_window = format_alloc("window_start=%s", start_madrid);
    expect_output_line(expected_window, "the cycle's window opens at 02:00 Madrid");
    free(expected_window);
    expected_window = format_alloc("window_deadline=%s", end_madrid);
    expect_output_line(expected_window, "and closes at 08:00");
    free(expected_window);
    expect_output_line("window_override=false", "without an override");
    char* seven_forty = madrid("2026-11-04 07:40");
    env_clear();
    env_add("NIGHTLY_NOW", seven_forty);
    env_add("GITHUB_EVENT_NAME", "workflow_dispatch");
    env_add("GITHUB_SHA", merge_hash);
    env_add("EVIDENCE_PURPOSE", "backlog");
    env_add("EVIDENCE_HARDWARE", "admit");
    env_add("EVIDENCE_SNAPSHOT", head_hash);
    evidence_success(history, false);
    expect_output_line("hardware=skip", "too late to finish by 08:00, it is not");
    expect_output_line("hardware_reason=window", "and says why");
    char* thirteen = madrid("2026-11-04 13:00");
    env_clear();
    env_add("NIGHTLY_NOW", thirteen);
    env_add("GITHUB_EVENT_NAME", "workflow_dispatch");
    env_add("GITHUB_SHA", merge_hash);
    env_add("EVIDENCE_PURPOSE", "backlog");
    env_add("EVIDENCE_HARDWARE", "admit");
    env_add("EVIDENCE_SNAPSHOT", head_hash);
    env_add("EVIDENCE_OVERRIDE", "manual check");
    evidence_success(history, false);
    expect_output_line("hardware=admit", "an override admits outside the window");
    expect_match(evidence_log, "overridden: manual check", "and reports it");
    expect_output_line("window_override=true", "and holds after the lock");
    char* one_am = madrid("2026-11-04 01:00");
    env_clear();
    env_add("NIGHTLY_NOW", one_am);
    env_add("GITHUB_EVENT_NAME", "workflow_dispatch");
    env_add("GITHUB_SHA", head_hash);
    env_add("EVIDENCE_PURPOSE", "snapshot");
    env_add("EVIDENCE_HARDWARE", "defer");
    env_add("EVIDENCE_SNAPSHOT", head_hash);
    evidence_success(history, false);
    expect_output_line("scope=full", "the snapshot's deferred run is the day's full hosted run");
    expect_output_line("hardware_reason=deferred", "and runs no hardware");
    env_clear();
    env_add("GITHUB_EVENT_NAME", "workflow_dispatch");
    env_add("GITHUB_SHA", inside_hash);
    env_add("EVIDENCE_PURPOSE", "backlog");
    env_add("EVIDENCE_HARDWARE", "defer");
    env_add("EVIDENCE_SNAPSHOT", head_hash);
    if (evidence_command(history, true) == 0)
    {
        fail("a branch-internal commit was accepted for a nightly run");
    }
    env_clear();
    env_add("GITHUB_EVENT_NAME", "workflow_dispatch");
    env_add("GITHUB_SHA", head_hash);
    env_add("EVIDENCE_PURPOSE", "backlog");
    env_add("EVIDENCE_HARDWARE", "defer");
    env_add("EVIDENCE_SNAPSHOT", merge_hash);
    if (evidence_command(history, true) == 0)
    {
        fail("a commit after the pinned snapshot was accepted");
    }
    char docs_runs[PATH_MAX];
    char failed_raw[PATH_MAX];
    char reuse_failed[PATH_MAX];
    char reuse_native[PATH_MAX];
    char jobs_100[PATH_MAX];
    format_text(docs_runs, sizeof(docs_runs), "%s/runs-head-%s.json", fixtures, docs_hash);
    format_text(failed_raw, sizeof(failed_raw), "%s/reuse-failed.raw", work);
    format_text(reuse_failed, sizeof(reuse_failed), "%s/reuse-failed.json", work);
    format_text(reuse_native, sizeof(reuse_native), "%s/reuse-native.json", work);
    format_text(jobs_100, sizeof(jobs_100), "%s/jobs-100.json", fixtures);
    write_run_json(docs_runs, "100", "1", "push", "completed", "\"failure\"", docs_hash, "main",
                   "2026-11-03T10:00:00Z", "2026-11-03T11:00:00Z", repository_name, "\"historical plain rows\"");
    write_file(failed_raw,
        "{\"jobs\":[{\"name\":\"Tests on Ubuntu 26.04 (Clang 23, native, none, O3, shard 1 of 1)\",\"status\":\"completed\",\"conclusion\":\"success\"},"
        "{\"name\":\"Tests on Ubuntu 26.04 (Clang 23, x86-64, none, O3, shard 1 of 1)\",\"status\":\"completed\",\"conclusion\":\"failure\"}]}\n");
    jobs_response(failed_raw, "100", reuse_failed);
    if (run("cp '%s' '%s'", reuse_failed, jobs_100) != 0)
    {
        fail("cannot copy reuse-failed fixture");
    }
    reuse_case("run", "a failed historical x86-64 row prevents plain reuse");
    char reuse_nightly[PATH_MAX];
    char reuse_hosted[PATH_MAX];
    char reuse_jobs[PATH_MAX];
    char reuse_verdict[PATH_MAX];
    format_text(reuse_nightly, sizeof(reuse_nightly), "%s/reuse/nightly", work);
    format_text(reuse_hosted, sizeof(reuse_hosted), "%s/reuse/hosted.tsv", work);
    format_text(reuse_jobs, sizeof(reuse_jobs), "%s/reuse/jobs.tsv", work);
    format_text(reuse_verdict, sizeof(reuse_verdict), "%s/reuse-verdict.tsv", work);
    if (run("'%s' hosted --commit '%s' --exclude 9000 < '%s' > '%s'", reuse_nightly, docs_hash, reuse_hosted, reuse_verdict) != 0)
    {
        fail("hosted verdict command failed");
    }
    expect_line(reuse_verdict, "hosted\tfailed\t100\t-", "the complete listing exposes the failed historical row");
    jq_transform(".jobs |= .[:1]", reuse_failed, jobs_100);
    reuse_rejected("an omitted failed row cannot turn a failed historical run into reusable evidence");
    expect_match(errors_log_path(), "incomplete or inconsistent nightly job pages", "the declared count exposes the lost row");
    jq_transform(".jobs |= .[:1] | .total_count=1", reuse_failed, reuse_native);
    if (run("cp '%s' '%s'", reuse_native, jobs_100) != 0)
    {
        fail("cannot copy native fixture");
    }
    reuse_case("reused", "a complete historical native-only listing remains reusable");
    if (count_nonempty_lines(reuse_jobs) != 1)
    {
        fail("the complete single-page listing emits its one fact");
    }
    write_file(jobs_100, "{\"total_count\":0,\"jobs\":[]}\n");
    reuse_case("run", "a legitimate empty listing gives no plain credit");
    expect_no_match(errors_log_path(), "nightly job pages", "a complete empty listing is not a failed fetch");
    const char* unfinished_statuses[] = { "queued", "in_progress" };
    for (size_t i = 0; i < 2; i += 1)
    {
        char filter[256];
        format_text(filter, sizeof(filter), ".jobs[0].status=\"%s\" | .jobs[0].conclusion=null", unfinished_statuses[i]);
        jq_transform(filter, reuse_native, jobs_100);
        reuse_case("run", "an unfinished native job gives no plain credit");
        if (count_nonempty_lines(reuse_jobs) != 1)
        {
            fail("unfinished jobs still emit facts");
        }
        expect_no_match(errors_log_path(), "nightly job pages", "null conclusions remain valid for unfinished jobs");
    }
    char reuse_many[PATH_MAX];
    char reuse_pages[PATH_MAX];
    format_text(reuse_many, sizeof(reuse_many), "%s/reuse-many.json", work);
    format_text(reuse_pages, sizeof(reuse_pages), "%s/reuse-pages.json", work);
    char many_raw[PATH_MAX];
    format_text(many_raw, sizeof(many_raw), "%s/reuse-many.raw", work);
    jq_transform(".jobs += [range(1;101) | {name:(\"Preparation \" + tostring),status:\"completed\",conclusion:\"success\"}]", reuse_native, many_raw);
    jobs_response(many_raw, "100", reuse_many);
    jq_transform("range(0; .total_count; 100) as $first | .jobs = .jobs[$first:$first + 100]", reuse_many, reuse_pages);
    if (run("cp '%s' '%s'", reuse_pages, jobs_100) != 0)
    {
        fail("cannot copy pages fixture");
    }
    reuse_case("reused", "every page of a complete listing can qualify historical plain reuse");
    if (count_nonempty_lines(reuse_jobs) != 101)
    {
        fail("both pages reach the hosted predicate");
    }
    const char* pagination_mutations[] = {
        ".[0]",
        ".[1].total_count += 1 | .[]",
        ".[1].jobs[0].id = .[0].jobs[0].id | .[]",
        ".[1].jobs[0].run_id = 42 | .[]",
        ".[1] |= del(.jobs) | .[]"
    };
    for (size_t i = 0; i < 5; i += 1)
    {
        jq_flags(pagination_mutations[i], reuse_pages, jobs_100, "-cs");
        char message[512];
        format_text(message, sizeof(message), "untrustworthy pagination is rejected: %s", pagination_mutations[i]);
        reuse_rejected(message);
    }
    if (run("cp '%s' '%s'", reuse_pages, jobs_100) != 0)
    {
        fail("cannot restore pages fixture");
    }
    char partial_path[PATH_MAX];
    format_text(partial_path, sizeof(partial_path), "%s.partial", jobs_100);
    write_file(partial_path, "");
    reuse_rejected("a transport failure after valid JSON emits no facts");
    remove_file(partial_path);
    const char* malformed_mutations[] = {
        "del(.total_count)",
        ".total_count |= tostring",
        ".total_count = -1",
        ".total_count = 1.5",
        ".total_count = 65537",
        "del(.jobs)",
        ".jobs = {}",
        ".jobs[0].run_id = 42",
        ".jobs[0].id = 0",
        ".jobs[0].id = 9007199254740992",
        ".jobs[0].id |= tostring",
        ".jobs[0].name = 1",
        ".jobs[0].status = null",
        "del(.jobs[0].conclusion)",
        ".jobs[0].conclusion = false",
        "., []"
    };
    for (size_t i = 0; i < sizeof(malformed_mutations) / sizeof(malformed_mutations[0]); i += 1)
    {
        jq_transform(malformed_mutations[i], reuse_native, jobs_100);
        char message[512];
        format_text(message, sizeof(message), "malformed response is rejected: %s", malformed_mutations[i]);
        reuse_rejected(message);
        expect_match(errors_log_path(), "malformed nightly job pages", "the malformed envelope is diagnosed");
    }
    if (run("cp '%s' '%s'", reuse_many, jobs_100) != 0)
    {
        fail("cannot copy many fixture");
    }
    reuse_rejected("a page exceeding the requested API page size is malformed");
    truncate_file(jobs_100);
    reuse_rejected("an empty successful response is not a complete empty jobs list");
    write_file(jobs_100, "{\"total_count\":1,\"jobs\":[");
    reuse_rejected("invalid JSON emits no facts");
    remove_file(jobs_100);
    remove_file(docs_runs);
    char docs_runs_path[PATH_MAX];
    format_text(docs_runs_path, sizeof(docs_runs_path), "%s/runs-head-%s.json", fixtures, docs_hash);
    write_run_json(docs_runs_path, "810", "1", "merge_group", "completed", "\"success\"", docs_hash,
                   format_alloc("gh-readonly-queue/main/pr-7-%s", merge_hash), "2026-11-03T10:00:00Z", "2026-11-03T11:30:00Z",
                   repository_name, "\"docs\"");
    char raw_810[PATH_MAX];
    char jobs_810[PATH_MAX];
    format_text(raw_810, sizeof(raw_810), "%s/jobs-810.raw", work);
    format_text(jobs_810, sizeof(jobs_810), "%s/jobs-810.json", fixtures);
    FILE* raw_file = fopen(raw_810, "wb");
    fputs("{\"jobs\":[", raw_file);
    const char* row_arches[] = { "x86-64", "native" };
    for (size_t i = 0; i < 2; i += 1)
    {
        for (int shard = 1; shard <= 4; shard += 1)
        {
            fprintf(raw_file, "{\"name\":\"Tests on Ubuntu 26.04 (Clang 23, %s, none, O3, shard %d of 4)\",\"status\":\"completed\",\"conclusion\":\"success\"},", row_arches[i], shard);
        }
    }
    fputs("{\"name\":\"Build and execute on Ryzen 7 9700X\",\"status\":\"completed\",\"conclusion\":\"success\"}]}\n", raw_file);
    fclose(raw_file);
    jobs_response(raw_810, "810", jobs_810);
    env_clear();
    env_add("NIGHTLY_NOW", ten_forty);
    env_add("GITHUB_EVENT_NAME", "workflow_dispatch");
    env_add("GITHUB_SHA", docs_hash);
    env_add("EVIDENCE_PURPOSE", "backlog");
    env_add("EVIDENCE_HARDWARE", "admit");
    env_add("EVIDENCE_SNAPSHOT", head_hash);
    evidence_success(history, false);
    expect_output_line("hosted=reused", "a backlog run reuses the plain rows of its commit's merge-queue run");
    expect_output_line("hosted_source=810", "naming the candidate's run");
    expect_output_line("native=run", "legacy plain shards alone require full native correctness");
    const char* vector_name = "Tests on Ubuntu 26.04 (vector, none address thread memory, O3) / Vector row verdict (Clang 23, none address thread memory, O3)";
    char qualified_raw[PATH_MAX];
    char qualified_jobs[PATH_MAX];
    char queue_run[PATH_MAX];
    format_text(qualified_raw, sizeof(qualified_raw), "%s/qualified.raw", work);
    format_text(qualified_jobs, sizeof(qualified_jobs), "%s/qualified-jobs.json", work);
    format_text(queue_run, sizeof(queue_run), "%s/queue-run.json", work);
    char* qual_filter = format_alloc(".jobs += [{name:\"%s\",status:\"completed\",conclusion:\"success\"},{name:\"Integration qualification\",status:\"completed\",conclusion:\"success\"}]", vector_name);
    jq_transform(qual_filter, jobs_810, qualified_raw);
    free(qual_filter);
    jobs_response(qualified_raw, "810", qualified_jobs);
    if (run("cp '%s' '%s'", docs_runs_path, queue_run) != 0)
    {
        fail("cannot copy queue run");
    }
    const char* variants[] = {
        "qualified", "snapshot", "skipped-gate", "failed-vector", "duplicate-vector", "wrong-caller",
        "wrong-repository", "wrong-sha", "failed-run", "partial-jobs"
    };
    for (size_t i = 0; i < sizeof(variants) / sizeof(variants[0]); i += 1)
    {
        const char* variant = variants[i];
        const char* purpose = "backlog";
        if (run("cp '%s' '%s'", qualified_jobs, jobs_810) != 0 || run("cp '%s' '%s'", queue_run, docs_runs_path) != 0)
        {
            fail("cannot reset variant fixtures");
        }
        if (strcmp(variant, "snapshot") == 0)
        {
            purpose = "snapshot";
        }
        else if (strcmp(variant, "skipped-gate") == 0)
        {
            jq_transform(".jobs[-1].conclusion=\"skipped\"", qualified_jobs, jobs_810);
        }
        else if (strcmp(variant, "failed-vector") == 0)
        {
            jq_transform(".jobs[-2].conclusion=\"failure\"", qualified_jobs, jobs_810);
        }
        else if (strcmp(variant, "duplicate-vector") == 0)
        {
            jq_transform(".jobs += [.jobs[-2] | .name |= sub(\"Clang 23\";\"Clang 24\")]", qualified_jobs, qualified_raw);
            jobs_response(qualified_raw, "810", jobs_810);
        }
        else if (strcmp(variant, "wrong-caller") == 0)
        {
            jq_transform(".jobs[-2].name |= sub(\"vector, \";\"native, \")", qualified_jobs, jobs_810);
        }
        else if (strcmp(variant, "wrong-repository") == 0)
        {
            jq_transform(".workflow_runs[0].head_repository.id=42", queue_run, docs_runs_path);
        }
        else if (strcmp(variant, "wrong-sha") == 0)
        {
            char* filter = format_alloc(".workflow_runs[0].head_sha=\"%s\"", merge_hash);
            jq_transform(filter, queue_run, docs_runs_path);
            free(filter);
        }
        else if (strcmp(variant, "failed-run") == 0)
        {
            jq_transform(".workflow_runs[0].conclusion=\"failure\"", queue_run, docs_runs_path);
        }
        else if (strcmp(variant, "partial-jobs") == 0)
        {
            jq_transform(".workflow_runs += [.workflow_runs[0] | .id=811]", queue_run, docs_runs_path);
            char jobs_811[PATH_MAX];
            format_text(jobs_811, sizeof(jobs_811), "%s/jobs-811.json", fixtures);
            jq_transform(".jobs[0].conclusion=\"failure\" | .jobs[].run_id=811", qualified_jobs, jobs_811);
            char partial[PATH_MAX];
            format_text(partial, sizeof(partial), "%s.partial", jobs_811);
            write_file(partial, "");
        }
        env_clear();
        env_add("NIGHTLY_NOW", ten_forty);
        env_add("GITHUB_EVENT_NAME", "workflow_dispatch");
        env_add("GITHUB_SHA", docs_hash);
        env_add("EVIDENCE_PURPOSE", purpose);
        env_add("EVIDENCE_HARDWARE", "admit");
        env_add("EVIDENCE_SNAPSHOT", head_hash);
        evidence_success(history, false);
        if (strcmp(variant, "partial-jobs") == 0)
        {
            expect_output_line("hosted=run", "a partial newer listing cannot hide a failure behind an older pass");
            expect_output_line("hosted_source=", "no run is reused after a failed page");
        }
        if (strcmp(variant, "qualified") == 0)
        {
            expect_output_line("native=smoke", "qualified backlog runs the measured binary smoke");
            expect_output_line("native_source=810", "the record identifies the qualifying run");
        }
        else
        {
            char message[256];
            format_text(message, sizeof(message), "%s retains the complete native suite", variant);
            expect_output_line("native=run", message);
            format_text(message, sizeof(message), "%s claims no vector replacement", variant);
            expect_output_line("native_source=", message);
        }
    }
    char jobs_811_partial[PATH_MAX];
    format_text(jobs_811_partial, sizeof(jobs_811_partial), "%s/jobs-811.json.partial", fixtures);
    remove_file(jobs_811_partial);
    remove_file(docs_runs_path);
    char calls_log[PATH_MAX];
    char coverage_log[PATH_MAX];
    char full_raw[PATH_MAX];
    char jobs_9100[PATH_MAX];
    char jobs_9101[PATH_MAX];
    char jobs_9102[PATH_MAX];
    char jobs_9103[PATH_MAX];
    char jobs_9104[PATH_MAX];
    char jobs_9105[PATH_MAX];
    char jobs_9106[PATH_MAX];
    format_text(calls_log, sizeof(calls_log), "%s/calls.log", fixtures);
    format_text(coverage_log, sizeof(coverage_log), "%s/coverage.log", work);
    format_text(full_raw, sizeof(full_raw), "%s/fulljobs.raw", work);
    format_text(jobs_9100, sizeof(jobs_9100), "%s/jobs-9100.json", fixtures);
    format_text(jobs_9101, sizeof(jobs_9101), "%s/jobs-9101.json", fixtures);
    format_text(jobs_9102, sizeof(jobs_9102), "%s/jobs-9102.json", fixtures);
    format_text(jobs_9103, sizeof(jobs_9103), "%s/jobs-9103.json", fixtures);
    format_text(jobs_9104, sizeof(jobs_9104), "%s/jobs-9104.json", fixtures);
    format_text(jobs_9105, sizeof(jobs_9105), "%s/jobs-9105.json", fixtures);
    format_text(jobs_9106, sizeof(jobs_9106), "%s/jobs-9106.json", fixtures);
    build_full_jobs(full_raw, "", "success");
    jobs_response(full_raw, "9100", jobs_9100);
    coverage_case("9100", 0, NULL);
    expect_line(coverage_log, "coverage\tcomplete", "a full candidate's coverage is complete");
    expect_line(coverage_log, "performance\tFirst-party performance readers\tok", "the performance readers, by their job");
    expect_line(coverage_log, "wavefront\twf_gates\tok", "the wavefront gates, by their verdict");
    expect_line(coverage_log, "hosts\tv3-1\tok", "other hosts' v3-1 gates, by their job");
    expect_line(coverage_log, "hosts\tv3-2\tok", "other hosts' v3-2 gates, by their job");
    expect_line(coverage_log, "hosts\tv3-3\tok", "other hosts' v3-3 gates, by their job");
    expect_line(coverage_log, "hosts\tv3-4\tok", "other hosts' v3-4 gates, by their job");
    expect_line(coverage_log, "hosts\tv3-5\tok", "other hosts' v3-5 gates, by their job");
    expect_line(coverage_log, "hosts\tv3-6\tok", "other hosts' v3-6 gates, by their job");
    expect_no_match(coverage_log, "^native\t", "no native plain row is the contract's since #5464");
    expect_no_match(coverage_log, "^row\t", "no sharded row is the contract's since #2924");
    expect_no_match(coverage_log, "^row\tnative memory", "a retired native sanitizer row is no row of the contract");
    expect_line(coverage_log, "auxiliary\tbuild\tcalled\tok\t4", "a called auxiliary workflow, every job of it, its draws' too");
    build_full_jobs(full_raw, "no-auxiliary", "success");
    jobs_response(full_raw, "9100", jobs_9100);
    coverage_case("9100", 0, ",");
    expect_line(coverage_log, "auxiliary\tbuild\tnot called\tok\t0", "and one not called, which ran nothing");
    build_full_jobs(full_raw, "", "success");
    jobs_response(full_raw, "9100", jobs_9100);
    coverage_case("9100", 0, NULL);
    expect_match(summary_path, "Merge-queue coverage", "and the summary says so");
    expect_count(calls_log, "actions/runs/9100/jobs", 1, "a complete set is read once");
    const char* odd_values[] = { "performance:", "performance-failed:", "vector:", "vector-failed:", "fuzz:", "wavefront:", "wavefront-failed:", "hosts-v3-1:", "hosts-v3-1-failed:", "hosts-v3-2:", "hosts-v3-2-failed:", "hosts-v3-3:", "hosts-v3-3-failed:", "hosts-v3-4:", "hosts-v3-4-failed:", "hosts-v3-5:", "hosts-v3-5-failed:", "hosts-v3-6:", "hosts-v3-6-failed:", "build-failed:" };
    for (size_t i = 0; i < sizeof(odd_values) / sizeof(odd_values[0]); i += 1)
    {
        char odd[64];
        format_text(odd, sizeof(odd), "%.*s", (int)strcspn(odd_values[i], ":"), odd_values[i]);
        const char* conclusion = strchr(odd_values[i], ':') + 1;
        build_full_jobs(full_raw, odd, conclusion);
        jobs_response(full_raw, "9101", jobs_9101);
        coverage_case("9101", 1, NULL);
        char message[128];
        format_text(message, sizeof(message), "a candidate with %s is incomplete", odd_values[i]);
        expect_line(coverage_log, "coverage\tincomplete", message);
        expect_match(coverage_log, "::error title=Merge-queue coverage", "and says so");
        expect_count(calls_log, "actions/runs/9101/jobs", 2, "an incomplete set is asked for again");
    }
    build_full_jobs(full_raw, "no-auxiliary", "success");
    jobs_response(full_raw, "9101", jobs_9101);
    coverage_case("9101", 1, ",build,");
    expect_line(coverage_log, "auxiliary\tbuild\tcalled\tmissing\t0", "a called auxiliary workflow that ran nothing");
    build_full_jobs(full_raw, "", "success");
    jobs_response(full_raw, "9101", jobs_9101);
    coverage_case("9101", 1, ",");
    expect_line(coverage_log, "auxiliary\tbuild\tnot called\tran although it doesn't apply\t4", "an auxiliary workflow the selector did not name");
    coverage_case("9101", 1, "");
    expect_line(coverage_log, "auxiliary\t\tnot the selector's list", "no selector list");
    build_full_jobs(full_raw, "", "success");
    char raw_extra[PATH_MAX];
    format_text(raw_extra, sizeof(raw_extra), "%s/fulljobs-extra.raw", work);
    jq_transform(".jobs = [{\"name\":\"First-party performance readers\",\"status\":\"completed\",\"conclusion\":\"success\"}] + .jobs", full_raw, raw_extra);
    jobs_response(raw_extra, "9101", jobs_9101);
    coverage_case("9101", 1, NULL);
    expect_match(coverage_log, "nightly: invalid fact on line", "two readers' jobs are no coverage");
    expect_match(coverage_log, "::error title=Merge-queue coverage", "and says so");
    build_full_jobs(full_raw, "", "success");
    jq_transform(".jobs = [{\"name\":\"Tests on Ubuntu 26.04 (native, none, O3) / Vector row verdict (Clang 23, none, O3)\",\"status\":\"completed\",\"conclusion\":\"failure\"}] + .jobs", full_raw, raw_extra);
    jobs_response(raw_extra, "9106", jobs_9106);
    coverage_case("9106", 0, NULL);
    expect_line(coverage_log, "coverage\tcomplete", "a native plain verdict counts for nothing");
    build_full_jobs(full_raw, "", "success");
    jq_transform(".jobs = [{\"name\":\"Tests on Ubuntu 26.04 (x86-64, none, O3) / Tests on Ubuntu 26.04 (Clang 23, x86-64, none, O3, shard 1 of 4)\",\"status\":\"completed\",\"conclusion\":\"failure\"}] + .jobs", full_raw, raw_extra);
    jobs_response(raw_extra, "9103", jobs_9103);
    coverage_case("9103", 0, NULL);
    expect_line(coverage_log, "coverage\tcomplete", "a retired x86-64 row counts for nothing");
    build_full_jobs(full_raw, "", "success");
    jobs_response(full_raw, "9102", jobs_9102);
    char fail_marker[PATH_MAX];
    format_text(fail_marker, sizeof(fail_marker), "%s.1.fail", jobs_9102);
    write_file(fail_marker, "");
    coverage_case("9102", 0, NULL);
    expect_count(calls_log, "actions/runs/9102/jobs", 2, "a failed read is asked for again");
    char coverage_valid[PATH_MAX];
    format_text(coverage_valid, sizeof(coverage_valid), "%s/coverage-valid.json", work);
    build_full_jobs(full_raw, "", "success");
    jobs_response(full_raw, "9104", coverage_valid);
    jq_transform("range(0; .total_count; 8) as $first | .jobs = .jobs[$first:$first + 8]", coverage_valid, jobs_9104);
    coverage_case("9104", 0, NULL);
    expect_line(coverage_log, "coverage\tcomplete", "a complete two-page response qualifies");
    char* total_text = capture("jq -r .total_count '%s'", coverage_valid);
    size_t total_count = total_text != NULL ? (size_t)strtoull(total_text, NULL, 10) : 0;
    free(total_text);
    char facts_path[PATH_MAX];
    format_text(facts_path, sizeof(facts_path), "%s/coverage-9104/coverage-facts.tsv", work);
    if (count_nonempty_lines(facts_path) != total_count)
    {
        fail("every page reaches the predicate");
    }
    const char* page_mutations[] = {
        "del(.total_count)", ".total_count |= tostring", ".total_count = -1", ".total_count += 0.5",
        ".total_count = 65537", "del(.jobs)", ".jobs = {}", ".jobs[0].run_id = 42",
        ".jobs[0].id = .jobs[1].id", ".jobs[0].id |= tostring", ".jobs[0].name = 1",
        ".jobs[0].status = null", "del(.jobs[0].conclusion)", ".jobs[0].conclusion = false",
        "., {total_count: .total_count}", "(.jobs = .jobs[:8]), (.jobs = .jobs[8:] | .total_count += 1)"
    };
    for (size_t i = 0; i < sizeof(page_mutations) / sizeof(page_mutations[0]); i += 1)
    {
        jq_transform(page_mutations[i], coverage_valid, jobs_9104);
        coverage_case("9104", 1, NULL);
        if (nonempty_file(facts_path))
        {
            fail("malformed pages emitted facts: %s", page_mutations[i]);
        }
        expect_match(coverage_log, "(malformed|incomplete or inconsistent) nightly job pages", "malformed pages rejected");
    }
    truncate_file(jobs_9104);
    coverage_case("9104", 1, NULL);
    if (nonempty_file(facts_path))
    {
        fail("an empty page stream emitted facts");
    }
    build_full_jobs(full_raw, "no-auxiliary", "success");
    char failed_filter[] =
        ".jobs += ["
        "{\"name\":\"Auxiliary (build.yml) / Fresh, incremental, failed and switched builds (Clang 23, native) / Vector row verdict (regressions)\",\"status\":\"completed\",\"conclusion\":\"success\"},"
        "{\"name\":\"Auxiliary (build.yml) / build.sh\\u0027s now() under decimal points other than a period\",\"status\":\"completed\",\"conclusion\":\"failure\"}]";
    jq_transform(failed_filter, full_raw, raw_extra);
    char coverage_failed[PATH_MAX];
    format_text(coverage_failed, sizeof(coverage_failed), "%s/coverage-failed.json", work);
    jobs_response(raw_extra, "9105", coverage_failed);
    if (run("cp '%s' '%s'", coverage_failed, jobs_9105) != 0)
    {
        fail("cannot copy failed auxiliary fixture");
    }
    coverage_case("9105", 1, ",build,");
    expect_line(coverage_log, "auxiliary\tbuild\tcalled\ta job did not succeed\t2", "the complete listing exposes the failed auxiliary job");
    jq_transform(".jobs |= .[:-1]", coverage_failed, jobs_9105);
    coverage_case("9105", 1, ",build,");
    expect_match(coverage_log, "incomplete or inconsistent nightly job pages", "the omitted failed job cannot pass as a complete candidate");
    char facts_9105[PATH_MAX];
    format_text(facts_9105, sizeof(facts_9105), "%s/coverage-9105/coverage-facts.tsv", work);
    if (nonempty_file(facts_9105))
    {
        fail("a truncated listing emitted qualifying facts");
    }
    expect_count(calls_log, "actions/runs/9105/jobs", 2, "an inconsistent listing is asked for again");
    char queue_base[] = "0000000000000000000000000000000000000007";
    char qsha1[64], qsha2[64], qsha3[64], qsha4[64], qsha5[64], qsha6[64], qsha7[64], qsha8[64], qsha9[64];
    format_text(qsha1, sizeof(qsha1), "0000000000000000000000000000000000000001");
    format_text(qsha2, sizeof(qsha2), "0000000000000000000000000000000000000002");
    format_text(qsha3, sizeof(qsha3), "0000000000000000000000000000000000000003");
    format_text(qsha4, sizeof(qsha4), "0000000000000000000000000000000000000004");
    format_text(qsha5, sizeof(qsha5), "0000000000000000000000000000000000000005");
    format_text(qsha6, sizeof(qsha6), "0000000000000000000000000000000000000006");
    format_text(qsha7, sizeof(qsha7), "0000000000000000000000000000000000000007");
    format_text(qsha8, sizeof(qsha8), "0000000000000000000000000000000000000008");
    format_text(qsha9, sizeof(qsha9), "0000000000000000000000000000000000000009");
    char* qbranch = NULL;
    FILE* queue_file = fopen(format_alloc("%s/runs-merge_group.json", fixtures), "wb");
    fputs("{\"workflow_runs\":[", queue_file);
    for (int id = 9200; id <= 9207; id += 1)
    {
        int index = id - 9200;
        const char* branch = "main";
        char branch_buf[256];
        if (id != 9206)
        {
            format_text(branch_buf, sizeof(branch_buf), "gh-readonly-queue/main/pr-%d-%s", index <= 5 ? index + 1 : index + 1, queue_base);
            branch = branch_buf;
        }
        const char* sha = id == 9200 ? qsha1 : id == 9201 ? qsha2 : id == 9202 ? qsha3 : id == 9203 ? qsha4 : id == 9204 ? qsha5 : id == 9205 ? qsha6 : id == 9206 ? qsha7 : qsha8;
        fprintf(queue_file, "{\"id\":%d,\"head_branch\":\"%s\",\"head_sha\":\"%s\"}%s", id, branch, sha, id == 9207 ? "" : ",");
    }
    fputs("]}\n", queue_file);
    fclose(queue_file);
    (void)qbranch;
    char* ref_path = format_alloc("%s/queue-ref-pr-1-%s.json", fixtures, queue_base);
    write_file(ref_path, format_alloc("{\"object\":{\"sha\":\"%s\"}}\n", qsha1)); free(ref_path);
    ref_path = format_alloc("%s/queue-ref-pr-2-%s.json", fixtures, queue_base);
    write_file(ref_path, format_alloc("{\"object\":{\"sha\":\"%s\"}}\n", qsha2)); free(ref_path);
    ref_path = format_alloc("%s/queue-ref-pr-5-%s.json", fixtures, queue_base);
    write_file(ref_path, format_alloc("{\"object\":{\"sha\":\"%s\"}}\n", qsha9)); free(ref_path);
    ref_path = format_alloc("%s/queue-ref-pr-6-%s.json", fixtures, queue_base);
    write_file(ref_path, format_alloc("{\"object\":{\"sha\":\"%s\"}}\n", qsha6)); free(ref_path);
    ref_path = format_alloc("%s/queue-ref-pr-6-%s.json.1.fail", fixtures, queue_base);
    write_file(ref_path, ""); free(ref_path);
    char* compare_path = format_alloc("%s/compare-%s.json", fixtures, qsha3);
    write_file(compare_path, "{\"status\":\"behind\"}\n"); free(compare_path);
    compare_path = format_alloc("%s/compare-%s.json", fixtures, qsha4);
    write_file(compare_path, "{\"status\":\"ahead\"}\n"); free(compare_path);
    compare_path = format_alloc("%s/compare-%s.json", fixtures, qsha5);
    write_file(compare_path, "{\"status\":\"diverged\"}\n"); free(compare_path);
    compare_path = format_alloc("%s/compare-%s.json", fixtures, qsha8);
    write_file(compare_path, "{\"status\":\"behind\"}\n"); free(compare_path);
    write_file(format_alloc("%s/uncancellable-9207", fixtures), "");
    truncate_file(calls_log);
    truncate_file(summary_path);
    run("rm -f '%s'/count-*", fixtures);
    env_clear();
    env_add("GITHUB_RUN_ID", "9200");
    char stale_out[PATH_MAX];
    format_text(stale_out, sizeof(stale_out), "%s/stale.out", work);
    char stale_dir[PATH_MAX];
    format_text(stale_dir, sizeof(stale_dir), "%s/stale", work);
    int stale_status = run_env(root, format_alloc("BUSTER_SOURCE_ROOT='%s' '%s' stale '%s' > '%s' 2>&1", root, worker_bin, stale_dir, stale_out));
    if (stale_status != 1)
    {
        fail("a refused cancel fails the stale job (status %d)", stale_status);
    }
    expect_line(calls_log, "api -X POST repos/buster14a/buster/actions/runs/9202/cancel", "a dropped candidate's run is cancelled");
    expect_line(calls_log, "api -X POST repos/buster14a/buster/actions/runs/9204/cancel", "a candidate rebuilt on the same base: its old run is cancelled");
    expect_count(calls_log, "/cancel$", 3, "only the invalidated candidates are cancelled");
    expect_line(stale_out, "kept\t9200\tthis run", "this run is kept");
    expect_line(stale_out, "kept\t9201\tits candidate is queued", "a queued candidate is kept");
    expect_line(stale_out, "kept\t9203\tit merged", "a merged candidate is kept");
    expect_line(stale_out, "kept\t9205\tits branch is unknown", "a failed branch read cancels nothing");
    expect_line(stale_out, "kept\t9206\tits branch is unknown", "a run on another branch is kept");
    expect_line(stale_out, "not cancelled\t9207", "a refused cancel is reported");
    expect_match(summary_path, "Invalidated merge-queue candidates", "the summary lists them");
    expect_count(calls_log, "git/ref/heads/gh-readonly-queue", 6, "each candidate's branch is read once");
    remove_file(format_alloc("%s/uncancellable-9207", fixtures));
    run("rm -f '%s'/count-*", fixtures);
    char stale_dir2[PATH_MAX];
    format_text(stale_dir2, sizeof(stale_dir2), "%s/stale-2", work);
    env_clear();
    env_add("GITHUB_RUN_ID", "9200");
    if (run_env(root, format_alloc("BUSTER_SOURCE_ROOT='%s' '%s' stale '%s' > '%s' 2>&1", root, worker_bin, stale_dir2, stale_out)) != 0)
    {
        fail("the stale job passes once every cancel does");
    }
    expect_match(stale_out, "Cancelled 3 invalidated candidate runs; 0 cancels failed", "and counts them");
    remove_file(format_alloc("%s/runs-merge_group.json", fixtures));
    char window_script[PATH_MAX];
    format_text(window_script, sizeof(window_script), "%s/window-step.sh", work);
    char workflow_path[PATH_MAX];
    format_text(workflow_path, sizeof(workflow_path), "%s/.github/workflows/9700x.yml", root);
    if (run("awk '/^      - name: Admit nightly work inside the Europe\\/Madrid window, holding the lock$/ { step = 1 }\n"
            "    step && /^        run: \\|$/ { body = 1; next }\n"
            "    body && /^      - name: / { exit }\n"
            "    body { sub(/^          /, \"\"); print }' '%s' > '%s'", workflow_path, window_script) != 0)
    {
        fail("cannot extract window step");
    }
    expect_match(window_script, "WINDOW_DEADLINE", "the window step is found in the workflow");
    char clock_dir[PATH_MAX];
    char clock_date[PATH_MAX];
    format_text(clock_dir, sizeof(clock_dir), "%s/clock", work);
    format_text(clock_date, sizeof(clock_date), "%s/date", clock_dir);
    run("mkdir -p '%s'", clock_dir);
    if (!write_executable(clock_date, "#!/bin/sh\nprintf \"%s\\n\" \"$FAKE_NOW\"\n"))
    {
        fail("cannot write date stand-in");
    }
    char* start_epoch = madrid("2026-11-04 02:00");
    char* deadline_epoch = madrid("2026-11-04 08:00");
    long long start_num = strtoll(start_epoch, NULL, 10);
    long long deadline_num = strtoll(deadline_epoch, NULL, 10);
    char* path_value = getenv("PATH");
    char* clock_path = format_alloc("%s:%s", clock_dir, path_value != NULL ? path_value : "");
    char numbuf[32];
    #define WINDOW_CASE(now_num, start_s, deadline_s, override_s, bound_s) \
        do { \
            char fake_now_buf[32]; \
            format_text(fake_now_buf, sizeof(fake_now_buf), "%lld", (long long)(now_num)); \
            truncate_file(output_path); \
            env_clear(); \
            env_add("FAKE_NOW", fake_now_buf); \
            env_add("WINDOW_START", start_s); \
            env_add("WINDOW_DEADLINE", deadline_s); \
            env_add("WINDOW_OVERRIDE", override_s); \
            env_add("BOUND", bound_s); \
            env_add("PATH", clock_path); \
            window_status = run_env(root, format_alloc("bash '%s' > /dev/null", window_script)); \
        } while (0)
    int window_status = 0;
    (void)numbuf;
    WINDOW_CASE(start_num + 600, start_epoch, deadline_epoch, "false", "25");
    if (window_status != 0) fail("the window step admits inside the window");
    expect_output_line("window=open", "and says so");
    WINDOW_CASE(deadline_num - 20 * 60, start_epoch, deadline_epoch, "false", "25");
    if (window_status == 0) fail("a lock taken at 07:40 admitted a 25-minute bound");
    expect_output_line("window=closed", "a lock taken too late closes the window");
    WINDOW_CASE(deadline_num + 3600, start_epoch, deadline_epoch, "false", "25");
    if (window_status == 0) fail("a lock taken after 08:00 admitted");
    WINDOW_CASE(start_num - 60, start_epoch, deadline_epoch, "false", "25");
    if (window_status == 0) fail("a lock taken before 02:00 admitted");
    WINDOW_CASE(start_num + 600, "", "", "false", "25");
    if (window_status == 0) fail("missing instants admitted");
    WINDOW_CASE(deadline_num + 3600, start_epoch, deadline_epoch, "true", "25");
    if (window_status != 0) fail("an override admits after the lock");
    #undef WINDOW_CASE
    free(clock_path);
    char identity_step[PATH_MAX];
    format_text(identity_step, sizeof(identity_step), "%s/identity-step.sh", work);
    // The step's command, which both 9700X jobs have, on the stand-in cpuinfo.
    if (run("test \"$(grep -cx '          \"$RUNNER_TEMP/host-identity\"' '%s')\" -eq 2 && "
            "clang -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing src/buster/tools/ci/host-identity.c -o '%s/host-identity' && "
            "printf '%%s\\n' \"'%s/host-identity' --cpuinfo '%s/cpuinfo'\" > '%s'", workflow_path, work, work, work, identity_step) != 0)
    {
        fail("the workflow records no host identity, or its tool does not build");
    }
    write_file(format_alloc("%s/cpuinfo", work), "model name\t: AMD Ryzen 7 9700X\nmicrocode\t: 0xb404023\n");
    char identity_bin[PATH_MAX];
    format_text(identity_bin, sizeof(identity_bin), "%s/identity-bin", work);
    run("mkdir -p '%s'", identity_bin);
    write_executable(format_alloc("%s/uname", identity_bin),
        "#!/bin/sh\ncase \"$1\" in -s) echo Linux ;; -m) echo x86_64 ;; *) echo 6.17.1-arch1 ;; esac\n");
    write_executable(format_alloc("%s/getconf", identity_bin),
        "#!/bin/sh\necho glibc 2.42\n");
    char runtime_dir[PATH_MAX];
    format_text(runtime_dir, sizeof(runtime_dir), "%s/runtime", work);
    run("mkdir -p '%s/include'", runtime_dir);
    write_file(format_alloc("%s/libc.a", runtime_dir), "static runtime\n");
    write_file(format_alloc("%s/crt1.o", runtime_dir), "startup object\n");
    write_file(format_alloc("%s/include/stdio.h", runtime_dir), "#define VERSION 1\n");
    char* runtime_real = capture("readlink -f '%s'", runtime_dir);
    setenv("FAKE_RUNTIME", runtime_real, 1);
    char pacman_script[PATH_MAX];
    format_text(pacman_script, sizeof(pacman_script), "%s/pacman", identity_bin);
    if (!write_executable(pacman_script,
        "#!/bin/sh\n"
        "operation=$1\n"
        "shift\n"
        "if [ \"${1:-}\" = --color ]; then shift 2; fi\n"
        "case \"$operation\" in\n"
        "    -Q) printf '%s\\n' \"${FAKE_VERSIONS:-gcc 15.2.1-1}\" \"binutils 2.45-1\" \"glibc 2.42-1\" ;;\n"
        "    -Qo)\n"
        "        if [ \"${FAKE_PACMAN:-}\" = ownership-fails ]; then\n"
        "            echo 'error: could not open database' >&2\n"
        "            exit 1\n"
        "        fi\n"
        "        status=0\n"
        "        for file in \"$@\"; do\n"
        "            case \"$file\" in\n"
        "                \"$FAKE_RUNTIME\"/*)\n"
        "                    if [ \"${FAKE_PACMAN:-}\" = ownership-unanswered ] && [ \"$file\" = \"$FAKE_RUNTIME/crt1.o\" ]; then continue; fi\n"
        "                    if [ \"${FAKE_PACMAN:-}\" = ownership-other-version ]; then\n"
        "                        echo \"$file is owned by glibc 2.42-2\"\n"
        "                    else\n"
        "                        echo \"$file is owned by glibc 2.42-1\"\n"
        "                    fi ;;\n"
        "                *) echo \"error: No package owns $file\" >&2; status=1 ;;\n"
        "            esac\n"
        "        done\n"
        "        exit \"$status\" ;;\n"
        "    -Ql)\n"
        "        for package in \"$@\"; do\n"
        "            if [ \"$package\" = glibc ]; then\n"
        "                printf 'glibc %s\\n' \"$FAKE_RUNTIME/\"\n"
        "                if [ \"${FAKE_PACMAN:-}\" != listing-omits ]; then printf 'glibc %s\\n' \"$FAKE_RUNTIME/libc.a\"; fi\n"
        "                printf 'glibc %s\\n' \"$FAKE_RUNTIME/crt1.o\" \"$FAKE_RUNTIME/include/\"\n"
        "                if [ \"${FAKE_PACMAN:-}\" = listing-fails ]; then\n"
        "                    echo 'error: could not read the files of glibc' >&2\n"
        "                    exit 1\n"
        "                fi\n"
        "                printf 'glibc %s\\n' \"$FAKE_RUNTIME/include/stdio.h\"\n"
        "            fi\n"
        "        done\n"
        "        if [ \"${FAKE_PACMAN:-}\" = listing-warns ]; then echo 'warning: glibc: the files list is damaged' >&2; fi ;;\n"
        "    *) exit 1 ;;\n"
        "esac\n"))
    {
        fail("cannot write pacman fixture");
    }
    char gcc_script[PATH_MAX];
    format_text(gcc_script, sizeof(gcc_script), "%s/gcc", identity_bin);
    if (!write_executable(gcc_script,
        format_alloc("#!/bin/sh\ncase \"$1\" in\n    -dumpfullversion) echo 15.2.1 ;;\n"
                     "    -print-file-name=libc.a) echo \"%s/libc.a\" ;;\n    -print-file-name=crt1.o) echo \"%s/crt1.o\" ;;\n"
                     "    -print-file-name=*) echo \"$1\" | sed 's/^-print-file-name=//' ;;\n"
                     "    *) echo \"$1\" | sed \"s/^-print-prog-name=//\" ;;\nesac\n", runtime_dir, runtime_dir)))
    {
        fail("cannot write gcc fixture");
    }
    write_file(format_alloc("%s/objdump", identity_bin), "#!/bin/sh\necho \"GNU objdump 2.45\"\n");
    run("chmod +x '%s'/*", identity_bin);
    env_clear();
    char* first_identity = identity_get(identity_step);
    if (!regex_whole(first_identity, "^9700X/6\\.17\\.1-arch1/0xb404023/gcc-15\\.2\\.1/glibc_2\\.42/sw-[0-9a-f]{16}$"))
    {
        fail("the host identity has every component: %s", first_identity);
    }
    env_clear();
    char* repeat_identity = identity_get(identity_step);
    if (strcmp(repeat_identity, first_identity) != 0)
    {
        fail("the host identity is deterministic");
    }
    free(repeat_identity);
    write_file(format_alloc("%s/objdump", identity_bin), "#!/bin/sh\necho \"GNU objdump 2.45\"\n# rebuilt\n");
    env_clear();
    char* second_identity = identity_get(identity_step);
    if (!regex_whole(second_identity, "^9700X/6\\.17\\.1-arch1/0xb404023/gcc-15\\.2\\.1/glibc_2\\.42/sw-") ||
        strcmp(second_identity, first_identity) == 0)
    {
        fail("a replaced objdump of the same version changes the identity");
    }
    write_file(format_alloc("%s/libc.a", runtime_dir), "static runtime, rebuilt\n");
    env_clear();
    char* runtime_identity = identity_get(identity_step);
    if (!regex_whole(runtime_identity, "^9700X/6\\.17\\.1-arch1/0xb404023/gcc-15\\.2\\.1/glibc_2\\.42/sw-") ||
        strcmp(runtime_identity, second_identity) == 0)
    {
        fail("a changed libc.a changes the identity");
    }
    write_file(format_alloc("%s/include/stdio.h", runtime_dir), "#define VERSION 2\n");
    env_clear();
    char* header_identity = identity_get(identity_step);
    if (strcmp(header_identity, runtime_identity) == 0)
    {
        fail("a changed header changes the identity");
    }
    env_clear();
    env_add("FAKE_VERSIONS", "gcc 15.2.1-2");
    char* third_identity = identity_get(identity_step);
    if (strcmp(third_identity, header_identity) == 0 || strcmp(third_identity, first_identity) == 0)
    {
        fail("a package rebuilt under the same GCC version changes the identity");
    }
    env_clear();
    char* restored_identity = identity_get(identity_step);
    if (strcmp(restored_identity, header_identity) != 0)
    {
        fail("the database answering completely again gives the identity back");
    }
    free(restored_identity);
    write_file(format_alloc("%s/include/stdio.h", runtime_dir), "#define VERSION 3\n");
    const char* pacman_failures[][2] = {
        { "listing-fails", "the owners file listing failed" },
        { "listing-warns", "the owners file listing failed" },
        { "listing-omits", "the owners file listing omits files attributed to them" },
        { "ownership-fails", "the ownership query did not account for every file" },
        { "ownership-unanswered", "the ownership query did not account for every file" },
        { "ownership-other-version", "an owner at another version than -Q lists" }
    };
    for (size_t i = 0; i < 6; i += 1)
    {
        env_clear();
        env_add("FAKE_PACMAN", pacman_failures[i][0]);
        char* failed_identity = identity_get(identity_step);
        if (failed_identity[0] != 0)
        {
            fail("an incomplete package database (%s) leaves no identity", pacman_failures[i][0]);
        }
        free(failed_identity);
        char expected_warning[512];
        format_text(expected_warning, sizeof(expected_warning), "(software: %s)", pacman_failures[i][1]);
        if (!file_contains(format_alloc("%s/identity.log", work), expected_warning))
        {
            fail("warned wrong reason: %s", pacman_failures[i][1]);
        }
    }
    env_clear();
    char* changed_identity = identity_get(identity_step);
    if (changed_identity[0] == 0 || strcmp(changed_identity, header_identity) == 0)
    {
        fail("the header changed while the database failed changes the identity");
    }
    const char* hardware_jobs[] = { "benchmark-prepare", "benchmark-blocks" };
    for (size_t i = 0; i < 2; i += 1)
    {
        char sequence[PATH_MAX];
        format_text(sequence, sizeof(sequence), "%s/sequence-%s", work, hardware_jobs[i]);
        run("mkdir -p '%s/bin'", sequence);
        const char* bound = strcmp(hardware_jobs[i], "benchmark-blocks") == 0 ? "14" : "25";
        if (run("awk -v out='%s' -v key='  %s:' '$0 == key { job = 1; next } job && /^  [a-z]/ { exit }\n"
                "    job && /^      - name: / { body = 0; steps += 1; if (steps > 2) exit; file = sprintf(\"%%s/step-%%02d.sh\", out, steps) }\n"
                "    job && steps && /^        run: \\|$/ { body = 1; next }\n"
                "    job && body && /^          / { line = $0; sub(/^          /, \"\", line); print line > file; next }\n"
                "    job && body && /^$/ { print \"\" > file }' '%s'", sequence, hardware_jobs[i], workflow_path) != 0)
        {
            fail("cannot extract %s steps", hardware_jobs[i]);
        }
        DIR* seq_dir = opendir(sequence);
        size_t step_files = 0;
        if (seq_dir != NULL)
        {
            struct dirent* entry = readdir(seq_dir);
            while (entry != NULL)
            {
                if (strncmp(entry->d_name, "step-", 5) == 0 && strstr(entry->d_name, ".sh") != NULL)
                {
                    step_files += 1;
                }
                entry = readdir(seq_dir);
            }
            closedir(seq_dir);
        }
        if (step_files != 2)
        {
            fail("%s starts with the host check and the window", hardware_jobs[i]);
        }
        const char* wrapper_tools[] = { "pacman", "sha256sum" };
        char* old_path_value = getenv("PATH");
        for (size_t t = 0; t < 2; t += 1)
        {
            char tool_path[PATH_MAX];
            format_text(tool_path, sizeof(tool_path), "%s/bin/%s", sequence, wrapper_tools[t]);
            char* content = format_alloc(
                "#!/bin/sh\nprintf \"%%s\\n\" \"%s $*\" >> \"%s/work.log\"\nPATH=\"%s/identity-bin:%s\" exec %s \"$@\"\n",
                wrapper_tools[t], sequence, work, old_path_value != NULL ? old_path_value : "", wrapper_tools[t]);
            if (!write_executable(tool_path, content))
            {
                fail("cannot write wrapper tool");
            }
        }
        char fake_now[32];
        long long epoch_num = strtoll(deadline_epoch, NULL, 10) + 600;
        format_text(fake_now, sizeof(fake_now), "%lld", epoch_num);
        sequence_case_run(sequence, start_epoch, deadline_epoch, bound, fake_now);
        expect_output_line("window=closed", "a job that took the lock after 08:00 refuses");
        char work_log[PATH_MAX];
        format_text(work_log, sizeof(work_log), "%s/work.log", sequence);
        if (nonempty_file(work_log))
        {
            fail("and queries no package and hashes nothing first");
        }
        epoch_num = strtoll(start_epoch, NULL, 10) + 600;
        format_text(fake_now, sizeof(fake_now), "%lld", epoch_num);
        sequence_case_run(sequence, start_epoch, deadline_epoch, bound, fake_now);
        expect_output_line("window=open", "a job inside the window is admitted");
    }
    chmod(format_alloc("%s/crt1.o", runtime_dir), 000);
    if (getuid() != 0)
    {
        env_clear();
        char* unreadable_identity = identity_get(identity_step);
        if (unreadable_identity[0] != 0)
        {
            fail("an unreadable runtime file leaves no identity");
        }
        free(unreadable_identity);
        if (!file_contains(format_alloc("%s/identity.log", work), "(software: a file that can't be hashed)"))
        {
            fail("and the warning says why");
        }
    }
    chmod(format_alloc("%s/crt1.o", runtime_dir), 0644);
    write_file(pacman_script, "#!/bin/sh\nexit 1\n");
    run("chmod +x '%s'", pacman_script);
    env_clear();
    char* missing_db_identity = identity_get(identity_step);
    if (missing_db_identity[0] != 0)
    {
        fail("without a package database no identity is recorded");
    }
    free(missing_db_identity);
    if (!file_contains(format_alloc("%s/identity.log", work), "(software: no package database)"))
    {
        fail("and the warning says why");
    }
    char native_step[PATH_MAX];
    format_text(native_step, sizeof(native_step), "%s/native-step.sh", work);
    if (run("awk '/^        id: native$/ { step = 1 }\n"
            "    step && /^        run: \\|$/ { body = 1; next }\n"
            "    body && /^      - name: / { exit }\n"
            "    body { sub(/^          /, \"\"); print }' '%s' > '%s'", workflow_path, native_step) != 0)
    {
        fail("cannot extract native step");
    }
    char native_bin[PATH_MAX];
    char taskset[PATH_MAX];
    format_text(native_bin, sizeof(native_bin), "%s/native-bin", work);
    format_text(taskset, sizeof(taskset), "%s/taskset", native_bin);
    run("mkdir -p '%s'", native_bin);
    if (!write_executable(taskset,
        "#!/bin/sh\ntest \"$*\" = '-c 0-7 measured-compiler parallel --github --jobs 8 --timeout 600' || exit 2\n"
        "cat > \"$OBSERVED_SUITE\"\nexit \"$FIXTURE_STATUS\"\n"))
    {
        fail("cannot write taskset stand-in");
    }
    const char* modes[] = { "smoke", "run" };
    for (size_t m = 0; m < 2; m += 1)
    {
        const char* suite = strcmp(modes[m], "smoke") == 0 ? "src/buster/tools/ci/znver5-smoke.tests" : "src/buster/tools/ci/correctness.tests";
        for (int expected = 0; expected <= 1; expected += 1)
        {
            truncate_file(output_path);
            char observed[PATH_MAX];
            format_text(observed, sizeof(observed), "%s/observed.tests", work);
            env_clear();
            env_add("OBSERVED_SUITE", observed);
            env_add("BUSTER_COMPILER", "measured-compiler");
            char status_text[8];
            format_text(status_text, sizeof(status_text), "%d", expected);
            env_add("FIXTURE_STATUS", status_text);
            env_add("PATH", format_alloc("%s:%s", native_bin, getenv("PATH") != NULL ? getenv("PATH") : ""));
            env_add("NATIVE_MODE", modes[m]);
            int result = run_env(root, format_alloc("bash -eo pipefail '%s' > /dev/null", native_step));
            if (!files_equal(observed, suite))
            {
                fail("%s selected the wrong inventory", modes[m]);
            }
            if (result != expected)
            {
                fail("%s lost the suite exit status", modes[m]);
            }
            expect_output_line("native=started", "both inventories record their start");
            if (expected == 0)
            {
                expect_output_line("native=passed", "the suite passed");
            }
            else
            {
                expect_no_match(output_path, "^native=passed", "the failed suite cannot qualify measurements");
            }
        }
    }
    truncate_file(output_path);
    env_clear();
    env_add("RECORD_REPOSITORY", "1421805693");
    env_add("RECORD_RUN", "41");
    env_add("RECORD_ATTEMPT", "1");
    env_add("RECORD_EVENT", "workflow_dispatch");
    env_add("RECORD_DISPATCH_PURPOSE", "backlog");
    env_add("RECORD_REQUEST", "20261104.9.1.admit");
    env_add("RECORD_MODE", "on");
    env_add("RECORD_CODE", "true");
    env_add("RECORD_MEASURE", ",link,");
    env_add("CHANGES_OUTPUTS", "{\"code\":\"true\",\"baselines\":\"true\",\"foreign\":\"false\",\"measure\":\",link,\"}");
    env_add("RECORD_CHANGES_RESULT", "success");
    env_add("RECORD_EVIDENCE_RESULT", "success");
    env_add("RECORD_SCOPE", "plain");
    env_add("RECORD_HOSTED", "reused");
    env_add("RECORD_HOSTED_SOURCE", "40");
    env_add("RECORD_NATIVE_EVIDENCE", "smoke");
    env_add("RECORD_NATIVE_SOURCE", "40");
    env_add("RECORD_HARDWARE", "admit");
    env_add("RECORD_HARDWARE_REASON", "admitted");
    env_add("RECORD_TEST_RESULT", "skipped");
    env_add("RECORD_FUZZ_RESULT", "skipped");
    env_add("RECORD_BENCHMARK_RESULT", "success");
    env_add("RECORD_WINDOW", "open");
    env_add("RECORD_NATIVE", "passed");
    env_add("RECORD_HOST", "9700X/6.17/0xb40/gcc-15/glibc_2.42/sw-0123456789abcdef");
    char record_job[PATH_MAX];
    format_text(record_job, sizeof(record_job), "%s/record-job", work);
    if (run_env(root, format_alloc("BUSTER_SOURCE_ROOT='%s' '%s' record '%s' > /dev/null", root, worker_bin, record_job)) != 0)
    {
        fail("record job failed");
    }
    expect_output_line("outcome=complete", "a backlog run that measured is complete");
    char record_tsv[PATH_MAX];
    format_text(record_tsv, sizeof(record_tsv), "%s/record.tsv", record_job);
    expect_line(record_tsv, "native_evidence\tsmoke", "a smoke run identifies its native inventory");
    expect_line(record_tsv, "native_source\t40", "a smoke run cites the full hosted source");
    expect_line(record_tsv, "gates\tbaselines", "the record names the selector's true outputs");
    expect_line(record_tsv, "corpus\t-", "the record names no frozen corpus");
    char candidate[PATH_MAX];
    format_text(candidate, sizeof(candidate), "%s/candidate", work);
    run("git init -q -b main '%s'", candidate);
    const char* candidate_files[] = {
        ".github/workflows/9700x.yml", "src/buster/tools/ci/changes.c", "src/buster/tools/ci/correctness.tests", "src/buster/tools/ci/setup-benchpress.c"
    };
    for (size_t i = 0; i < 4; i += 1)
    {
        char* directory = format_alloc("%s/%s", candidate, candidate_files[i]);
        char* slash = strrchr(directory, '/');
        *slash = 0;
        run("mkdir -p '%s'", directory);
        char* source = format_alloc("%s/%s", root, candidate_files[i]);
        if (run("cp '%s' '%s/%s'", source, candidate, candidate_files[i]) != 0)
        {
            fail("cannot copy candidate file");
        }
        free(source);
        free(directory);
    }
    run("git -C '%s' add -A && git -C '%s' -c user.name=t -c user.email=t@example.com commit -q -m base",
        candidate, candidate);
    char* candidate_base = rev_parse(candidate, "HEAD");
    run("git -C '%s' checkout -q -b pull", candidate);
    char* change_path = format_alloc("%s/src/buster/tools/ci/correctness.tests", candidate);
    {
        char* data = slurp(change_path);
        char* appended = format_alloc("%schange\n", data != NULL ? data : "");
        write_file(change_path, appended);
        free(appended);
        free(data);
    }
    free(change_path);
    run("git -C '%s' -c user.name=t -c user.email=t@example.com commit -q -am pull", candidate);
    char* candidate_head = rev_parse(candidate, "HEAD");
    run("git -C '%s' checkout -q main && git -C '%s' -c user.name=t -c user.email=t@example.com merge -q --no-ff -m 'Merge pull request #7' pull", candidate, candidate);
    queue_record_command("success", "success", "success");
    expect_output_line("outcome=deferred", "a candidate the aggregate passed is deferred to the window");
    char queue_tsv[PATH_MAX];
    format_text(queue_tsv, sizeof(queue_tsv), "%s/queue-record/record.tsv", work);
    expect_line(queue_tsv, "purpose\tqueue", "its record is a queue record");
    expect_line(queue_tsv, "coverage\tnone", "that measures nothing");
    char parent_line[256];
    format_text(parent_line, sizeof(parent_line), "parent\t%s", candidate_base);
    expect_line(queue_tsv, parent_line, "with its base");
    char head_line[256];
    format_text(head_line, sizeof(head_line), "pr_head\t%s", candidate_head);
    expect_line(queue_tsv, head_line, "and its pull request's head");
    expect_line(queue_tsv, "gates\tperformance", "and the profile's one gate");
    queue_record_command("success", "success", "failure");
    expect_output_line("outcome=interrupted", "a candidate the aggregate failed is no pass, even with its tests green");
    queue_record_command("success", "skipped", "success");
    expect_output_line("outcome=deferred", "the aggregate decides whether the fuzz campaigns had to run");
    queue_record_command("failure", "success", "failure");
    expect_output_line("outcome=blocked-hosted", "a candidate whose tests failed is blocked");
    if (run("'%s' harvest --ledger /dev/null --facts /dev/null --states /dev/null --list 2> /dev/null", nightly_bin) == 0)
    {
        fail("an empty state list was accepted");
    }
    char coordinator_log[PATH_MAX];
    format_text(coordinator_log, sizeof(coordinator_log), "%s/coordinate.log", work);
    const char* none_pending = "buster-nightly-pending-1 0";
    char* now_2210 = madrid("2026-11-03 22:10");
    char* now_0410 = madrid("2026-11-04 04:10");
    truncate_file(calls_log);
    run("rm -f '%s'/runs-head-*.json", fixtures);
    char dry_dir[PATH_MAX];
    format_text(dry_dir, sizeof(dry_dir), "%s/dry", work);
    env_clear();
    env_add("GITHUB_RUN_ID", "9100");
    env_add("NIGHTLY_NOW", now_2210);
    run_coordinator(dry_dir, "prepare", "dry-run");
    char dry_states[PATH_MAX];
    char dry_report[PATH_MAX];
    char dry_plan[PATH_MAX];
    format_text(dry_states, sizeof(dry_states), "%s/states.tsv", dry_dir);
    format_text(dry_report, sizeof(dry_report), "%s/report.md", dry_dir);
    format_text(dry_plan, sizeof(dry_plan), "%s/plan.tsv", dry_dir);
    char* epoch_parent = rev_parse(history, format_alloc("%s^1", epoch_hash));
    char expected_state[512];
    format_text(expected_state, sizeof(expected_state), "state\t%s\t%s\t1793700100", epoch_hash, epoch_parent);
    expect_line(dry_states, expected_state, "the epoch is the first state");
    expect_line(dry_states, "worker-window\t4\t7", "historical workers retain their 04:00-07:00 declaration");
    expect_line(dry_states, "worker-window\t2\t8", "later workers declare the expanded window");
    expect_line(dry_states, "worker-probes\t0", "historical workers measure no probes");
    expect_line(dry_states, "worker-probes\t1", "later workers declare that they measure probes");
    expect_line(dry_states, "worker-blocks\t-", "workers from before the campaigns declare no blocks");
    expect_line(dry_states, "worker-blocks\tmachine,object,backend,wavefront", "each state carries its own commit's campaign blocks");
    char windows_dir[PATH_MAX];
    format_text(windows_dir, sizeof(windows_dir), "%s/worker-windows", dry_dir);
    {
        DIR* dir = opendir(windows_dir);
        size_t tsv_count = 0;
        if (dir != NULL)
        {
            struct dirent* entry = readdir(dir);
            while (entry != NULL)
            {
                size_t length = strlen(entry->d_name);
                if (length > 4 && strcmp(entry->d_name + length - 4, ".tsv") == 0)
                {
                    tsv_count += 1;
                }
                entry = readdir(dir);
            }
            closedir(dir);
        }
        if (tsv_count != 2)
        {
            fail("worker metadata is cached once per source blob");
        }
    }
    expect_no_match(dry_states, inside_hash, "a merged branch's own commits are not states");
    expect_match(dry_report, "\\| not-required \\| 1 \\|", "the documentation change needs nothing");
    char* pattern = format_alloc("^would-dispatch\tsnapshot\tdefer\t%s\t20261104\\.9100\\.1\\.defer\t%s\t-$", head_hash, head_hash);
    expect_match(dry_plan, pattern, "the dry run would prepare the snapshot");
    free(pattern);
    pattern = format_alloc("^would-dispatch\tbacklog\tdefer\t%s\t", epoch_hash);
    expect_match(dry_plan, pattern, "and the oldest states' hosted rows");
    free(pattern);
    expect_line(dry_plan, "done\tdry run", "and does nothing");
    expect_no_match(calls_log, "^workflow run|-X POST|-X DELETE", "a dry run writes nothing");
    expect_output_line("window=closed", "a dry run never waits for the window");
    char expected_snapshot[256];
    format_text(expected_snapshot, sizeof(expected_snapshot), "snapshot=%s", head_hash);
    expect_output_line(expected_snapshot, "the cycle pins main's head");
    char expected_pending[256];
    format_text(expected_pending, sizeof(expected_pending), "pending=%s", none_pending);
    expect_output_line(expected_pending, "and hands over a valid empty list of pending dispatches");
    char performance_git[PATH_MAX];
    format_text(performance_git, sizeof(performance_git), "%s/performance.git", work);
    run("git init -q --bare '%s'", performance_git);
    char published_dir[PATH_MAX];
    format_text(published_dir, sizeof(published_dir), "%s/published", work);
    env_clear();
    env_add("GITHUB_RUN_ID", "9110");
    env_add("NIGHTLY_NOW", now_2210);
    env_add("NIGHTLY_PUBLICATION_TOKEN", "token");
    env_add("NIGHTLY_PERFORMANCE_REMOTE", performance_git);
    run_coordinator(published_dir, "prepare", "dry-run");
    expect_match(coordinator_log, "The ledger is published", "the ledger is published");
    if (run("git -C '%s' cat-file -e nightly-ledger:nightly/main-coverage.tsv", performance_git) != 0 ||
        run("git -C '%s' cat-file -e nightly-ledger:nightly/reports/2026-11-04.md", performance_git) != 0)
    {
        fail("the published branch holds the ledger and report");
    }
    char refusing_git[PATH_MAX];
    format_text(refusing_git, sizeof(refusing_git), "%s/refusing.git", work);
    run("git init -q --bare '%s'", refusing_git);
    char* hook = format_alloc("%s/hooks/pre-receive", refusing_git);
    write_executable(hook,
        "#!/bin/sh\necho \"remote: Permission to buster14a/buster-performance.git denied\" >&2\nexit 1\n");
    free(hook);
    char refused_dir[PATH_MAX];
    format_text(refused_dir, sizeof(refused_dir), "%s/refused", work);
    env_clear();
    env_add("GITHUB_RUN_ID", "9111");
    env_add("NIGHTLY_NOW", now_2210);
    env_add("NIGHTLY_PUBLICATION_TOKEN", "token");
    env_add("NIGHTLY_PERFORMANCE_REMOTE", refusing_git);
    run_coordinator(refused_dir, "prepare", "dry-run");
    expect_match(coordinator_log, "::warning title=Nightly ledger::the ledger could not be published", "a refused publication warns");
    expect_match(coordinator_log, "Permission to buster14a/buster-performance.git denied", "and says why");
    expect_output_line(expected_snapshot, "and the step still hands over its snapshot");
    expect_output_line(expected_pending, "its pending dispatches");
    expect_output_line("window=closed", "and its window");
    if (run("git -C '%s' rev-parse -q --verify refs/heads/nightly-ledger > /dev/null", refusing_git) == 0)
    {
        fail("nothing reached the refusing remote");
    }
    truncate_file(calls_log);
    char early_dir[PATH_MAX];
    format_text(early_dir, sizeof(early_dir), "%s/early", work);
    char* now_1610 = madrid("2026-11-03 16:10");
    env_clear();
    env_add("GITHUB_RUN_ID", "9150");
    env_add("NIGHTLY_NOW", now_1610);
    run_coordinator(early_dir, "prepare", "run");
    expect_no_match(calls_log, "^workflow run|-X POST|-X DELETE", "a step before 22:00 writes nothing");
    char early_ledger[PATH_MAX];
    char early_report[PATH_MAX];
    format_text(early_ledger, sizeof(early_ledger), "%s/ledger.tsv", early_dir);
    format_text(early_report, sizeof(early_report), "%s/report.md", early_dir);
    expect_no_match(early_ledger, "^cycle\t2026-11-04\t", "nor pins the cycle");
    expect_match(early_report, "No plan: it is before 22:00 Europe/Madrid", "and its report says why");
    expect_output_line("window=closed", "and it does not wait for the window");
    expect_output_line("snapshot=", "with no snapshot to hand over");
    truncate_file(calls_log);
    char prepare_dir[PATH_MAX];
    format_text(prepare_dir, sizeof(prepare_dir), "%s/prepare", work);
    env_clear();
    env_add("GITHUB_RUN_ID", "9200");
    env_add("NIGHTLY_NOW", now_2210);
    run_coordinator(prepare_dir, "prepare", "run");
    char branch_pattern[512];
    format_text(branch_pattern, sizeof(branch_pattern), "^api -X POST repos/buster14a/buster/git/refs -f ref=refs/heads/nightly/%s -f sha=%s$", head_hash, head_hash);
    expect_match(calls_log, branch_pattern, "the coordinator makes the nightly branch");
    pattern = format_alloc("^workflow run 9700x.yml --repo buster14a/buster --ref nightly/%s -f purpose=snapshot -f hardware=defer -f snapshot=%s -f request=20261104\\.9200\\.1\\.defer$", head_hash, head_hash);
    expect_match(calls_log, pattern, "and dispatches the snapshot's daily hosted run");
    free(pattern);
    pattern = format_alloc("^workflow run 9700x.yml .*--ref nightly/%s -f purpose=backlog -f hardware=defer", epoch_hash);
    expect_match(calls_log, pattern, "and the oldest state's");
    free(pattern);
    expect_output_line("window=reachable", "and waits for the window, under six hours away");
    expect_count(calls_log, "^workflow run", 3, "the snapshot and the two states without hosted rows are prepared");
    char* prepared = output_value("pending");
    char expected_prepared[512];
    format_text(expected_prepared, sizeof(expected_prepared), "buster-nightly-pending-1 3 20261104.9200.1.defer,snapshot,defer,%s,%s ", head_hash, now_2210);
    if (strncmp(prepared, expected_prepared, strlen(expected_prepared)) != 0)
    {
        fail("the prepare job hands over its three dispatches: %s", prepared);
    }
    char runs_dispatch[PATH_MAX];
    format_text(runs_dispatch, sizeof(runs_dispatch), "%s/runs-workflow_dispatch.json", fixtures);
    write_run_json(runs_dispatch, "900", "1", "workflow_dispatch", "completed", "\"success\"", head_hash,
                   format_alloc("nightly/%s", head_hash), "2026-11-03T21:15:00Z", "2026-11-03T22:30:00Z", repository_name,
                   format_alloc("\"Nightly snapshot (defer) of %s [20261104.9200.1.defer]\"", head_hash));
    char jobs_900[PATH_MAX];
    format_text(jobs_900, sizeof(jobs_900), "%s/jobs-900.json", fixtures);
    char jobs_800[PATH_MAX];
    format_text(jobs_800, sizeof(jobs_800), "%s/jobs-800.json", fixtures);
    jq_transform(".jobs[].run_id=900", jobs_800, jobs_900);
    char record_file[PATH_MAX];
    format_text(record_file, sizeof(record_file), "%s/record.tsv", work);
    FILE* record = fopen(record_file, "wb");
    fprintf(record,
        "format\tbuster-coverage-record-1\nrepository\t1421805693\nrun\t900\nattempt\t1\nevent\tworkflow_dispatch\npurpose\tsnapshot\nrequest\t20261104.9200.1.defer\n"
        "commit\t%s\ntree\t%s\nparent\t-\nparent_tree\t-\npr_head\t-\nsnapshot\t%s\n",
        head_hash, tree_hash, head_hash);
    fprintf(record,
        "workflow\t%s\nselector\t%s\ninventory\t%s\ntoolchain\t%s\ncorpus\t%s\nmode\ton\ncode\t-\nmeasure\t-\ngates\t-\n",
        other, other, other, other, other);
    fputs("changes_result\tskipped\nevidence_result\tsuccess\nscope\tfull\nhosted\trun\nhosted_source\t-\nnative_evidence\trun\nnative_source\t-\n", record);
    fputs("measurement_evidence\trun\nmeasurement_source\t-\nhardware\tskip\nhardware_reason\tdeferred\ntest_result\tfailure\nfuzz_result\tsuccess\n", record);
    fputs("benchmark_result\tskipped\nwindow\t-\nnative\t-\nhost\t-\nqualification_result\tskipped\noverride\t-\ncoverage\tfull\noutcome\tblocked-hosted\n", record);
    fclose(record);
    char artifact_9001[PATH_MAX];
    format_text(artifact_9001, sizeof(artifact_9001), "%s/artifact-9001.zip", fixtures);
    run("rm -f '%s' && cd '%s' && zip -q '%s' record.tsv", artifact_9001, work, artifact_9001);
    write_file(format_alloc("%s/artifacts-900.json", fixtures),
        "{\"artifacts\":[{\"id\":9001,\"name\":\"coverage-record-1\",\"expired\":false}]}\n");
    char artifact_9201[PATH_MAX];
    format_text(artifact_9201, sizeof(artifact_9201), "%s/artifact-9201.zip", fixtures);
    run("cd '%s/prepare' && zip -q '%s' ledger.tsv", work, artifact_9201);
    write_file(format_alloc("%s/artifacts-9200.json", fixtures),
        "{\"artifacts\":[{\"id\":9201,\"name\":\"nightly-ledger-prepare-1\",\"expired\":false}]}\n");
    char harvest_complete[PATH_MAX];
    char harvest_incomplete[PATH_MAX];
    char window_dir[PATH_MAX];
    format_text(harvest_complete, sizeof(harvest_complete), "%s/harvest-complete.json", work);
    format_text(harvest_incomplete, sizeof(harvest_incomplete), "%s/harvest-incomplete", work);
    format_text(window_dir, sizeof(window_dir), "%s/window", work);
    if (run("cp '%s' '%s'", jobs_900, harvest_complete) != 0)
    {
        fail("cannot save complete jobs");
    }
    jq_transform(".jobs |= .[:-1]", harvest_complete, jobs_900);
    env_clear();
    env_add("GITHUB_RUN_ID", "9200");
    env_add("NIGHTLY_NOW", now_0410);
    env_add("NIGHTLY_SNAPSHOT", head_hash);
    env_add("NIGHTLY_PENDING", prepared);
    run_coordinator(harvest_incomplete, "window", "dry-run");
    expect_match(coordinator_log, "run 900 could not be read; it is harvested later", "an incomplete successful response defers harvest");
    char harvest_inc_ledger[PATH_MAX];
    char harvest_inc_tsv[PATH_MAX];
    format_text(harvest_inc_ledger, sizeof(harvest_inc_ledger), "%s/ledger.tsv", harvest_incomplete);
    format_text(harvest_inc_tsv, sizeof(harvest_inc_tsv), "%s/harvest.tsv", harvest_incomplete);
    expect_no_match(harvest_inc_ledger, "^run\t900\t", "no immutable row is written from incomplete job evidence");
    expect_no_match(harvest_inc_tsv, "^(run|job)\t900\t", "the unfetched run and its partial facts are excluded");
    if (run("cp '%s' '%s'", harvest_complete, jobs_900) != 0)
    {
        fail("cannot restore complete jobs");
    }
    truncate_file(calls_log);
    env_clear();
    env_add("GITHUB_RUN_ID", "9200");
    env_add("NIGHTLY_NOW", now_0410);
    env_add("NIGHTLY_SNAPSHOT", head_hash);
    env_add("NIGHTLY_PENDING", prepared);
    run_coordinator(window_dir, "window", "run");
    char window_ledger[PATH_MAX];
    format_text(window_ledger, sizeof(window_ledger), "%s/ledger.tsv", window_dir);
    pattern = format_alloc("^run\t900\t1\t%s\tworkflow_dispatch\tsnapshot\t20261104\\.9200\\.1\\.defer\t", head_hash);
    expect_match(window_ledger, pattern, "the snapshot's hosted run is harvested");
    free(pattern);
    expect_match(window_ledger, "^run\t900\t.*\tok\tskip\tfull\tblocked-hosted\t", "its sanitizer row failed, but its plain rows qualified it");
    pattern = format_alloc("^workflow run 9700x.yml .*--ref nightly/%s -f purpose=snapshot -f hardware=admit .*-f request=20261104\\.9200\\.100[0-9][0-9]\\.admit$", head_hash);
    expect_match(calls_log, pattern, "the comprehensive run is admitted first");
    free(pattern);
    expect_count(calls_log, "^workflow run .*hardware=admit", 1, "one hardware run at a time");
    char expected_cycle[512];
    format_text(expected_cycle, sizeof(expected_cycle), "cycle\t2026-11-04\t%s\t9200\t%s", head_hash, now_2210);
    expect_line(window_ledger, expected_cycle, "the window keeps the prepare job's pin");
    expect_output_line("continue=closed", "a window job with time left hands over nothing");
    expect_no_match(calls_log, "paired_base=", "with no earlier comprehensive measurement, the snapshot is paired with its first parent");
    char paired_ledger_dir[PATH_MAX];
    format_text(paired_ledger_dir, sizeof(paired_ledger_dir), "%s/paired-ledger", work);
    run("mkdir -p '%s'", paired_ledger_dir);
    char prepare_ledger[PATH_MAX];
    char paired_ledger[PATH_MAX];
    format_text(prepare_ledger, sizeof(prepare_ledger), "%s/prepare/ledger.tsv", work);
    format_text(paired_ledger, sizeof(paired_ledger), "%s/ledger.tsv", paired_ledger_dir);
    if (run("cp '%s' '%s'", prepare_ledger, paired_ledger) != 0)
    {
        fail("cannot copy prepare ledger");
    }
    char extra_ledger_line[512];
    format_text(extra_ledger_line, sizeof(extra_ledger_line),
        "run\t880\t1\t%s\tworkflow_dispatch\tsnapshot\t20261103.8800.1.admit\t1793660000\t1793670000\tok\tadmit\tfull\tcomplete\t-\t-\t-\t-\t-\n", merge_hash);
    // append
    {
        char* data = slurp(paired_ledger);
        char* joined = format_alloc("%s%s", data != NULL ? data : "", extra_ledger_line);
        write_file(paired_ledger, joined);
        free(joined);
        free(data);
    }
    char artifact_92101[PATH_MAX];
    format_text(artifact_92101, sizeof(artifact_92101), "%s/artifact-92101.zip", fixtures);
    run("cd '%s' && zip -q '%s' ledger.tsv", paired_ledger_dir, artifact_92101);
    write_file(format_alloc("%s/artifacts-9210.json", fixtures),
        "{\"artifacts\":[{\"id\":92101,\"name\":\"nightly-ledger-prepare-1\",\"expired\":false}]}\n");
    truncate_file(calls_log);
    char paired_dir[PATH_MAX];
    format_text(paired_dir, sizeof(paired_dir), "%s/paired", work);
    env_clear();
    env_add("GITHUB_RUN_ID", "9210");
    env_add("NIGHTLY_NOW", now_0410);
    env_add("NIGHTLY_SNAPSHOT", head_hash);
    env_add("NIGHTLY_PENDING", prepared);
    run_coordinator(paired_dir, "window", "run");
    pattern = format_alloc("^workflow run 9700x.yml .*--ref nightly/%s -f purpose=snapshot -f hardware=admit .*-f request=20261104\\.9210\\.100[0-9][0-9]\\.admit -f paired_base=%s$", head_hash, merge_hash);
    expect_match(calls_log, pattern, "the snapshot is paired with the latest earlier comprehensively measured state");
    free(pattern);
    char paired_report[PATH_MAX];
    format_text(paired_report, sizeof(paired_report), "%s/report.md", paired_dir);
    expect_match(paired_report, "\\| awaiting-pair \\| 1 \\|", "after that run, the snapshot awaits its pair, not the backlog");
    char autumn_out[PATH_MAX];
    format_text(autumn_out, sizeof(autumn_out), "%s/autumn.tsv", work);
    if (run("'%s' window-times --now 1792886400 > '%s'", nightly_bin, autumn_out) != 0)
    {
        fail("window-times failed");
    }
    char* autumn_start = first_field_value(autumn_out, "start");
    char* autumn_deadline = first_field_value(autumn_out, "deadline");
    long long autumn_length = strtoll(autumn_deadline, NULL, 10) - strtoll(autumn_start, NULL, 10);
    free(autumn_start);
    free(autumn_deadline);
    if (autumn_length != 25200)
    {
        fail("the fall-back night's window is 7 hours (%lld s)", autumn_length);
    }
    if (!(autumn_length > 20700 && autumn_length <= 2 * 20700))
    {
        fail("it needs one continuation job, and one is enough");
    }
    char* now_0410_ll = madrid("2026-11-04 04:10");
    long long started_0410 = strtoll(now_0410_ll, NULL, 10) - 20700;
    char started_text[32];
    format_text(started_text, sizeof(started_text), "%lld", started_0410);
    truncate_file(calls_log);
    char window_out[PATH_MAX];
    format_text(window_out, sizeof(window_out), "%s/window-out", work);
    env_clear();
    env_add("GITHUB_RUN_ID", "9200");
    env_add("NIGHTLY_NOW", now_0410_ll);
    env_add("NIGHTLY_STARTED", started_text);
    env_add("NIGHTLY_SNAPSHOT", head_hash);
    env_add("NIGHTLY_PENDING", prepared);
    run_coordinator(window_out, "window", "run");
    expect_output_line("continue=reachable", "a window job out of time hands over to its continuation");
    expect_output_line(expected_snapshot, "with the pin");
    expect_match(coordinator_log, "the continuation job takes over", "and says so");
    char* continued = output_value("pending");
    char* first_space = strchr(continued, ' ');
    int pending_count = first_space != NULL ? atoi(first_space + 1) : 0;
    if (strncmp(continued, "buster-nightly-pending-1 ", 25) != 0 || pending_count < 1)
    {
        fail("and its pending dispatches: %s", continued);
    }
    pattern = format_alloc("^workflow run 9700x.yml .*-f purpose=snapshot -f hardware=admit .*-f request=20261104\\.9200\\.100[0-9][0-9]\\.admit$");
    expect_match(calls_log, pattern, "it admitted the comprehensive run before handing over");
    free(pattern);
    truncate_file(calls_log);
    char* now_0411 = madrid("2026-11-04 04:11");
    char window_continued[PATH_MAX];
    format_text(window_continued, sizeof(window_continued), "%s/window-continued", work);
    env_clear();
    env_add("GITHUB_RUN_ID", "9200");
    env_add("NIGHTLY_NOW", now_0411);
    env_add("NIGHTLY_SEQUENCE", "20001");
    env_add("NIGHTLY_SNAPSHOT", head_hash);
    env_add("NIGHTLY_PENDING", continued);
    run_coordinator(window_continued, "window", "run");
    expect_no_match(calls_log, "^workflow run .*hardware=admit", "the continuation repeats no dispatch the runs don't show yet");
    expect_no_match(calls_log, "request=20261104\\.9200\\.100", "and makes none with the window job's request numbers");
    char* now_0810 = madrid("2026-11-04 08:10");
    long long started_0810 = strtoll(now_0810, NULL, 10) - 20700;
    format_text(started_text, sizeof(started_text), "%lld", started_0810);
    char window_late[PATH_MAX];
    format_text(window_late, sizeof(window_late), "%s/window-late", work);
    env_clear();
    env_add("GITHUB_RUN_ID", "9200");
    env_add("NIGHTLY_NOW", now_0810);
    env_add("NIGHTLY_STARTED", started_text);
    env_add("NIGHTLY_SNAPSHOT", head_hash);
    env_add("NIGHTLY_PENDING", none_pending);
    run_coordinator(window_late, "window", "run");
    expect_output_line("continue=closed", "after 08:00 there is nothing to continue");
    truncate_file(calls_log);
    char* now_1300 = madrid("2026-11-04 13:00");
    char override_prepare[PATH_MAX];
    format_text(override_prepare, sizeof(override_prepare), "%s/override-prepare", work);
    env_clear();
    env_add("GITHUB_RUN_ID", "9300");
    env_add("NIGHTLY_NOW", now_1300);
    env_add("NIGHTLY_OVERRIDE", "validating the coordinator");
    run_coordinator(override_prepare, "prepare", "run");
    expect_output_line("window=reachable", "an override makes the window job run at once");
    char* override_pending = output_value("pending");
    truncate_file(calls_log);
    char override_window[PATH_MAX];
    format_text(override_window, sizeof(override_window), "%s/override-window", work);
    env_clear();
    env_add("GITHUB_RUN_ID", "9300");
    env_add("NIGHTLY_NOW", now_1300);
    env_add("NIGHTLY_OVERRIDE", "validating the coordinator");
    env_add("NIGHTLY_SNAPSHOT", head_hash);
    env_add("NIGHTLY_PENDING", override_pending);
    run_coordinator(override_window, "window", "run");
    pattern = format_alloc("^workflow run 9700x.yml .*--ref nightly/%s -f purpose=snapshot -f hardware=admit .* -f override=validating the coordinator$", head_hash);
    expect_match(calls_log, pattern, "the override admits the comprehensive run and passes its reason on");
    free(pattern);
    char override_report[PATH_MAX];
    format_text(override_report, sizeof(override_report), "%s/report.md", override_window);
    expect_match(override_report, "Override.*validating the coordinator", "and the report says so");
    truncate_file(calls_log);
    char no_override[PATH_MAX];
    format_text(no_override, sizeof(no_override), "%s/no-override", work);
    env_clear();
    env_add("GITHUB_RUN_ID", "9300");
    env_add("NIGHTLY_NOW", now_1300);
    env_add("NIGHTLY_SNAPSHOT", head_hash);
    env_add("NIGHTLY_PENDING", none_pending);
    run_coordinator(no_override, "window", "run");
    expect_no_match(calls_log, "hardware=admit", "without an override 13:00 admits nothing");
    expect_match(override_report, "out of scope", "the report says what the epoch leaves out");
    run("rm -f '%s'/count-*", fixtures);
    write_run_json(runs_dispatch, "950", "1", "workflow_dispatch", "in_progress", "null", head_hash,
                   format_alloc("nightly/%s", head_hash), "2026-11-04T03:12:00Z", "2026-11-04T03:12:00Z", repository_name,
                   format_alloc("\"Nightly snapshot (admit) of %s [20261104.9500.1.admit]\"", head_hash));
    char runs_push[PATH_MAX];
    format_text(runs_push, sizeof(runs_push), "%s/runs-push.json", fixtures);
    write_run_json(runs_push, "951", "1", "push", "completed", "\"failure\"", head_hash, "main",
                   "2026-11-03T20:00:00Z", "2026-11-03T21:00:00Z", repository_name, "\"code\"");
    char jobs_951[PATH_MAX];
    format_text(jobs_951, sizeof(jobs_951), "%s/jobs-951.json", fixtures);
    jq_transform(".jobs[].run_id=951", jobs_800, jobs_951);
    char* fail2 = format_alloc("%s.2.fail", runs_dispatch);
    write_file(fail2, "");
    free(fail2);
    truncate_file(calls_log);
    char failed_poll[PATH_MAX];
    format_text(failed_poll, sizeof(failed_poll), "%s/failed-poll", work);
    char* now_0420 = madrid("2026-11-04 04:20");
    env_clear();
    env_add("GITHUB_RUN_ID", "9500");
    env_add("NIGHTLY_NOW", now_0420);
    env_add("NIGHTLY_ITERATIONS", "3");
    env_add("NIGHTLY_SLEEP", "0");
    env_add("NIGHTLY_SNAPSHOT", head_hash);
    env_add("NIGHTLY_PENDING", none_pending);
    run_coordinator(failed_poll, "window", "run");
    expect_match(coordinator_log, "the runs could not be listed; nothing is planned", "a failed listing is reported");
    expect_no_match(calls_log, "hardware=admit", "and no second hardware run is dispatched beside the one in flight");
    expect_count(calls_log, "actions/workflows/9700x.yml/runs\\?event=workflow_dispatch", 3, "the coordinator tries again after a failed listing");
    remove_file(format_alloc("%s.2.fail", runs_dispatch));
    char sleeping_dir[PATH_MAX];
    format_text(sleeping_dir, sizeof(sleeping_dir), "%s/sleeping", work);
    run("mkdir -p '%s'", sleeping_dir);
    write_executable(format_alloc("%s/sleep", sleeping_dir),
        "#!/bin/sh\necho \"sleep $*\" >> \"$FIXTURES/calls.log\"\n");
    char run950[PATH_MAX];
    format_text(run950, sizeof(run950), "%s/run-950.json", fixtures);
    write_file(run950, "{\"id\":950,\"event\":\"workflow_dispatch\",\"path\":\".github/workflows/9700x.yml\",\"status\":\"completed\",\"conclusion\":\"success\"}\n");
    run_wakeup_case("early-wakeup", 2);
    expect_line(calls_log, "api repos/buster14a/buster/actions/runs/950", "looks up only the admitted run");
    expect_line(calls_log, "sleep 30", "checks the known run after 30 seconds");
    expect_count(calls_log, "^sleep ", 1, "a terminal point response wakes the full plan immediately");
    run_wakeup_case("stale-after-wakeup", 3);
    char count950[PATH_MAX];
    format_text(count950, sizeof(count950), "%s/count-run-950.json", fixtures);
    char* count_text = slurp(count950);
    if (count_text == NULL || atoi(count_text) != 1)
    {
        fail("the same run cannot trigger repeated early plans");
    }
    free(count_text);
    expect_line(calls_log, "sleep 90", "a stale listing after the early wake falls back to the full pause");
    char run950_1[PATH_MAX];
    char run950_2[PATH_MAX];
    format_text(run950_1, sizeof(run950_1), "%s.1", run950);
    format_text(run950_2, sizeof(run950_2), "%s.2", run950);
    if (run("sed 's/\"id\":950/\"id\":949/' '%s' > '%s' && sed 's/\"success\"/null/' '%s' > '%s'", run950, run950_1, run950, run950_2) != 0)
    {
        fail("cannot create inconclusive wake fixtures");
    }
    run_wakeup_case("inconclusive-wakeup", 2);
    count_text = slurp(count950);
    if (count_text == NULL || atoi(count_text) != 2)
    {
        fail("the normal pause allows only two point checks");
    }
    free(count_text);
    expect_count(calls_log, "^sleep ", 3, "unmatched or incomplete point evidence keeps the full pause");
    remove_file(run950_1);
    remove_file(run950_2);
    write_file(run950_1, "{\"id\":950,\"event\":\n");
    run_wakeup_case("malformed-wakeup", 2);
    count_text = slurp(count950);
    if (count_text == NULL || atoi(count_text) != 2)
    {
        fail("a malformed point response does not trigger an early full listing");
    }
    free(count_text);
    remove_file(run950_1);
    char run950_partial[PATH_MAX];
    format_text(run950_partial, sizeof(run950_partial), "%s.partial", run950);
    write_file(run950_partial, "");
    run_wakeup_case("failed-wakeup", 2);
    count_text = slurp(count950);
    if (count_text == NULL || atoi(count_text) != 1)
    {
        fail("an unsuccessful point lookup stops point checks in that pause");
    }
    free(count_text);
    expect_count(calls_log, "^sleep ", 2, "even a matching body cannot wake on a failed point lookup");
    remove_file(run950);
    remove_file(run950_partial);
    remove_file(runs_push);
    run("rm -f '%s'/count-*", fixtures);
    write_file(runs_dispatch, "{\"workflow_runs\":[]}\n");
    char runs_dispatch2[PATH_MAX];
    format_text(runs_dispatch2, sizeof(runs_dispatch2), "%s.2", runs_dispatch);
    write_run_json(runs_dispatch2, "960", "1", "workflow_dispatch", "completed", "\"success\"", epoch_hash,
                   format_alloc("nightly/%s", epoch_hash), "2026-11-03T21:11:00Z", "2026-11-03T21:20:00Z", repository_name,
                   format_alloc("\"Nightly backlog (defer) of %s [20261104.9600.2.defer]\"", epoch_hash));
    char jobs_960[PATH_MAX];
    format_text(jobs_960, sizeof(jobs_960), "%s/jobs-960.json", fixtures);
    jq_transform(".jobs[].run_id=960", jobs_800, jobs_960);
    truncate_file(calls_log);
    char refill_dir[PATH_MAX];
    format_text(refill_dir, sizeof(refill_dir), "%s/refill", work);
    env_clear();
    env_add("GITHUB_RUN_ID", "9600");
    env_add("NIGHTLY_NOW", now_2210);
    env_add("NIGHTLY_ITERATIONS", "2");
    env_add("NIGHTLY_SLEEP", "0");
    env_add("NIGHTLY_PREPARATIONS", "1");
    run_coordinator(refill_dir, "prepare", "run");
    pattern = format_alloc("^workflow run 9700x.yml .*--ref nightly/%s -f purpose=backlog -f hardware=defer .*request=20261104\\.9600\\.2\\.defer$", epoch_hash);
    expect_match(calls_log, pattern, "the first step prepares the oldest state, one slot");
    free(pattern);
    pattern = format_alloc("^workflow run 9700x.yml .*--ref nightly/%s -f purpose=backlog -f hardware=defer .*request=20261104\\.9600\\.3\\.defer$", merge_hash);
    expect_match(calls_log, pattern, "the next step refills the slot its completion freed");
    free(pattern);
    expect_output_line("window=reachable", "and the job still waits for the window");
    remove_file(runs_dispatch2);
    run("rm -f '%s'/count-*", fixtures);
    char* refuse_epoch = format_alloc("%s/refuse-%s", fixtures, epoch_hash);
    write_file(refuse_epoch, "");
    truncate_file(calls_log);
    char refused_branch[PATH_MAX];
    format_text(refused_branch, sizeof(refused_branch), "%s/refused-branch", work);
    env_clear();
    env_add("PATH", format_alloc("%s/sleeping:%s", work, getenv("PATH") != NULL ? getenv("PATH") : ""));
    env_add("GITHUB_RUN_ID", "9650");
    env_add("NIGHTLY_NOW", now_2210);
    env_add("NIGHTLY_ITERATIONS", "2");
    env_add("NIGHTLY_SLEEP", "300");
    env_add("NIGHTLY_PREPARATIONS", "1");
    run_coordinator(refused_branch, "prepare", "run");
    pattern = format_alloc("::warning title=Nightly branch::GitHub refused the workflow token nightly/%s", epoch_hash);
    expect_match(coordinator_log, pattern, "a refused branch warns");
    free(pattern);
    pattern = format_alloc("^workflow run .*--ref nightly/%s ", epoch_hash);
    expect_no_match(calls_log, pattern, "and nothing is dispatched for its state");
    free(pattern);
    pattern = format_alloc("^api -X POST repos/buster14a/buster/git/refs -f ref=refs/heads/nightly/%s ", epoch_hash);
    expect_count(calls_log, pattern, 1, "its branch is tried once a job");
    free(pattern);
    pattern = format_alloc("^workflow run 9700x.yml .*--ref nightly/%s -f purpose=backlog -f hardware=defer .*request=20261104\\.9650\\.3\\.defer$", merge_hash);
    expect_match(calls_log, pattern, "the next step prepares the next state in its place");
    free(pattern);
    expect_no_match(calls_log, "^sleep ", "and plans it at once, without waiting");
    expect_match(format_alloc("%s/report.md", refused_branch), "Branch refused", "and the report names the skipped state");
    remove_file(refuse_epoch);
    run("rm -f '%s'/count-*", fixtures);
    char* flaky_epoch = format_alloc("%s/flaky-%s", fixtures, epoch_hash);
    write_file(flaky_epoch, "");
    truncate_file(calls_log);
    char flaky_branch[PATH_MAX];
    format_text(flaky_branch, sizeof(flaky_branch), "%s/flaky-branch", work);
    env_clear();
    env_add("PATH", format_alloc("%s/sleeping:%s", work, getenv("PATH") != NULL ? getenv("PATH") : ""));
    env_add("GITHUB_RUN_ID", "9660");
    env_add("NIGHTLY_NOW", now_2210);
    env_add("NIGHTLY_ITERATIONS", "2");
    env_add("NIGHTLY_SLEEP", "300");
    env_add("NIGHTLY_PREPARATIONS", "1");
    run_coordinator(flaky_branch, "prepare", "run");
    pattern = format_alloc("::warning title=Nightly branch::nightly/%s could not be created \\(gh: Server Error \\(HTTP 502\\)\\); a later step tries again", epoch_hash);
    expect_match(coordinator_log, pattern, "a transient failure warns, with its reason");
    free(pattern);
    pattern = format_alloc("^api -X POST repos/buster14a/buster/git/refs -f ref=refs/heads/nightly/%s ", epoch_hash);
    expect_count(calls_log, pattern, 2, "and its branch is tried again");
    free(pattern);
    pattern = format_alloc("^workflow run 9700x.yml .*--ref nightly/%s -f purpose=backlog -f hardware=defer", epoch_hash);
    expect_match(calls_log, pattern, "and its state is dispatched once it is made");
    free(pattern);
    expect_match(calls_log, "^sleep 300$", "after the usual wait");
    expect_no_match(format_alloc("%s/report.md", flaky_branch), "Branch refused", "and it is not reported as refused");
    remove_file(flaky_epoch);
    run("rm -f '%s'/count-*", fixtures);
    char* ref_epoch = format_alloc("%s/ref-%s.json", fixtures, epoch_hash);
    write_file(ref_epoch, format_alloc("{\"object\":{\"sha\":\"%s\"}}\n", merge_hash));
    truncate_file(calls_log);
    char mispointed[PATH_MAX];
    format_text(mispointed, sizeof(mispointed), "%s/mispointed-branch", work);
    env_clear();
    env_add("PATH", format_alloc("%s/sleeping:%s", work, getenv("PATH") != NULL ? getenv("PATH") : ""));
    env_add("GITHUB_RUN_ID", "9665");
    env_add("NIGHTLY_NOW", now_2210);
    env_add("NIGHTLY_ITERATIONS", "2");
    env_add("NIGHTLY_SLEEP", "300");
    env_add("NIGHTLY_PREPARATIONS", "1");
    run_coordinator(mispointed, "prepare", "run");
    pattern = format_alloc("::error title=Nightly branch::nightly/%s points at %s; refusing to dispatch it", epoch_hash, merge_hash);
    expect_match(coordinator_log, pattern, "a branch at another commit is an error");
    free(pattern);
    pattern = format_alloc("^workflow run .*--ref nightly/%s |-X POST repos/buster14a/buster/git/refs -f ref=refs/heads/nightly/%s ", epoch_hash, epoch_hash);
    expect_no_match(calls_log, pattern, "and is neither dispatched nor made again");
    free(pattern);
    pattern = format_alloc("^api repos/buster14a/buster/git/ref/heads/nightly/%s ", epoch_hash);
    expect_count(calls_log, pattern, 1, "it is looked up once a job");
    free(pattern);
    pattern = format_alloc("^workflow run 9700x.yml .*--ref nightly/%s -f purpose=backlog -f hardware=defer .*request=20261104\\.9665\\.3\\.defer$", merge_hash);
    expect_match(calls_log, pattern, "the next state is prepared in its place");
    free(pattern);
    expect_no_match(calls_log, "^sleep ", "at once");
    remove_file(ref_epoch);
    free(ref_epoch);
    run("rm -f '%s'/count-*", fixtures);
    char* refuse_merge = format_alloc("%s/refuse-%s", fixtures, merge_hash);
    write_file(refuse_epoch, "");
    truncate_file(calls_log);
    char tokens_log[PATH_MAX];
    format_text(tokens_log, sizeof(tokens_log), "%s/tokens.log", fixtures);
    truncate_file(tokens_log);
    char branch_token_dir[PATH_MAX];
    format_text(branch_token_dir, sizeof(branch_token_dir), "%s/branch-token", work);
    env_clear();
    env_add("NIGHTLY_BRANCH_TOKEN", "branch-token");
    env_add("GITHUB_RUN_ID", "9668");
    env_add("NIGHTLY_NOW", now_2210);
    env_add("NIGHTLY_ITERATIONS", "1");
    env_add("NIGHTLY_PREPARATIONS", "1");
    run_coordinator(branch_token_dir, "prepare", "run");
    pattern = format_alloc("^branch-token api -X POST repos/buster14a/buster/git/refs -f ref=refs/heads/nightly/%s ", epoch_hash);
    expect_match(tokens_log, pattern, "the branch token makes the branches");
    free(pattern);
    expect_no_match(tokens_log, "^branch-token (workflow|api repos|api --paginate|api -X POST repos/buster14a/buster/actions)", "and nothing else");
    pattern = format_alloc("^workflow run 9700x.yml .*--ref nightly/%s -f purpose=backlog -f hardware=defer", epoch_hash);
    expect_match(calls_log, pattern, "so the state the workflow token was refused is dispatched");
    free(pattern);
    expect_no_match(coordinator_log, "Nightly branch::", "without a warning");
    remove_file(refuse_epoch);
    run("rm -f '%s'/count-*", fixtures);
    write_file(refuse_merge, "");
    truncate_file(calls_log);
    truncate_file(tokens_log);
    char expired_dir[PATH_MAX];
    format_text(expired_dir, sizeof(expired_dir), "%s/expired-token", work);
    env_clear();
    env_add("PATH", format_alloc("%s/sleeping:%s", work, getenv("PATH") != NULL ? getenv("PATH") : ""));
    env_add("NIGHTLY_BRANCH_TOKEN", "expired-token");
    env_add("GITHUB_RUN_ID", "9669");
    env_add("NIGHTLY_NOW", now_2210);
    env_add("NIGHTLY_ITERATIONS", "2");
    env_add("NIGHTLY_SLEEP", "300");
    env_add("NIGHTLY_PREPARATIONS", "3");
    run_coordinator(expired_dir, "prepare", "run");
    expect_count(tokens_log, "^expired-token ", 1, "an expired branch token is tried once a job");
    expect_count(coordinator_log, "::warning title=Nightly branch token::GitHub rejected BUSTER_NIGHTLY_BRANCH_TOKEN \\(gh: Bad credentials \\(HTTP 401\\)\\)", 1, "and warned about once");
    pattern = format_alloc("^workflow-token api -X POST repos/buster14a/buster/git/refs -f ref=refs/heads/nightly/%s ", epoch_hash);
    expect_match(tokens_log, pattern, "the workflow token makes the branches instead");
    free(pattern);
    pattern = format_alloc("^workflow run 9700x.yml .*--ref nightly/%s -f purpose=backlog -f hardware=defer", epoch_hash);
    expect_match(calls_log, pattern, "a branch it may have is dispatched");
    free(pattern);
    pattern = format_alloc("::warning title=Nightly branch::GitHub refused the workflow token nightly/%s", merge_hash);
    expect_match(coordinator_log, pattern, "one it is refused is skipped, as without a branch token");
    free(pattern);
    remove_file(refuse_merge);
    run("rm -f '%s'/count-*", fixtures);
    char gone[64];
    format_text(gone, sizeof(gone), "1111111111111111111111111111111111111111");
    write_file(format_alloc("%s/refs.json", fixtures), format_alloc("[{\"ref\":\"refs/heads/nightly/%s\"}]\n", gone));
    write_file(format_alloc("%s/gone-%s", fixtures, gone), "");
    write_file(refuse_epoch, "");
    truncate_file(calls_log);
    truncate_file(tokens_log);
    char pruned_dir[PATH_MAX];
    format_text(pruned_dir, sizeof(pruned_dir), "%s/pruned-404", work);
    env_clear();
    env_add("NIGHTLY_BRANCH_TOKEN", "branch-token");
    env_add("GITHUB_RUN_ID", "9671");
    env_add("NIGHTLY_NOW", now_2210);
    env_add("NIGHTLY_ITERATIONS", "2");
    env_add("NIGHTLY_SLEEP", "0");
    env_add("NIGHTLY_PREPARATIONS", "1");
    run_coordinator(pruned_dir, "prepare", "run");
    pattern = format_alloc("^branch-token api -X DELETE repos/buster14a/buster/git/refs/heads/nightly/%s$", gone);
    expect_match(tokens_log, pattern, "the prune of a branch already gone is a 404");
    free(pattern);
    expect_no_match(coordinator_log, "Nightly branch token::", "which doesn't reject a valid branch token");
    pattern = format_alloc("^branch-token api -X POST repos/buster14a/buster/git/refs -f ref=refs/heads/nightly/%s ", epoch_hash);
    expect_match(tokens_log, pattern, "so a later branch is still made with it");
    free(pattern);
    pattern = format_alloc("^workflow run 9700x.yml .*--ref nightly/%s -f purpose=backlog -f hardware=defer", epoch_hash);
    expect_match(calls_log, pattern, "and its state dispatched");
    free(pattern);
    truncate_file(calls_log);
    truncate_file(tokens_log);
    char outsider_dir[PATH_MAX];
    format_text(outsider_dir, sizeof(outsider_dir), "%s/outsider-token", work);
    env_clear();
    env_add("NIGHTLY_BRANCH_TOKEN", "outsider-token");
    env_add("GITHUB_RUN_ID", "9672");
    env_add("NIGHTLY_NOW", now_2210);
    env_add("NIGHTLY_ITERATIONS", "2");
    env_add("NIGHTLY_SLEEP", "0");
    env_add("NIGHTLY_PREPARATIONS", "1");
    run_coordinator(outsider_dir, "prepare", "run");
    expect_count(coordinator_log, "::warning title=Nightly branch token::GitHub rejected BUSTER_NIGHTLY_BRANCH_TOKEN \\(gh: Not Found \\(HTTP 404\\)\\)", 1,
                 "a branch token without access to the repository is rejected once");
    pattern = format_alloc("^workflow-token api -X DELETE repos/buster14a/buster/git/refs/heads/nightly/%s$", gone);
    expect_match(tokens_log, pattern, "and the workflow token takes over");
    free(pattern);
    remove_file(format_alloc("%s/refs.json", fixtures));
    remove_file(format_alloc("%s/gone-%s", fixtures, gone));
    remove_file(refuse_epoch);
    run("rm -f '%s'/count-*", fixtures);
    char* ref_epoch2 = format_alloc("%s/ref-%s.json.2", fixtures, epoch_hash);
    write_file(ref_epoch2, format_alloc("{\"object\":{\"sha\":\"%s\"}}\n", epoch_hash));
    write_file(refuse_epoch, "");
    truncate_file(calls_log);
    char raced_dir[PATH_MAX];
    format_text(raced_dir, sizeof(raced_dir), "%s/raced-branch", work);
    env_clear();
    env_add("GITHUB_RUN_ID", "9670");
    env_add("NIGHTLY_NOW", now_2210);
    env_add("NIGHTLY_ITERATIONS", "1");
    env_add("NIGHTLY_PREPARATIONS", "1");
    run_coordinator(raced_dir, "prepare", "run");
    pattern = format_alloc("^workflow run 9700x.yml .*--ref nightly/%s -f purpose=backlog -f hardware=defer", epoch_hash);
    expect_match(calls_log, pattern, "a branch made meanwhile is dispatched");
    free(pattern);
    expect_no_match(coordinator_log, "Nightly branch::", "without a warning");
    remove_file(refuse_epoch);
    remove_file(ref_epoch2);
    free(ref_epoch2);
    run("rm -f '%s'/count-*", fixtures);
    remove_file(runs_push);
    write_file(runs_dispatch, "{\"workflow_runs\":[]}\n");
    truncate_file(calls_log);
    char* now_0405 = madrid("2026-11-04 04:05");
    char handoff_prepare[PATH_MAX];
    format_text(handoff_prepare, sizeof(handoff_prepare), "%s/handoff-prepare", work);
    env_clear();
    env_add("GITHUB_RUN_ID", "9700");
    env_add("NIGHTLY_NOW", now_0405);
    run_coordinator(handoff_prepare, "prepare", "run");
    expect_no_match(calls_log, "hardware=admit", "a prepare step inside the window admits no hardware");
    expect_match(calls_log, "^workflow run .*-f purpose=snapshot -f hardware=defer .*request=20261104\\.9700\\.1\\.defer$", "it prepares");
    expect_output_line("window=reachable", "and hands over to the window job");
    char prepare_pending[PATH_MAX];
    format_text(prepare_pending, sizeof(prepare_pending), "%s/pending.tsv", handoff_prepare);
    if (!nonempty_file(prepare_pending))
    {
        fail("the prepare job keeps its pending dispatches");
    }
    char* handoff = output_value("pending");
    char handoff_prefix[512];
    format_text(handoff_prefix, sizeof(handoff_prefix), "buster-nightly-pending-1 3 20261104.9700.1.defer,snapshot,defer,%s,", head_hash);
    if (strncmp(handoff, handoff_prefix, strlen(handoff_prefix)) != 0)
    {
        fail("and hands them over: %s", handoff);
    }
    char artifact_9701[PATH_MAX];
    format_text(artifact_9701, sizeof(artifact_9701), "%s/artifact-9701.zip", fixtures);
    run("cd '%s' && zip -q '%s' ledger.tsv report.md pending.tsv", handoff_prepare, artifact_9701);
    write_file(format_alloc("%s/artifacts-9700.json", fixtures),
        "{\"artifacts\":[{\"id\":9701,\"name\":\"nightly-ledger-prepare-1\",\"expired\":false}]}\n");
    truncate_file(calls_log);
    char* now_0406 = madrid("2026-11-04 04:06");
    char handoff_window[PATH_MAX];
    format_text(handoff_window, sizeof(handoff_window), "%s/handoff-window", work);
    env_clear();
    env_add("GITHUB_RUN_ID", "9700");
    env_add("NIGHTLY_NOW", now_0406);
    env_add("NIGHTLY_SNAPSHOT", head_hash);
    env_add("NIGHTLY_PENDING", handoff);
    run_coordinator(handoff_window, "window", "run");
    expect_no_match(calls_log, "^workflow run", "the window job repeats none of the prepare job's dispatches the API doesn't show yet");
    char window_pending[PATH_MAX];
    format_text(window_pending, sizeof(window_pending), "%s/pending.tsv", handoff_window);
    if (!files_equal(prepare_pending, window_pending))
    {
        fail("the window job starts from the prepare job's pending dispatches");
    }
    char artifact_away[PATH_MAX];
    format_text(artifact_away, sizeof(artifact_away), "%s.away", artifact_9701);
    run("mv '%s' '%s'", artifact_9701, artifact_away);
    const char* unreadable_values[] = { "served", "listed" };
    for (size_t i = 0; i < 2; i += 1)
    {
        run("rm -f '%s'/count-*", fixtures);
        if (strcmp(unreadable_values[i], "listed") == 0)
        {
            write_file(format_alloc("%s/artifacts-9700.json.1.fail", fixtures), "");
            write_file(format_alloc("%s/artifacts-9700.json.2.fail", fixtures), "");
        }
        truncate_file(calls_log);
        char handoff_unreadable[PATH_MAX];
        format_text(handoff_unreadable, sizeof(handoff_unreadable), "%s/handoff-%s", work, unreadable_values[i]);
        env_clear();
        env_add("GITHUB_RUN_ID", "9700");
        env_add("NIGHTLY_NOW", now_0406);
        env_add("NIGHTLY_SNAPSHOT", head_hash);
        env_add("NIGHTLY_PENDING", handoff);
        run_coordinator(handoff_unreadable, "window", "run");
        expect_no_match(calls_log, "^workflow run", "with the ledger artifact unreadable the hidden dispatch isn't repeated");
        char pending_unreadable[PATH_MAX];
        format_text(pending_unreadable, sizeof(pending_unreadable), "%s/pending.tsv", handoff_unreadable);
        if (!files_equal(prepare_pending, pending_unreadable))
        {
            fail("and the pending dispatches are the prepare job's (%s)", unreadable_values[i]);
        }
    }
    char broken_handoff3[1024];
    format_text(broken_handoff3, sizeof(broken_handoff3), "buster-nightly-pending-1 2 %s",
             handoff + strlen("buster-nightly-pending-1 3 "));
    char broken_handoff4[512];
    format_text(broken_handoff4, sizeof(broken_handoff4), "buster-nightly-pending-1 1 20261104.9700.1.defer,snapshot,defer,%s", head_hash);
    const char* broken_handoffs[] = { "", "buster-nightly-pending-2 0", broken_handoff3, broken_handoff4 };
    char handoff_broken[PATH_MAX];
    format_text(handoff_broken, sizeof(handoff_broken), "%s/handoff-broken", work);
    for (size_t i = 0; i < 4; i += 1)
    {
        run("rm -f '%s'/count-*", fixtures);
        truncate_file(calls_log);
        truncate_file(output_path);
        env_clear();
        env_add("GITHUB_RUN_ID", "9700");
        env_add("NIGHTLY_NOW", now_0406);
        env_add("NIGHTLY_SNAPSHOT", head_hash);
        env_add("NIGHTLY_PENDING", broken_handoffs[i]);
        char command[PATH_MAX * 4];
        format_text(command, sizeof(command),
                 "BUSTER_SOURCE_ROOT='%s' '%s' coordinate '%s' --phase window --mode run > '%s' 2>&1",
                 root, worker_bin, handoff_broken, coordinator_log);
        if (run_env(root, command) == 0)
        {
            fail("a window job without a valid handoff (%s) succeeded", broken_handoffs[i]);
        }
        expect_match(coordinator_log, "pending dispatches did not reach this job, so nothing is planned", "and says why");
        expect_no_match(calls_log, "^workflow run|-X POST|-X DELETE", "and writes nothing");
    }
    run("rm -f '%s'/count-*", fixtures);
    remove_file(format_alloc("%s/artifacts-9700.json.1.fail", fixtures));
    remove_file(format_alloc("%s/artifacts-9700.json.2.fail", fixtures));
    truncate_file(calls_log);
    char handoff_empty[PATH_MAX];
    format_text(handoff_empty, sizeof(handoff_empty), "%s/handoff-empty", work);
    env_clear();
    env_add("GITHUB_RUN_ID", "9700");
    env_add("NIGHTLY_NOW", now_0406);
    env_add("NIGHTLY_SNAPSHOT", head_hash);
    env_add("NIGHTLY_PENDING", none_pending);
    run_coordinator(handoff_empty, "window", "run");
    expect_match(calls_log, "^workflow run .*-f purpose=snapshot -f hardware=defer ", "a valid empty list plans: the hidden dispatch, not handed over, is made again");
    run("mv '%s' '%s'", artifact_away, artifact_9701);
    remove_file(format_alloc("%s/artifacts-9700.json", fixtures));
    char* pending_now = madrid("2026-11-04 04:06");
    long long pending_now_num = strtoll(pending_now, NULL, 10);
    char pending_history[PATH_MAX];
    char pending_active[PATH_MAX];
    char pending_long[PATH_MAX];
    format_text(pending_history, sizeof(pending_history), "%s/pending-history.tsv", work);
    format_text(pending_active, sizeof(pending_active), "%s/pending-active.tsv", work);
    format_text(pending_long, sizeof(pending_long), "%s/pending-long.tsv", work);
    {
        FILE* file = fopen(pending_history, "wb");
        for (int i = 1; i <= 70; i += 1)
        {
            fprintf(file, "pending\t20261104.9720.%d.admit\tbacklog\tadmit\t%s\t%lld\n", i, epoch_hash, pending_now_num - 600);
        }
        fclose(file);
        file = fopen(pending_active, "wb");
        fprintf(file, "pending\t20261104.9720.101.defer\tsnapshot\tdefer\t%s\t%s\n", head_hash, pending_now);
        fprintf(file, "pending\t20261104.9720.102.admit\tbacklog\tadmit\t%s\t%lld\n", epoch_hash, pending_now_num - 599);
        fprintf(file, "pending\t20261104.9720.103.defer\tbacklog\tdefer\t%s\t%lld\n", merge_hash, pending_now_num + 60);
        fclose(file);
    }
    concatenate_files(pending_long, pending_history, pending_active);
    char* long_handoff = strdup("buster-nightly-pending-1 73");
    {
        char* data = slurp(pending_long);
        char* at = data;
        while (at != NULL && *at != 0)
        {
            char* newline = strchr(at, '\n');
            if (newline != NULL)
            {
                *newline = 0;
            }
            char* fields[7] = { 0 };
            int field_count = 0;
            char* cursor = at;
            while (field_count < 7)
            {
                fields[field_count++] = cursor;
                char* tab = strchr(cursor, '\t');
                if (tab == NULL)
                {
                    break;
                }
                *tab = 0;
                cursor = tab + 1;
            }
            if (field_count >= 6)
            {
                char* suffix = format_alloc(" %s,%s,%s,%s,%s", fields[1], fields[2], fields[3], fields[4], fields[5]);
                long_handoff = append_text(long_handoff, suffix);
                free(suffix);
            }
            if (newline == NULL)
            {
                break;
            }
            at = newline + 1;
        }
        free(data);
    }
    truncate_file(calls_log);
    char handoff_compacted[PATH_MAX];
    format_text(handoff_compacted, sizeof(handoff_compacted), "%s/handoff-compacted", work);
    char long_started[32];
    format_text(long_started, sizeof(long_started), "%lld", pending_now_num - 20700);
    env_clear();
    env_add("GITHUB_RUN_ID", "9720");
    env_add("NIGHTLY_NOW", pending_now);
    env_add("NIGHTLY_STARTED", long_started);
    env_add("NIGHTLY_SNAPSHOT", head_hash);
    env_add("NIGHTLY_PENDING", long_handoff);
    run_coordinator(handoff_compacted, "window", "run");
    expect_no_match(calls_log, "^workflow run", "historical pending rows cannot hide a still-unseen dispatch");
    char compacted_pending[PATH_MAX];
    format_text(compacted_pending, sizeof(compacted_pending), "%s/pending.tsv", handoff_compacted);
    if (!files_equal(pending_active, compacted_pending))
    {
        fail("the handoff keeps exactly the three unseen active requests");
    }
    expect_match(output_path, "^pending=buster-nightly-pending-1 3 ", "the continuation receives the compacted handoff");
    expect_output_line("continue=reachable", "the compacted window job can hand over normally");
    char pending_visible[PATH_MAX];
    char pending_facts[PATH_MAX];
    format_text(pending_visible, sizeof(pending_visible), "%s/pending-visible.tsv", work);
    format_text(pending_facts, sizeof(pending_facts), "%s/pending-facts.tsv", work);
    {
        FILE* vis = fopen(pending_visible, "wb");
        FILE* facts = fopen(pending_facts, "wb");
        for (int i = 1; i <= 70; i += 1)
        {
            const char* flavor = i == 70 ? "admit" : "defer";
            const char* status = i == 70 ? "queued" : "completed";
            const char* conclusion = i == 70 ? "-" : "success";
            char request[128];
            format_text(request, sizeof(request), "20261104.9730.%d.%s", i, flavor);
            fprintf(vis, "pending\t%s\tbacklog\t%s\t%s\t%s\n", request, flavor, epoch_hash, pending_now);
            fprintf(facts,
                "run\t%d\t1\tworkflow_dispatch\t%s\t%s\t%s\t.github/workflows/9700x.yml\tnightly/%s\t%s\t%s\t1421805693\t"
                "Nightly backlog (%s) of %s [%s]\n",
                i, status, conclusion, epoch_hash, epoch_hash, pending_now, pending_now, flavor, epoch_hash, request);
        }
        fclose(vis);
        fclose(facts);
    }
    char pending_unseen[PATH_MAX];
    char pending_input[PATH_MAX];
    char pending_plan[PATH_MAX];
    format_text(pending_unseen, sizeof(pending_unseen), "%s/pending-unseen.tsv", work);
    format_text(pending_input, sizeof(pending_input), "%s/pending-input.tsv", work);
    format_text(pending_plan, sizeof(pending_plan), "%s/pending-plan.tsv", work);
    filter_out_containing(pending_active, pending_unseen, "\tadmit\t");
    const char* plan_binaries[] = { nightly_bin, nightly_sanitize };
    for (size_t i = 0; i < 2; i += 1)
    {
        concatenate_files(pending_input, pending_visible, pending_unseen);
        env_clear();
        env_add("ASAN_OPTIONS", "detect_leaks=1:abort_on_error=1");
        env_add("UBSAN_OPTIONS", "halt_on_error=1");
        if (plan_pending_run(plan_binaries[i], pending_facts, pending_input, pending_now, NULL, pending_plan) != 0)
        {
            fail("plan_pending failed");
        }
        if (!files_equal(pending_unseen, pending_input))
        {
            fail("visible requests leave only the unseen preparations pending");
        }
        expect_no_match(pending_plan, "^dispatch\t[^\t]+\tadmit\t", "a visible queued admission still prevents a second hardware dispatch");
        expect_line(pending_plan, "wait\ta hardware run is in flight", "the visible queued facts retain the hardware guard");
    }
    char pending_empty_facts[PATH_MAX];
    char pending_bad_refs[PATH_MAX];
    format_text(pending_empty_facts, sizeof(pending_empty_facts), "%s/pending-empty-facts.tsv", work);
    format_text(pending_bad_refs, sizeof(pending_bad_refs), "%s/pending-bad-refs.tsv", work);
    truncate_file(pending_empty_facts);
    write_file(pending_bad_refs, "not-a-commit\n");
    char pending_before[PATH_MAX];
    char pending_error[PATH_MAX];
    format_text(pending_before, sizeof(pending_before), "%s/pending-before.tsv", work);
    format_text(pending_error, sizeof(pending_error), "%s/pending-error.log", work);
    const char* broken_plans[] = { "malformed", "refs", "option", "overflow" };
    for (size_t i = 0; i < 4; i += 1)
    {
        concatenate_files(pending_input, pending_history, pending_active);
        const char* extra = NULL;
        char extra_buf[256];
        if (strcmp(broken_plans[i], "malformed") == 0)
        {
            FILE* file = fopen(pending_input, "ab");
            fprintf(file, "pending\t20261104.9740.1.admit\tbacklog\tadmit\tnot-a-sha\t%lld\n", pending_now_num - 600);
            fclose(file);
        }
        else if (strcmp(broken_plans[i], "refs") == 0)
        {
            format_text(extra_buf, sizeof(extra_buf), "--refs '%s'", pending_bad_refs);
            extra = extra_buf;
        }
        else if (strcmp(broken_plans[i], "option") == 0)
        {
            extra = "--attempts invalid";
        }
        else
        {
            run("cp '%s' '%s'", pending_history, pending_input);
            FILE* file = fopen(pending_input, "ab");
            for (int j = 1; j <= 65; j += 1)
            {
                fprintf(file, "pending\t20261104.9740.%d.admit\tbacklog\tadmit\t%s\t%s\n", j, epoch_hash, pending_now);
            }
            fclose(file);
        }
        if (run("cp '%s' '%s'", pending_input, pending_before) != 0)
        {
            fail("cannot save pending before");
        }
        env_clear();
        char* redirect = format_alloc("2> '%s'", pending_error);
        (void)redirect;
        // plan_pending_run redirects stdout internally; cannot append stderr via helper, add shell redirection manually.
        char states[PATH_MAX], ledger[PATH_MAX], report[PATH_MAX];
        format_text(states, sizeof(states), "%s/handoff-window/states.tsv", work);
        format_text(ledger, sizeof(ledger), "%s/handoff-window/ledger.tsv", work);
        format_text(report, sizeof(report), "%s/pending-report.md", work);
        char command[PATH_MAX * 6];
        format_text(command, sizeof(command),
                 "'%s' plan --states '%s' --ledger '%s' --facts '%s' --now '%s' --main '%s' --mode run --coordinator 9740 --pending '%s' --report '%s' %s > '%s' 2> '%s'",
                 nightly_bin, states, ledger, pending_empty_facts, pending_now, head_hash, pending_input, report,
                 extra != NULL ? extra : "", pending_plan, pending_error);
        int status = run_env(root, command);
        if (status == 0)
        {
            fail("invalid pending plan (%s) succeeded", broken_plans[i]);
        }
        if (!files_equal(pending_before, pending_input))
        {
            fail("invalid pending plan (%s) changed the handoff", broken_plans[i]);
        }
        if (nonempty_file(pending_plan))
        {
            fail("invalid pending plan (%s) emitted actions", broken_plans[i]);
        }
    }
    run("rm -f '%s'/count-*", fixtures);
    write_run_json(runs_dispatch, "900", "1", "workflow_dispatch", "completed", "\"success\"", head_hash,
                   format_alloc("nightly/%s", head_hash), "2026-11-03T21:15:00Z", "2026-11-03T22:30:00Z", repository_name,
                   format_alloc("\"Nightly snapshot (defer) of %s [20261104.9200.1.defer]\"", head_hash));
    char d_path[PATH_MAX];
    format_text(d_path, sizeof(d_path), "%s/src/d.c", history);
    write_file(d_path, "more\n");
    run("git -C '%s' add -A", history);
    git_at("1793700700", "commit -q -m later");
    char* later_value = rev_parse(history, "HEAD");
    format_text(later_hash, sizeof(later_hash), "%s", later_value);
    free(later_value);
    run("git -C '%s' -c push.negotiate=false push -q '%s' main", history, remote_path);
    truncate_file(calls_log);
    char moved_dir[PATH_MAX];
    format_text(moved_dir, sizeof(moved_dir), "%s/moved", work);
    env_clear();
    env_add("GITHUB_RUN_ID", "9200");
    env_add("NIGHTLY_NOW", now_0410_ll);
    env_add("NIGHTLY_PENDING", none_pending);
    run_coordinator(moved_dir, "window", "run");
    pattern = format_alloc("^workflow run 9700x.yml .*--ref nightly/%s -f purpose=snapshot -f hardware=admit -f snapshot=%s -f request=", head_hash, head_hash);
    expect_match(calls_log, pattern, "after main moves on, the worker gets the cycle's pinned snapshot");
    free(pattern);
    pattern = format_alloc("snapshot=%s", later_hash);
    expect_no_match(calls_log, pattern, "and never main's new head");
    free(pattern);
    if (sanitizer_status != 0)
    {
        char* log = slurp(format_alloc("%s/sanitized.log", work));
        fail("the ASan and UBSan build of nightly.c or its checks failed (status %d)\n%s", sanitizer_status, log != NULL ? log : "");
    }
    format_text(fixtures, sizeof(fixtures), "%s/worker-fixtures", work);
    setenv("FIXTURES", fixtures, 1);
    format_text(calls_log, sizeof(calls_log), "%s/calls.log", fixtures);
    char worker_fixtures[PATH_MAX];
    format_text(worker_fixtures, sizeof(worker_fixtures), "%s", fixtures);
    run("mkdir -p '%s' '%s/worker-ledger'", worker_fixtures, work);
    char worker_ledger_path[PATH_MAX];
    format_text(worker_ledger_path, sizeof(worker_ledger_path), "%s/worker-ledger/ledger.tsv", work);
    {
        FILE* file = fopen(worker_ledger_path, "wb");
        fprintf(file, "# buster-nightly-ledger 1\ncycle\t2026-11-04\t%s\t9800\t%s\n", later_hash, now_2210);
        const char* states[] = { epoch_hash, merge_hash, head_hash };
        const char* runs[] = { "9811", "9812", "9813" };
        for (size_t i = 0; i < 3; i += 1)
        {
            fprintf(file, "run\t%s\t1\t%s\tpush\tpush\t-\t1793701000\t1793702000\tok\tskip\ttargeted\tdeferred\t-\t-\t-\n", runs[i], states[i]);
        }
        fprintf(file, "run\t9814\t1\t%s\tworkflow_dispatch\tsnapshot\t20261104.9800.1.defer\t1793740200\t1793743800\tok\tskip\tfull\tdeferred\t-\t-\t-\n", later_hash);
        fprintf(file, "run\t9815\t1\t%s\tworkflow_dispatch\tsnapshot\t20261104.9800.2.admit\t1793754000\t1793754300\tok\tadmit\tfull\tcomplete\t-\t-\t-\n", later_hash);
        fclose(file);
    }
    char artifact_98001[PATH_MAX];
    format_text(artifact_98001, sizeof(artifact_98001), "%s/artifact-98001.zip", worker_fixtures);
    run("cd '%s/worker-ledger' && zip -q '%s' ledger.tsv", work, artifact_98001);
    write_file(format_alloc("%s/artifacts-9800.json", worker_fixtures),
        "{\"artifacts\":[{\"id\":98001,\"name\":\"nightly-ledger-prepare-1\",\"expired\":false}]}\n");
    truncate_file(calls_log);
    char* early_time = madrid("2026-11-04 02:10");
    long long early_num = strtoll(early_time, NULL, 10);
    char early_started[32];
    format_text(early_started, sizeof(early_started), "%lld", early_num - 20700);
    char worker_early[PATH_MAX];
    format_text(worker_early, sizeof(worker_early), "%s/worker-early", work);
    env_clear();
    env_add("GITHUB_RUN_ID", "9800");
    env_add("NIGHTLY_NOW", early_time);
    env_add("NIGHTLY_STARTED", early_started);
    env_add("NIGHTLY_PENDING", none_pending);
    run_coordinator(worker_early, "window", "run");
    pattern = format_alloc("^workflow run .*--ref nightly/%s -f purpose=backlog -f hardware=admit", head_hash);
    expect_match(calls_log, pattern, "a later worker can use the added early hours");
    free(pattern);
    pattern = format_alloc("--ref nightly/(%s|%s) .*hardware=admit", epoch_hash, merge_hash);
    expect_no_match(calls_log, pattern, "the old 04:00 workers are never admitted early");
    free(pattern);
    expect_match(format_alloc("%s/report.md", worker_early), "worker window 04:00-07:00 Europe/Madrid", "the report explains the old workers still pending");
    expect_output_line("continue=reachable", "a job that hands over does so normally with worker constraints");
    char* worker_handoff = output_value("pending");
    truncate_file(calls_log);
    char worker_continued[PATH_MAX];
    format_text(worker_continued, sizeof(worker_continued), "%s/worker-continued", work);
    char early_plus[32];
    format_text(early_plus, sizeof(early_plus), "%lld", early_num + 60);
    env_clear();
    env_add("GITHUB_RUN_ID", "9800");
    env_add("NIGHTLY_NOW", early_plus);
    env_add("NIGHTLY_SEQUENCE", "20001");
    env_add("NIGHTLY_PENDING", worker_handoff);
    run_coordinator(worker_continued, "window", "run");
    expect_no_match(calls_log, "^workflow run .*hardware=admit", "the continuation duplicates no pending hardware dispatch");
    char early_states[PATH_MAX];
    char continued_states[PATH_MAX];
    format_text(early_states, sizeof(early_states), "%s/states.tsv", worker_early);
    format_text(continued_states, sizeof(continued_states), "%s/states.tsv", worker_continued);
    if (!files_equal(early_states, continued_states))
    {
        fail("the continuation rebuilds exactly the same immutable worker windows");
    }
    truncate_file(calls_log);
    char worker_open[PATH_MAX];
    format_text(worker_open, sizeof(worker_open), "%s/worker-open", work);
    char* now_0400 = madrid("2026-11-04 04:00");
    env_clear();
    env_add("GITHUB_RUN_ID", "9800");
    env_add("NIGHTLY_NOW", now_0400);
    env_add("NIGHTLY_PENDING", none_pending);
    run_coordinator(worker_open, "window", "run");
    pattern = format_alloc("^workflow run .*--ref nightly/%s -f purpose=backlog -f hardware=admit", epoch_hash);
    expect_match(calls_log, pattern, "at 04:00 the oldest worker becomes eligible");
    free(pattern);
    truncate_file(calls_log);
    char worker_late[PATH_MAX];
    format_text(worker_late, sizeof(worker_late), "%s/worker-late", work);
    char* now_0710 = madrid("2026-11-04 07:10");
    env_clear();
    env_add("GITHUB_RUN_ID", "9800");
    env_add("NIGHTLY_NOW", now_0710);
    env_add("NIGHTLY_PENDING", none_pending);
    run_coordinator(worker_late, "window", "run");
    pattern = format_alloc("^workflow run .*--ref nightly/%s -f purpose=backlog -f hardware=admit", head_hash);
    expect_match(calls_log, pattern, "a later worker can use the added late hour");
    free(pattern);
    pattern = format_alloc("--ref nightly/(%s|%s) .*hardware=admit", epoch_hash, merge_hash);
    expect_no_match(calls_log, pattern, "the old workers are never admitted after their cutoff");
    free(pattern);
    char worker_late_ledger[PATH_MAX];
    format_text(worker_late_ledger, sizeof(worker_late_ledger), "%s/ledger.tsv", worker_late);
    pattern = format_alloc("^run.*%s.*targeted.deferred", epoch_hash);
    expect_match(worker_late_ledger, pattern, "skipping a closed worker does not mark its coverage complete");
    free(pattern);
    expect_line(worker_late_ledger, "# buster-nightly-ledger 3", "a version 1 ledger is carried forward as the current version");
    check_v2_ledger(worker_late_ledger);
    truncate_file(calls_log);
    char worker_cutoff[PATH_MAX];
    format_text(worker_cutoff, sizeof(worker_cutoff), "%s/worker-cutoff", work);
    char* now_0736 = madrid("2026-11-04 07:36");
    env_clear();
    env_add("GITHUB_RUN_ID", "9800");
    env_add("NIGHTLY_NOW", now_0736);
    env_add("NIGHTLY_PENDING", none_pending);
    run_coordinator(worker_cutoff, "window", "run");
    expect_no_match(calls_log, "^workflow run .*hardware=admit", "no new worker bypasses the global bound and 08:00 cutoff");
    format_text(fixtures, sizeof(fixtures), "%s/campaign-fixtures", work);
    setenv("FIXTURES", fixtures, 1);
    format_text(calls_log, sizeof(calls_log), "%s/calls.log", fixtures);
    char campaign_fixtures[PATH_MAX];
    format_text(campaign_fixtures, sizeof(campaign_fixtures), "%s", fixtures);
    run("mkdir -p '%s' '%s/campaign-record'", campaign_fixtures, work);
    {
        char* text = NULL;
        if (asprintf(&text,
            "{\"workflow_runs\":[{\"id\":9901,\"run_attempt\":2,\"event\":\"workflow_dispatch\",\"status\":\"completed\",\"conclusion\":\"success\","
            "\"head_sha\":\"%s\",\"path\":\".github/workflows/9700x.yml\",\"head_branch\":\"nightly/%s\","
            "\"created_at\":\"2026-11-04T03:12:00Z\",\"updated_at\":\"2026-11-04T03:30:00Z\","
            "\"head_repository\":{\"id\":1421805693},\"display_title\":\"Nightly snapshot (admit) of %s [20261104.9900.1.admit]\"}]}\n",
            head_hash, head_hash, head_hash) < 0)
        {
            fail("out of memory");
        }
        write_file(format_alloc("%s/runs-workflow_dispatch.json", campaign_fixtures), text);
        free(text);
    }
    char campaign_record_file[PATH_MAX];
    format_text(campaign_record_file, sizeof(campaign_record_file), "%s/campaign-record/record.tsv", work);
    if (run("sed -e 's/buster-coverage-record-1/buster-coverage-record-2/' -e 's/^run\t900$/run\t9901/' -e 's/^attempt\t1$/attempt\t2/' "
            "-e 's/20261104.9200.1.defer/20261104.9900.1.admit/' -e 's/^hardware\tskip$/hardware\tadmit/' "
            "-e 's/^hardware_reason\tdeferred$/hardware_reason\tadmitted/' -e 's/^test_result\tfailure$/test_result\tsuccess/' "
            "-e 's/^benchmark_result\tskipped$/benchmark_result\tsuccess/' -e 's/^window\t-$/window\topen/' "
            "-e 's/^native\t-$/native\tpassed/' -e 's/^outcome\tblocked-hosted$/outcome\tcomplete/' '%s/record.tsv' > '%s'",
            work, campaign_record_file) != 0)
    {
        fail("cannot transform campaign record");
    }
    {
        char* data = slurp(campaign_record_file);
        char* appended = format_alloc("%shardware_protocol\tcampaign\n", data != NULL ? data : "");
        write_file(campaign_record_file, appended);
        free(appended);
        free(data);
    }
    char artifact_99011[PATH_MAX];
    format_text(artifact_99011, sizeof(artifact_99011), "%s/artifact-99011.zip", campaign_fixtures);
    run("cd '%s/campaign-record' && zip -q '%s' record.tsv", work, artifact_99011);
    write_file(format_alloc("%s/artifacts-9901.json", campaign_fixtures),
        "{\"artifacts\":[{\"id\":99011,\"name\":\"coverage-record-2\",\"expired\":false}]}\n");
    build_full_jobs(full_raw, "", "success");
    char campaign_jobs[PATH_MAX];
    format_text(campaign_jobs, sizeof(campaign_jobs), "%s/campaign-jobs.json", work);
    const char* campaign_filter =
        ".jobs |= map(if .name == \"Native tests and benchmarks on Benchpress (Ryzen 7 9700X)\" then .conclusion=\"success\" else . end) | "
        ".jobs += [{name:\"Prepare native campaign on Benchpress (Ryzen 7 9700X)\",status:\"completed\",conclusion:\"success\"}] | "
        ".jobs += [\"machine\",\"object\",\"backend\",\"wavefront\"] | .jobs as $mixed | "
        ".jobs=[$mixed[] | if type == \"string\" then {name:(\"Native measurement block (\"+.+\")\"),status:\"completed\",conclusion:\"success\"} else . end] | "
        ".jobs |= to_entries | .jobs |= map(.value + {id:(1000+.key),run_id:9901,run_attempt:1}) | "
        ".jobs += [.jobs[] | select(.name == \"Native measurement block (backend)\" or .name == \"Native tests and benchmarks on Benchpress (Ryzen 7 9700X)\") | .id+=1000 | .run_attempt=2] | "
        ".total_count=(.jobs|length)";
    jq_transform(campaign_filter, full_raw, campaign_jobs);
    const char* campaign_results[] = {
        "complete", "latest-failed", "duplicate", "foreign", "missing-conclusion", "wrong-name",
        "wrong-status", "wrong-conclusion", "inexact-id", "missing-count"
    };
    char jobs_9901[PATH_MAX];
    format_text(jobs_9901, sizeof(jobs_9901), "%s/jobs-9901.json", campaign_fixtures);
    for (size_t i = 0; i < sizeof(campaign_results) / sizeof(campaign_results[0]); i += 1)
    {
        const char* result = campaign_results[i];
        const char* filter = NULL;
        if (strcmp(result, "complete") == 0)
        {
            if (run("cp '%s' '%s'", campaign_jobs, jobs_9901) != 0)
            {
                fail("cannot copy campaign jobs fixture");
            }
        }
        else
        {
            if (strcmp(result, "latest-failed") == 0)
            {
                filter = "(.jobs[] | select(.run_attempt == 2 and .name == \"Native measurement block (backend)\").conclusion)=\"failure\"";
            }
            else if (strcmp(result, "duplicate") == 0)
            {
                filter = ".jobs += [.jobs[-1] | .id=9999] | .total_count=(.jobs|length)";
            }
            else if (strcmp(result, "foreign") == 0)
            {
                filter = ".jobs[-1].run_id=42";
            }
            else if (strcmp(result, "missing-conclusion") == 0)
            {
                filter = "del(.jobs[0].conclusion)";
            }
            else if (strcmp(result, "wrong-name") == 0)
            {
                filter = ".jobs[0].name=123";
            }
            else if (strcmp(result, "wrong-status") == 0)
            {
                filter = ".jobs[0].status=null";
            }
            else if (strcmp(result, "wrong-conclusion") == 0)
            {
                filter = ".jobs[0].conclusion=false";
            }
            else if (strcmp(result, "inexact-id") == 0)
            {
                filter = ".jobs[0].id=9007199254740992";
            }
            else
            {
                filter = "del(.total_count)";
            }
            jq_transform(filter, campaign_jobs, jobs_9901);
        }
        truncate_file(calls_log);
        char campaign_dir[PATH_MAX];
        format_text(campaign_dir, sizeof(campaign_dir), "%s/campaign-%s", work, result);
        char* now_1000 = madrid("2026-11-04 10:00");
        env_clear();
        env_add("GITHUB_RUN_ID", "9900");
        env_add("NIGHTLY_NOW", now_1000);
        free(now_1000);
        run_coordinator(campaign_dir, "prepare", "dry-run");
        expect_match(calls_log, "jobs\\?per_page=100&filter=all&page=1", "v2 campaign harvest reads bounded prior attempts");
        char campaign_ledger[PATH_MAX];
        format_text(campaign_ledger, sizeof(campaign_ledger), "%s/ledger.tsv", campaign_dir);
        if (strcmp(result, "complete") == 0)
        {
            expect_match(campaign_ledger, "^run\t9901\t2\t.*\tfull\tcomplete\t", "the harvester credits all retained completed campaign jobs");
        }
        else
        {
            expect_no_match(campaign_ledger, "^run\t9901\t2\t.*\tcomplete\t", "later failures, duplicates, foreign jobs and malformed pages cannot inherit a campaign pass");
            if (strcmp(result, "latest-failed") != 0 && strcmp(result, "duplicate") != 0)
            {
                char run_jobs[PATH_MAX];
                format_text(run_jobs, sizeof(run_jobs), "%s/run-jobs.tsv", campaign_dir);
                if (nonempty_file(run_jobs))
                {
                    fail("unverified campaign job facts escaped");
                }
            }
        }
    }
    // The same admitted run whose published record can't be read, or whose artifact holds none: an invalid row, which
    // counts toward its state's attempts, not a run without a record (#5838).
    // Without a readable protocol the glue asks for the latest attempt's jobs alone, as the API's `filter=latest` gives.
    jq_transform(".jobs |= (group_by(.name) | map(max_by(.run_attempt))) | .total_count=(.jobs|length)", campaign_jobs, jobs_9901);
    const char* unreadable[] = { "record.tsv", "other.tsv" };
    for (size_t i = 0; i < sizeof(unreadable) / sizeof(unreadable[0]); i += 1)
    {
        write_file(format_alloc("%s/campaign-record/%s", work, unreadable[i]), "not a record\n");
        if (run("rm -f '%s' && cd '%s/campaign-record' && zip -q '%s' '%s'", artifact_99011, work, artifact_99011, unreadable[i]) != 0)
        {
            fail("cannot publish an unreadable record");
        }
        char unreadable_dir[PATH_MAX];
        format_text(unreadable_dir, sizeof(unreadable_dir), "%s/unreadable-%zu", work, i);
        char* now_1000 = madrid("2026-11-04 10:00");
        env_clear();
        env_add("GITHUB_RUN_ID", "9900");
        env_add("NIGHTLY_NOW", now_1000);
        free(now_1000);
        run_coordinator(unreadable_dir, "prepare", "dry-run");
        char unreadable_ledger[PATH_MAX];
        format_text(unreadable_ledger, sizeof(unreadable_ledger), "%s/ledger.tsv", unreadable_dir);
        expect_match(unreadable_ledger, "^run\t9901\t2\t.*\tsnapshot\t.*\tadmit\tnone\tinvalid\t", "a published record that can't be read makes an admitted run's row invalid");
    }
    printf("nightly glue: evidence, merge-queue coverage and stale candidates, records, first-parent states, the ledger, worker windows, the window step, dry and real coordination, overrides, failed polls, refilled preparations, refused, failed and raced branches, pending compaction, the prepare-to-window handoff and a pin that main moved past checked\n");
    (void)run("rm -rf -- '%s'", work);
    return 0;
}
