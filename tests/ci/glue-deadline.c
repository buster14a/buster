// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The deadline of 9700x.yml's CI glue fixtures (#5963): runs the step's own text on made-up fixtures, two at a time with
// limits of seconds. Two that ignore SIGTERM hold both workers past the step's limit, with more fixtures waiting than
// workers: the two are killed and named with their logs, the waiting ones fail without starting, and the step ends in
// time. Run from the repository root.
#define _GNU_SOURCE
#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define DEADLINE_INDENT 10

static unsigned deadline_failures;

static void check(bool condition, const char* what)
{
    if (!condition)
    {
        deadline_failures += 1;
        fprintf(stderr, "glue-deadline fixture: FAIL: %s\n", what);
    }
}

static char* read_text(const char* path)
{
    char* text = NULL;
    FILE* file = fopen(path, "rb");
    if (file != NULL && fseek(file, 0, SEEK_END) == 0)
    {
        const long size = ftell(file);
        if (size >= 0 && fseek(file, 0, SEEK_SET) == 0)
        {
            text = calloc(1, (size_t)size + 1);
            if (text != NULL && fread(text, 1, (size_t)size, file) != (size_t)size)
            {
                free(text);
                text = NULL;
            }
        }
    }
    if (file != NULL)
    {
        fclose(file);
    }
    return text;
}

// `text` with its one `from` replaced by `to`; NULL, which every later step passes on, where it hasn't exactly one.
static char* replaced(char* text, const char* from, const char* to)
{
    char* result = NULL;
    char* at = text != NULL ? strstr(text, from) : NULL;
    if (at != NULL && strstr(at + 1, from) == NULL)
    {
        const size_t size = strlen(text) + strlen(to) + 1;
        result = malloc(size);
        if (result != NULL)
        {
            snprintf(result, size, "%.*s%s%s", (int)(at - text), text, to, at + strlen(from));
        }
    }
    check(result != NULL, from);
    free(text);
    return result;
}

// The glue step's script, without the workflow's indentation.
static char* step_script(void)
{
    char* workflow = read_text(".github/workflows/9700x.yml");
    char* script = NULL;
    char* begin = workflow != NULL ? strstr(workflow, "      - name: Test the nightly glue and the 9700X's caches against fixtures\n") : NULL;
    begin = begin != NULL ? strstr(begin, "        run: |\n") : NULL;
    if (begin != NULL)
    {
        begin = strchr(begin, '\n') + 1;
        script = calloc(1, strlen(begin) + 1);
    }
    size_t length = 0;
    bool inside = script != NULL;
    for (char* line = begin; inside; )
    {
        char* end = strchr(line, '\n');
        const size_t size = end != NULL ? (size_t)(end - line) : strlen(line);
        const bool indented = size > DEADLINE_INDENT && strspn(line, " ") >= DEADLINE_INDENT;
        inside = end != NULL && (size == 0 || indented);
        if (inside && indented)
        {
            memcpy(script + length, line + DEADLINE_INDENT, size - DEADLINE_INDENT);
            length += size - DEADLINE_INDENT;
        }
        if (inside)
        {
            script[length] = '\n';
            length += 1;
            line = end + 1;
        }
    }
    free(workflow);
    check(script != NULL, "9700x.yml has the glue step");
    return script;
}

// `script` with the lines of its `fixtures` array replaced by `fixtures`.
static char* with_fixtures(char* script, const char* fixtures)
{
    char* result = NULL;
    char* begin = script != NULL ? strstr(script, "fixtures=(\n") : NULL;
    char* end = begin != NULL ? strstr(begin, "\n)\n") : NULL;
    if (end != NULL)
    {
        const size_t size = strlen(script) + strlen(fixtures) + 1;
        result = malloc(size);
        if (result != NULL)
        {
            snprintf(result, size, "%.*sfixtures=(\n%s%s", (int)(begin - script), script, fixtures, end);
        }
    }
    check(result != NULL, "the step has a list of fixtures");
    free(script);
    return result;
}

