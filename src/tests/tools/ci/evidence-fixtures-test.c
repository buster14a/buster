// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Exercise the actual Bash/Git entry-point glue with disposable histories, not GitHub or the compiler.
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <errno.h>
#include <ftw.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

static unsigned checks;
static unsigned failures;
static char root[4096];
static char script[4096];
static char fixture_tool[4096];

static int remove_entry(const char *path, const struct stat *info, int kind, struct FTW *walk)
{
    (void)info;
    (void)kind;
    (void)walk;
    return remove(path) == 0 || errno == ENOENT ? 0 : -1;
}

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

static char *cap(const char *format, ...)
{
    va_list args;
    va_start(args, format);
    char *command = NULL;
    int size = vasprintf(&command, format, args);
    va_end(args);
    if (size < 0 || command == NULL)
    {
        free(command);
        return NULL;
    }
    FILE *pipe = popen(command, "r");
    free(command);
    if (pipe == NULL)
    {
        return NULL;
    }
    char buffer[8192] = { 0 };
    if (fgets(buffer, sizeof(buffer), pipe) == NULL)
    {
        buffer[0] = 0;
    }
    (void)pclose(pipe);
    buffer[strcspn(buffer, "\r\n")] = 0;
    return strdup(buffer);
}

static void note(bool condition, const char *what)
{
    checks += 1;
    if (!condition)
    {
        failures += 1;
        fprintf(stderr, "src/tests/tools/ci/evidence-fixtures-test.c: %s\n", what);
    }
}

static bool write_file(const char *path, const char *text)
{
    FILE *file = fopen(path, "wb");
    bool ok = file != NULL;
    if (file != NULL)
    {
        ok = fputs(text, file) >= 0 && fclose(file) == 0 && ok;
    }
    return ok;
}

static char *slurp(const char *path)
{
    FILE *file = fopen(path, "rb");
    char *data = NULL;
    if (file != NULL)
    {
        fseek(file, 0, SEEK_END);
        long size = ftell(file);
        rewind(file);
        data = malloc((size_t)size + 1);
        if (data != NULL)
        {
            size_t got = fread(data, 1, (size_t)size, file);
            data[got] = 0;
        }
        fclose(file);
    }
    return data;
}

static int paths_case(const char *work, int expected, size_t count, const char *const *items)
{
    char path[4096];
    snprintf(path, sizeof(path), "%s/paths", work);
    bool wrote = false;
    if (count == 0)
    {
        wrote = write_file(path, "");
    }
    else
    {
        FILE *file = fopen(path, "wb");
        wrote = file != NULL;
        if (file != NULL)
        {
            for (size_t i = 0; wrote && i < count; i += 1)
            {
                size_t length = strlen(items[i]);
                wrote = fwrite(items[i], 1, length, file) == length && fputc(0, file) != EOF;
            }
            wrote = fclose(file) == 0 && wrote;
        }
    }
    note(wrote, "cannot write fixture path list");
    int status = wrote ? sh("cd '%s' && '%s' --fixture-paths-required '%s'", root, fixture_tool, path) : 1;
    note(status == expected, "unexpected fixture_paths_required status");
    if (status != expected)
    {
        fprintf(stderr, "  expected %d got %d\n", expected, status);
    }
    return status;
}

static int required_case(const char *cwd, const char *scratch, int expected, const char *force)
{
    int status = 0;
    if (force != NULL)
    {
        status = sh("cd '%s' && '%s' --fixture-required '%s' '%s'", cwd, fixture_tool, scratch, force);
    }
    else
    {
        status = sh("cd '%s' && '%s' --fixture-required '%s'", cwd, fixture_tool, scratch);
    }
    note(status == expected, "unexpected fixture_required status");
    if (status != expected)
    {
        fprintf(stderr, "  cwd %s expected %d got %d\n", cwd, expected, status);
    }
    return status;
}