int main(void)
{
    char work[] = "/tmp/glue-deadline-XXXXXX";
    const bool made = mkdtemp(work) != NULL;
    check(made, "a work directory");
    char* script = with_fixtures(step_script(),
        "'good|echo a good log'\n"
        "'bad|echo a bad log; exit 3'\n"
        "'stubborn-1|trap \"\" TERM; echo log 1 before the hang; while :; do sleep 0.1; done'\n"
        "'stubborn-2|trap \"\" TERM; echo log 2 before the hang; while :; do sleep 0.1; done'\n"
        "'waiting-1|echo started late'\n"
        "'waiting-2|echo started late'\n"
        "'waiting-3|echo started late'\n"
        "'waiting-4|echo started late'\n"
        "'waiting-5|echo started late'");
    script = replaced(script, "jobs=$(nproc)", "jobs=2");
    script = replaced(script, "fixture_limit=360", "fixture_limit=2");
    script = replaced(script, "suite_limit=480", "suite_limit=3");
    script = replaced(script, "--kill-after=10", "--kill-after=1");
    char path[PATH_MAX];
    char output[PATH_MAX];
    snprintf(path, sizeof(path), "%s/step.sh", work);
    snprintf(output, sizeof(output), "%s/output", work);
    FILE* file = made && script != NULL ? fopen(path, "wb") : NULL;
    bool written = file != NULL && fputs(script, file) >= 0;
    written = file != NULL && fclose(file) == 0 && written;
    check(written, "the step's script is written");
    if (written)
    {
        char command[3 * PATH_MAX];
        snprintf(command, sizeof(command), "RUNNER_TEMP=%s GITHUB_STEP_SUMMARY=/dev/null timeout --kill-after=5 60 bash %s > %s 2>&1", work, path, output);
        struct timespec before;
        struct timespec after;
        clock_gettime(CLOCK_MONOTONIC, &before);
        const int status = system(command);
        clock_gettime(CLOCK_MONOTONIC, &after);
        const unsigned failures_before = deadline_failures;
        char* log = read_text(output);
        const char* text = log != NULL ? log : "";
        check(WIFEXITED(status) && WEXITSTATUS(status) == 1, "the step fails with status 1");
        check(after.tv_sec - before.tv_sec < 30, "the step ends within its limits");
        check(strstr(text, "| `good` | PASS |") != NULL, "a fixture that passes is reported so");
        check(strstr(text, "a good log\n") != NULL, "a fixture that passes keeps its log");
        check(strstr(text, "| `bad` | FAIL (3) |") != NULL, "a fixture that fails keeps its status");
        check(strstr(text, "| `stubborn-1` | FAIL (timed out after 2 s) |") != NULL, "a fixture that hangs is named");
        check(strstr(text, "| `stubborn-2` | FAIL (timed out after 2 s) |") != NULL, "a second one that hangs is named");
        check(strstr(text, "\nlog 1 before the hang\n") != NULL && strstr(text, "\nlog 2 before the hang\n") != NULL, "hung fixtures keep their logs");
        for (uint32_t i = 1; i <= 5; i += 1)
        {
            char row[64];
            snprintf(row, sizeof(row), "| `waiting-%u` | FAIL (not run: ", i);
            check(strstr(text, row) != NULL, "a fixture still waiting at the step's limit is reported as not run");
        }
        check(strstr(text, "started late") == NULL, "no fixture starts after the step's limit");
        if (deadline_failures != failures_before)
        {
            fprintf(stderr, "the step printed:\n%s", text);
        }
        free(log);
    }
    free(script);
    if (made)
    {
        unlink(path);
        unlink(output);
        rmdir(work);
    }
    if (deadline_failures == 0)
    {
        printf("glue-deadline fixture: the step's limits kill, name and report hung and waiting fixtures\n");
    }
    return deadline_failures == 0 ? 0 : 1;
}