int main(void)
{
    char work[] = "/tmp/evidence-fixture-test.XXXXXX";
    if (mkdtemp(work) == NULL)
    {
        return 1;
    }
    if (getcwd(root, sizeof(root)) == NULL)
    {
        return 1;
    }
    snprintf(script, sizeof(script), "%s/src/tests/tools/ci/evidence-fixtures.c", root);
    char *root_check = cap("git rev-parse --show-toplevel");
    if (root_check != NULL && root_check[0] != 0 && access(script, R_OK) != 0)
    {
        snprintf(root, sizeof(root), "%s", root_check);
        snprintf(script, sizeof(script), "%s/src/tests/tools/ci/evidence-fixtures.c", root);
    }
    free(root_check);
    snprintf(fixture_tool, sizeof(fixture_tool), "%s/fixture-tool", work);
    if (sh("clang -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing '%s' -o '%s'", script, fixture_tool) != 0)
    {
        return 1;
    }
    const char *unrelated[] = { "src/buster/linker/link.c", "src/buster/isa.h", "docs/link.md", "README.md" };
    paths_case(work, 1, 4, unrelated);
    const char *spaced[] = { "src/space name.c", "src/line\nbreak.h" };
    paths_case(work, 1, 2, spaced);
    paths_case(work, 0, 0, NULL);
    const char *others[] = {
        "src/buster/tools/ci/nightly.c", "src/buster/tools/ci/cached-download.c", "src/tests/tools/ci/evidence-fixtures.c", "src/tests/tools/ci/feedback.c",
        ".github/workflows/9700x.yml", ".github/workflows/nightly-backfill.yml", "build.sh", "CMakeLists.txt",
        "cmake/Build.cmake", ".githooks/commit-msg", "docs/ci.md", "docs/ci-builds.md", "docs/commands/ci.md",
        "generated/new.inc", "src/generator.sh", "unknown"
    };
    for (size_t i = 0; i < sizeof(others) / sizeof(others[0]); i += 1)
    {
        const char *items[] = { "src/compiler.c", others[i] };
        paths_case(work, 0, 2, items);
    }
    char paths[4096];
    snprintf(paths, sizeof(paths), "%s/paths", work);
    write_file(paths, "src/compiler.c");
    int unterminated = sh("cd '%s' && '%s' --fixture-paths-required '%s'", root, fixture_tool, paths);
    note(unterminated == 0, "an unterminated path list was accepted");
    setenv("GIT_CONFIG_GLOBAL", "/dev/null", 1);
    setenv("GIT_CONFIG_NOSYSTEM", "1", 1);
    char repo[4096];
    char scratch[4096];
    char event_path[4096];
    char shallow[4096];
    char bin[4096];
    char log_path[4096];
    char cleaned[4096];
    char helper[4096];
    snprintf(repo, sizeof(repo), "%s/repo", work);
    snprintf(scratch, sizeof(scratch), "%s/scratch", work);
    snprintf(event_path, sizeof(event_path), "%s/event.json", work);
    snprintf(shallow, sizeof(shallow), "%s/shallow", work);
    snprintf(bin, sizeof(bin), "%s/bin", work);
    snprintf(log_path, sizeof(log_path), "%s/run.log", work);
    snprintf(cleaned, sizeof(cleaned), "%s/cleaned", work);
    snprintf(helper, sizeof(helper), "%s/helper.sh", work);
    mkdir(scratch, 0755);
    bool ok = sh("git -c init.templateDir= init -q -b main '%s' && git -C '%s' config user.name Fixture && git -C '%s' config user.email fixture@example.invalid && mkdir -p '%s/src' '%s/src/buster/tools/ci' && printf 'base\\n' > '%s/src/compiler.c' && printf 'infrastructure\\n' > '%s/src/buster/tools/ci/helper.sh' && git -C '%s' add . && git -C '%s' commit -qm base && git -C '%s' checkout -qb feature && printf 'changed compiler\\n' > '%s/src/compiler.c' && git -C '%s' commit -qam compiler && git -C '%s' checkout -q main && git -C '%s' merge --no-ff -qm merge feature", repo, repo, repo, repo, repo, repo, repo, repo, repo, repo, repo, repo, repo, repo) == 0;
    char *base = cap("git -C '%s' rev-parse HEAD^1", repo);
    char *head = cap("git -C '%s' rev-parse HEAD^2", repo);
    char *merge = cap("git -C '%s' rev-parse HEAD", repo);
    ok = ok && base != NULL && head != NULL && merge != NULL;
    note(ok, "cannot create fixture history");
    setenv("GITHUB_ACTIONS", "true", 1);
    setenv("GITHUB_EVENT_NAME", "pull_request", 1);
    setenv("GITHUB_SHA", merge != NULL ? merge : "", 1);
    setenv("GITHUB_EVENT_PATH", event_path, 1);
    if (ok)
    {
        sh("jq -n --arg base '%s' --arg head '%s' '{pull_request:{base:{sha:$base},head:{sha:$head}}}' > '%s'", base, head, event_path);
        required_case(repo, scratch, 1, NULL);
        required_case(repo, scratch, 0, "true");
        setenv("GITHUB_ACTIONS", "", 1);
        required_case(repo, scratch, 0, NULL);
        setenv("GITHUB_ACTIONS", "true", 1);
        setenv("GITHUB_EVENT_NAME", "", 1);
        required_case(repo, scratch, 0, NULL);
        const char *events[] = { "push", "schedule", "workflow_dispatch", "merge_group", "pull_request_target" };
        for (size_t i = 0; i < sizeof(events) / sizeof(events[0]); i += 1)
        {
            setenv("GITHUB_EVENT_NAME", events[i], 1);
            required_case(repo, scratch, 0, NULL);
        }
        setenv("GITHUB_EVENT_NAME", "pull_request", 1);
        char missing[4096];
        snprintf(missing, sizeof(missing), "%s/missing", work);
        setenv("GITHUB_EVENT_PATH", missing, 1);
        required_case(repo, scratch, 0, NULL);
        setenv("GITHUB_EVENT_PATH", event_path, 1);
        setenv("GITHUB_SHA", base, 1);
        required_case(repo, scratch, 0, NULL);
        setenv("GITHUB_SHA", merge, 1);
        write_file(event_path, "{}\n");
        required_case(repo, scratch, 0, NULL);
        write_file(event_path, "not json\n");
        required_case(repo, scratch, 0, NULL);
        sh("jq -n --arg base '%s' --arg head '%s' '{pull_request:{base:{sha:$base},head:{sha:$head}}}' > '%s'", head, base, event_path);
        required_case(repo, scratch, 0, NULL);
        sh("jq -n --arg base '%s' --arg head '%s' '{pull_request:{base:{sha:$base},head:{sha:$head}}}' > '%s'", base, head, event_path);
        sh("printf 'uncommitted\\n' >> '%s/src/compiler.c'", repo);
        required_case(repo, scratch, 0, NULL);
        sh("git -C '%s' checkout -q -- src/compiler.c", repo);
        required_case(repo, scratch, 1, NULL);
        sh("git -C '%s' checkout -q --detach '%s'", repo, head);
        setenv("GITHUB_SHA", head, 1);
        required_case(repo, scratch, 0, NULL);
        sh("git -C '%s' checkout -q --detach '%s'", repo, merge);
        setenv("GITHUB_SHA", merge, 1);
        sh("git -c init.templateDir= clone -q --depth 1 'file://%s' '%s'", repo, shallow);
        required_case(shallow, scratch, 0, NULL);
        mkdir(bin, 0755);
        char fake_git[4096];
        snprintf(fake_git, sizeof(fake_git), "%s/git", bin);
        write_file(fake_git, "#!/bin/sh\nexit 1\n");
        chmod(fake_git, 0755);
        char *old_path = getenv("PATH");
        char saved_path[8192];
        snprintf(saved_path, sizeof(saved_path), "%s", old_path != NULL ? old_path : "/usr/bin:/bin");
        char new_path[16384];
        snprintf(new_path, sizeof(new_path), "%s:%s", bin, saved_path);
        setenv("PATH", new_path, 1);
        required_case(repo, scratch, 0, NULL);
        setenv("PATH", saved_path, 1);
        sh("git -C '%s' checkout -q feature && git -C '%s' mv src/buster/tools/ci/helper.sh src/moved.c && git -C '%s' commit -qm rename", repo, repo, repo);
        char *renamed = cap("git -C '%s' rev-parse HEAD", repo);
        sh("git -C '%s' checkout -q --detach '%s' && git -C '%s' merge --no-ff -qm rename-merge feature", repo, base, repo);
        char *rename_merge = cap("git -C '%s' rev-parse HEAD", repo);
        if (renamed != NULL && rename_merge != NULL)
        {
            setenv("GITHUB_SHA", rename_merge, 1);
            sh("jq -n --arg base '%s' --arg head '%s' '{pull_request:{base:{sha:$base},head:{sha:$head}}}' > '%s'", base, renamed, event_path);
            required_case(repo, scratch, 0, NULL);
        }
        else
        {
            note(false, "cannot resolve rename commits");
        }
        free(renamed);
        free(rename_merge);
    }
    write_file(helper, "trap 'printf cleaned > \"$1\"' EXIT\nexit 7\n");
    int failure_status = sh("cd '%s' && '%s' --fixture-run failure bash '%s' '%s' > '%s' 2>&1", root, fixture_tool, helper, cleaned, log_path);
    char *cleaned_data = slurp(cleaned);
    char *run_log = slurp(log_path);
    note(failure_status == 7, "the reporter lost the child exit status");
    note(cleaned_data != NULL && strcmp(cleaned_data, "cleaned") == 0, "the reporter returned before cleanup");
    note(run_log != NULL && strstr(run_log, "completed in ") != NULL && strstr(run_log, "s including cleanup (status=7)") != NULL, "missing failure timing");
    free(cleaned_data);
    free(run_log);
    write_file(helper, "exit 0\n");
    int success_status = sh("cd '%s' && '%s' --fixture-run success bash '%s' > '%s' 2>&1", root, fixture_tool, helper, log_path);
    run_log = slurp(log_path);
    note(success_status == 0, "success fixture run failed");
    note(run_log != NULL && strstr(run_log, "status=0") != NULL, "missing success timing");
    free(run_log);
    free(base);
    free(head);
    free(merge);
    (void)nftw(work, remove_entry, 32, FTW_DEPTH | FTW_PHYS);
    if (failures == 0)
    {
        printf("evidence fixture selection: %u cases and reporter cleanup/status checks passed\n", checks);
    }
    return failures == 0 ? 0 : 1;
}
