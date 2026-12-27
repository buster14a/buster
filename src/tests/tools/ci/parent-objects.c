// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Exercise the first-parent object cache provenance, restoration, rejection and publication boundaries without
// GitHub credentials, a real toolchain or host package manager.
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <errno.h>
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

static char root[PATH_MAX];
static char work[PATH_MAX];
static char tool_path[PATH_MAX];
static char runner_temp[PATH_MAX];
static char settings[PATH_MAX];
static char base_parent[PATH_MAX];

static int remove_entry(const char* path, const struct stat* info, int kind, struct FTW* walk)
{
    (void)info;
    (void)kind;
    (void)walk;
    return remove(path) == 0 || errno == ENOENT ? 0 : -1;
}

static void cleanup_work(void)
{
    if (work[0] != 0)
    {
        (void)nftw(work, remove_entry, 32, FTW_DEPTH | FTW_PHYS);
    }
}

static void fail(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    fputs("src/tests/tools/ci/parent-objects.c: ", stderr);
    vfprintf(stderr, format, arguments);
    fputc('\n', stderr);
    va_end(arguments);
    exit(1);
}

static int status_value(int raw)
{
    return raw < 0 ? 1 : WIFEXITED(raw) ? WEXITSTATUS(raw) : WIFSIGNALED(raw) ? 128 + WTERMSIG(raw) : 1;
}

static int run_shell(const char* format, ...)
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
        result = status_value(raw);
    }
    free(command);
    return result;
}

static void must_shell(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    char* command = NULL;
    int size = vasprintf(&command, format, arguments);
    va_end(arguments);
    if (size < 0 || command == NULL)
    {
        fail("cannot build a fixture command");
    }
    int status = run_shell("%s", command);
    if (status != 0)
    {
        fprintf(stderr, "command: %s\n", command);
        free(command);
        fail("fixture command failed with status %d", status);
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
    if (size < 0 || command == NULL)
    {
        fail("cannot build a capture command");
    }
    FILE* pipe = popen(command, "r");
    free(command);
    if (pipe == NULL)
    {
        fail("cannot capture a fixture command");
    }
    char buffer[4096] = { 0 };
    if (fgets(buffer, sizeof(buffer), pipe) == NULL)
    {
        buffer[0] = 0;
    }
    int raw = pclose(pipe);
    int status = status_value(raw);
    if (status != 0)
    {
        fail("capture command failed with status %d", status);
    }
    buffer[strcspn(buffer, "\r\n")] = 0;
    return strdup(buffer);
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

static void must_write(const char* path, const char* text)
{
    if (!write_text(path, text))
    {
        fail("cannot write %s", path);
    }
}

static char* format_alloc(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    char* text = NULL;
    int size = vasprintf(&text, format, arguments);
    va_end(arguments);
    if (size < 0 || text == NULL)
    {
        free(text);
        fail("cannot allocate formatted text");
    }
    return text;
}

static char* read_text(const char* path, size_t* length_out)
{
    FILE* file = fopen(path, "rb");
    char* data = NULL;
    size_t length = 0;
    if (file != NULL)
    {
        if (fseek(file, 0, SEEK_END) == 0)
        {
            long size = ftell(file);
            if (size >= 0)
            {
                rewind(file);
                data = malloc((size_t)size + 1);
                if (data != NULL)
                {
                    length = fread(data, 1, (size_t)size, file);
                    data[length] = 0;
                }
            }
        }
        fclose(file);
    }
    if (length_out != NULL)
    {
        *length_out = length;
    }
    return data;
}

static bool copy_text(const char* source, const char* destination)
{
    size_t length = 0;
    char* data = read_text(source, &length);
    bool ok = data != NULL && write_text(destination, data);
    if (ok)
    {
        FILE* file = fopen(destination, "wb");
        ok = file != NULL && fwrite(data, 1, length, file) == length && fclose(file) == 0;
    }
    free(data);
    return ok;
}

static bool file_contains(const char* path, const char* needle)
{
    char* data = read_text(path, NULL);
    bool found = data != NULL && strstr(data, needle) != NULL;
    free(data);
    return found;
}

static bool file_has_line(const char* path, const char* line)
{
    FILE* file = fopen(path, "r");
    bool found = false;
    if (file != NULL)
    {
        char buffer[8192];
        while (!found && fgets(buffer, sizeof(buffer), file) != NULL)
        {
            buffer[strcspn(buffer, "\r\n")] = 0;
            found = strcmp(buffer, line) == 0;
        }
        fclose(file);
    }
    return found;
}

static bool file_has_prefix_line(const char* path, const char* prefix)
{
    FILE* file = fopen(path, "r");
    bool found = false;
    if (file != NULL)
    {
        char buffer[8192];
        while (!found && fgets(buffer, sizeof(buffer), file) != NULL)
        {
            found = strncmp(buffer, prefix, strlen(prefix)) == 0;
        }
        fclose(file);
    }
    return found;
}

static void set_env(const char* name, const char* value)
{
    if (setenv(name, value, 1) != 0)
    {
        fail("cannot set %s", name);
    }
}

static char current_directory[PATH_MAX];
static char offline_root[PATH_MAX];

static void set_paths_for(const char* scenario)
{
    snprintf(runner_temp, sizeof(runner_temp), "%s/%s", work, scenario);
    snprintf(offline_root, sizeof(offline_root), "%s/offline", runner_temp);
    snprintf(current_directory, sizeof(current_directory), "%s/parent-objects", offline_root);
    snprintf(settings, sizeof(settings), "%s/env", runner_temp);
    set_env("RUNNER_TEMP", runner_temp);
    set_env("GITHUB_ENV", settings);
    set_env("BUSTER_HOSTED_OFFLINE", offline_root);
}

static void check_case(const char* scenario, bool accepted)
{
    set_paths_for(scenario);
    must_shell("mkdir '%s'", runner_temp);
    const char* repository = getenv("BUSTER_SANITIZER");
    char proof[PATH_MAX];
    snprintf(proof, sizeof(proof), "%s/%s.commit", current_directory, base_parent);
    const char* eighth = getenv("EIGHTH");
    const char* ninth = getenv("NINTH");
    const char* side = getenv("SIDE");
    must_shell(": > '%s/gh-requests'", work);
    must_shell("cd '%s/preparation' && '%s' prepare '%s' > '%s/log' 2>&1", work, tool_path, current_directory, runner_temp);
    char saved_requests[PATH_MAX];
    snprintf(saved_requests, sizeof(saved_requests), "%s/gh-requests", runner_temp);
    if (!copy_text(format_alloc("%s/gh-requests", work), saved_requests))
    {
        fail("cannot save gh requests");
    }
    if (strcmp(scenario, "changed-proof") == 0)
    {
        must_shell("printf 'changed\\n' >> '%s'", proof);
    }
    else if (strcmp(scenario, "missing-proof") == 0)
    {
        must_shell("rm -f '%s'", proof);
    }
    else if (strcmp(scenario, "second-parent-receipt") == 0)
    {
        must_shell("sed -i 's/%s/%s/g' '%s/%s'", eighth, side, current_directory, repository);
    }
    else if (strcmp(scenario, "ninth-parent-receipt") == 0)
    {
        must_shell("cd '%s/history' && git cat-file commit '%s' > '%s/%s.commit'", work, eighth, current_directory, eighth);
        must_shell("sed -i 's/%s/%s/g' '%s/%s'", eighth, ninth, current_directory, repository);
    }
    else if (strcmp(scenario, "same-run-receipt") == 0)
    {
        must_shell("sed -i 's/\\b50\\b/%s/' '%s/%s'", getenv("GITHUB_RUN_ID"), current_directory, repository);
    }
    must_shell("cd '%s/repo' && '%s' setup >> '%s/log' 2>&1", work, tool_path, runner_temp);
    char expected_line[PATH_MAX + 256];
    snprintf(expected_line, sizeof(expected_line), "CCACHE_REMOTE_STORAGE=file:%s/parent-objects/restored @layout=local", runner_temp);
    if (accepted)
    {
        if (!file_has_line(settings, expected_line))
        {
            fail("scenario %s was not accepted", scenario);
        }
        char left[PATH_MAX];
        char right[PATH_MAX];
        snprintf(left, sizeof(left), "%s/records/a/b/12345678901234567890123456789012345678", work);
        snprintf(right, sizeof(right), "%s/parent-objects/restored/a/b/12345678901234567890123456789012345678", runner_temp);
        if (run_shell("cmp -s '%s' '%s'", left, right) != 0)
        {
            fail("scenario %s restored different bytes", scenario);
        }
    }
    else if (file_has_prefix_line(settings, "CCACHE_REMOTE_STORAGE="))
    {
        fail("scenario %s was accepted", scenario);
    }
}

static void write_json_digest_artifact(const char* artifact_path, const char* digest)
{
    char* payload = format_alloc(
        "{\"artifacts\":[{\"id\":60,\"expired\":false,\"name\":\"compiler-objects-vector-address-O3-1\","
        "\"size_in_bytes\":1000,\"workflow_run\":{\"id\":50,\"head_sha\":\"%s\"},\"digest\":\"sha256:%s\"}]}\n",
        getenv("PARENT"), digest);
    must_write(artifact_path, payload);
    free(payload);
}

static void update_artifact_head(const char* sha)
{
    must_shell("cd '%s' && jq --arg sha '%s' '.artifacts[0].workflow_run.head_sha=$sha' artifact.good > artifact.json", work, sha);
}

static void update_run_head(const char* sha)
{
    must_shell("cd '%s' && jq --arg sha '%s' '.workflow_runs[0].head_sha=$sha' run.good > run.json", work, sha);
}

static void refresh_archive(void)
{
    must_shell("cd '%s' && rm -f archive.zip && (cd records && zip -q '%s/archive.zip' a/b/*)", work, work);
    char* digest = capture("sha256sum '%s/archive.zip' | cut -c 1-64", work);
    must_shell("cd '%s' && jq --arg digest 'sha256:%s' '.artifacts[0].digest=$digest' artifact.good > artifact.json", work, digest);
    free(digest);
}

int main(void)
{
    if (getcwd(root, sizeof(root)) == NULL)
    {
        return 1;
    }
    char template[] = "/tmp/parent-objects-fixture.XXXXXX";
    if (mkdtemp(template) == NULL)
    {
        return 1;
    }
    snprintf(work, sizeof(work), "%s", template);
    atexit(cleanup_work);
    must_shell("mkdir -p '%s/repo/src/buster/tools/ci' '%s/bin' '%s/records/a/b'", work, work, work);
    must_shell("git -C '%s/repo' init -q", work);
    must_shell("git -C '%s/repo' config user.name fixture", work);
    must_shell("git -C '%s/repo' config user.email fixture@example.invalid", work);
    for (int generation = 1; generation <= 8; generation += 1)
    {
        must_shell("git -C '%s/repo' -c user.name=fixture -c user.email=fixture@example.invalid commit --allow-empty -qm 'generation %d'", work, generation);
    }
    char* tree = capture("git -C '%s/repo' rev-parse 'HEAD^{tree}'", work);
    char* side = capture("git -C '%s/repo' -c user.name=fixture -c user.email=fixture@example.invalid commit-tree '%s' -p HEAD -m side", work, tree);
    char* merge = capture("git -C '%s/repo' -c user.name=fixture -c user.email=fixture@example.invalid commit-tree '%s' -p HEAD -p '%s' -m merge", work, tree, side);
    must_shell("git -C '%s/repo' update-ref HEAD '%s'", work, merge);
    char* parent = capture("git -C '%s/repo' rev-parse HEAD", work);
    snprintf(base_parent, sizeof(base_parent), "%s", parent);
    must_write(format_alloc("%s/repo/input", work), "parent fixture\n");
    must_shell("git -C '%s/repo' add input && git -C '%s/repo' -c user.name=fixture -c user.email=fixture@example.invalid commit -qm candidate", work, work);
    must_shell("mv '%s/repo' '%s/history'", work, work);
    must_shell("git clone -q --depth 1 'file://%s/history' '%s/repo'", work, work);
    must_shell("git clone -q --depth 9 'file://%s/history' '%s/preparation'", work, work);
    char* eighth = capture("git -C '%s/history' rev-parse HEAD~8", work);
    char* ninth = capture("git -C '%s/history' rev-parse HEAD~9", work);
    must_shell("mkdir -p '%s/repo/src/buster/tools/ci'", work);
    must_shell("mkdir '%s/ccache-4.14.4-linux-x86_64-glibc'", work);
    must_write(format_alloc("%s/ccache-4.14.4-linux-x86_64-glibc/ccache", work), "#!/bin/sh\nexec \"$@\"\n");
    must_shell("chmod +x '%s/ccache-4.14.4-linux-x86_64-glibc/ccache'", work);
    must_write(format_alloc("%s/ccache-4.14.4-linux-x86_64-glibc/LICENSE.md", work), "");
    must_shell("cd '%s' && tar -czf tool.tar.gz ccache-4.14.4-linux-x86_64-glibc", work);
    char* tool_digest = capture("sha256sum '%s/tool.tar.gz' | cut -c 1-64", work);
    must_shell("mkdir -p '%s/repo/src/buster/tools/dev/performance'", work);
    char* source_tool_path = format_alloc("%s/src/buster/tools/ci/parent-objects.c", root);
    char* core_source = format_alloc("%s/src/buster/tools/dev/performance/core.c", root);
    size_t source_length = 0;
    char* source_text = read_text(source_tool_path, &source_length);
    if (source_text == NULL)
    {
        fail("cannot read src/buster/tools/ci/parent-objects.c");
    }
    const char* old_digest = "239cfd2344a3de92629c7a517fea55f6d81f72bfcfae16075e6415628a57202a";
    char* replacement = strstr(source_text, old_digest);
    if (replacement == NULL)
    {
        fail("parent-objects.c has no release digest");
    }
    char* modified = format_alloc("%.*s%s%s", (int)(replacement - source_text), source_text, tool_digest, replacement + strlen(old_digest));
    must_write(format_alloc("%s/repo/src/buster/tools/ci/parent-objects.c", work), modified);
    free(source_text);
    free(modified);
    if (run_shell("cp '%s' '%s/repo/src/buster/tools/dev/performance/core.c'", core_source, work) != 0)
    {
        fail("cannot copy the SHA-256 core");
    }
    snprintf(tool_path, sizeof(tool_path), "%s/repo/src/buster/tools/ci/parent-objects", work);
    must_shell("clang -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing '%s/repo/src/buster/tools/ci/parent-objects.c' -o '%s'", work, tool_path);
    must_shell("mkdir -p '%s/preparation/src/buster/tools/ci'", work);
    must_write(format_alloc("%s/preparation/src/buster/tools/ci/cached-download", work), "#!/bin/sh\ncp \"$FIXTURE/tool.tar.gz\" \"$3\"\n");
    must_shell("chmod +x '%s/preparation/src/buster/tools/ci/cached-download'", work);
    must_write(format_alloc("%s/repo/src/buster/tools/ci/hosted-product", work), "#!/bin/sh\necho fixture-toolchain\n");
    must_shell("chmod +x '%s/repo/src/buster/tools/ci/hosted-product'", work);
    must_write(format_alloc("%s/records/a/b/12345678901234567890123456789012345678", work), "record\n");
    must_shell("cd '%s/records' && zip -q '%s/archive.zip' a/b/12345678901234567890123456789012345678", work, work);
    char* digest = capture("sha256sum '%s/archive.zip' | cut -c 1-64", work);
    char* path_value = format_alloc("%s/bin:%s", work, getenv("PATH") != NULL ? getenv("PATH") : "/usr/bin:/bin");
    set_env("PATH", path_value);
    free(path_value);
    set_env("FIXTURE", work);
    set_env("GITHUB_REPOSITORY", "owner/project");
    set_env("GITHUB_REPOSITORY_ID", "42");
    char* head_sha = capture("git -C '%s/repo' rev-parse HEAD", work);
    set_env("GITHUB_SHA", head_sha);
    set_env("GITHUB_EVENT_NAME", "merge_group");
    set_env("GITHUB_RUN_ATTEMPT", "1");
    set_env("GITHUB_RUN_ID", "51");
    set_env("BUSTER_VECTOR_ITEM", "a1");
    set_env("BUSTER_SANITIZER", "address");
    set_env("BUSTER_SANITIZER_OPTIMIZATION", "3");
    set_env("BUSTER_HOST_ARCH", "vector");
    set_env("ImageOS", "ubuntu26");
    set_env("ImageVersion", "fixture");
    set_env("BUSTER_PARENT_DOWNLOAD_BACKOFF", "0");
    set_env("PARENT", parent);
    set_env("EIGHTH", eighth);
    set_env("NINTH", ninth);
    set_env("SIDE", side);
    must_write(format_alloc("%s/bin/dpkg-query", work), "#!/bin/sh\nprintf 'pkg1 1.0\\npkg0 2.0\\n'\n");
    must_shell("chmod +x '%s/bin/dpkg-query'", work);
    const char* gh_script =
        "#!/usr/bin/env bash\n"
        "set -eu\n"
        "[ \"$1\" = api ]\n"
        "printf '%s\\n' \"$2\" >> \"$FIXTURE/gh-requests\"\n"
        "case \"$2\" in\n"
        "    \"repos/owner/project/actions/workflows/9700x.yml/runs?event=merge_group&status=success&head_sha=$PARENT&per_page=5\") cat \"$FIXTURE/run.json\" ;;\n"
        "    \"repos/owner/project/actions/workflows/9700x.yml/runs?event=merge_group&status=success&head_sha=${OTHER_PARENT:-absent}&per_page=5\") cat \"$FIXTURE/other.json\" ;;\n"
        "    \"repos/owner/project/actions/workflows/9700x.yml/runs?event=merge_group&status=success&head_sha=\"*\"&per_page=5\") echo '{\"workflow_runs\":[]}' ;;\n"
        "    'repos/owner/project/actions/runs/50/artifacts?name=compiler-objects-vector-address-O3-1&per_page=2') cat \"$FIXTURE/artifact.json\" ;;\n"
        "    'repos/owner/project/actions/runs/50/artifacts?name=compiler-objects-vector-none-O3-1&per_page=2') jq '.artifacts[0].name=\"compiler-objects-vector-none-O3-1\"' \"$FIXTURE/artifact.json\" ;;\n"
        "    repos/owner/project/actions/artifacts/60/zip)\n"
        "        if [ -f \"$FIXTURE/fail_downloads\" ]; then\n"
        "            rem=$(cat \"$FIXTURE/fail_downloads\")\n"
        "            if [ \"${rem:-0}\" -gt 0 ]; then\n"
        "                printf '%d\\n' \"$((rem - 1))\" > \"$FIXTURE/fail_downloads\"\n"
        "                echo 'simulated artifact download failure' >&2\n"
        "                exit \"${FIXTURE_DOWNLOAD_EXIT:-1}\"\n"
        "            fi\n"
        "        fi\n"
        "        cat \"$FIXTURE/archive.zip\" ;;\n"
        "    *) exit 1 ;;\n"
        "esac\n";
    must_write(format_alloc("%s/bin/gh", work), gh_script);
    must_shell("chmod +x '%s/bin/gh'", work);
    char* run_good = format_alloc(
        "{\"workflow_runs\":[{\"id\":50,\"run_attempt\":1,\"event\":\"merge_group\",\"status\":\"completed\",\"conclusion\":\"success\","
        "\"path\":\".github/workflows/9700x.yml\",\"head_branch\":\"gh-readonly-queue/main/pr-1-fixture\",\"head_sha\":\"%s\","
        "\"repository\":{\"id\":42},\"head_repository\":{\"id\":42}}]}\n",
        parent);
    must_write(format_alloc("%s/run.good", work), run_good);
    write_json_digest_artifact(format_alloc("%s/artifact.good", work), digest);
    if (!copy_text(format_alloc("%s/run.good", work), format_alloc("%s/run.json", work)) ||
        !copy_text(format_alloc("%s/artifact.good", work), format_alloc("%s/artifact.json", work)))
    {
        fail("cannot initialize fixture JSON");
    }
    check_case("success", true);
    if (!file_contains(format_alloc("%s/log", runner_temp), "distance 1,"))
    {
        fail("success did not report distance 1");
    }
    set_env("OTHER_PARENT", eighth);
    must_shell("cd '%s' && jq --arg sha '%s' '.workflow_runs[0].head_sha=$sha' run.good > other.json", work, eighth);
    check_case("prefer-nearest", true);
    if (!file_contains(format_alloc("%s/log", runner_temp), "distance 1,"))
    {
        fail("prefer-nearest did not choose the nearest parent");
    }
    check_case("same-run-receipt", false);
    set_env("PARENT", eighth);
    set_env("OTHER_PARENT", parent);
    must_shell("cd '%s' && jq '.workflow_runs[0].status=\"in_progress\" | .workflow_runs[0].conclusion=null' run.good > other.json", work);
    update_run_head(eighth);
    update_artifact_head(eighth);
    check_case("eighth-parent", true);
    if (!file_contains(format_alloc("%s/log", runner_temp), "distance 8,"))
    {
        fail("eighth-parent did not report distance 8");
    }
    check_case("changed-proof", false);
    check_case("missing-proof", false);
    check_case("second-parent-receipt", false);
    check_case("ninth-parent-receipt", false);
    unsetenv("OTHER_PARENT");
    const char* unreachable[2] = { side, ninth };
    for (size_t i = 0; i < 2; i += 1)
    {
        set_env("PARENT", unreachable[i]);
        update_run_head(unreachable[i]);
        update_artifact_head(unreachable[i]);
        char scenario[256];
        snprintf(scenario, sizeof(scenario), "unreachable-%s", unreachable[i]);
        check_case(scenario, false);
    }
    set_env("PARENT", parent);
    if (!copy_text(format_alloc("%s/artifact.good", work), format_alloc("%s/artifact.json", work)))
    {
        fail("cannot restore artifact fixture");
    }
    const char* run_mutations[] = {
        ".conclusion=\"failure\"", ".status=\"in_progress\"", ".event=\"pull_request\"", ".head_branch=\"main\"",
        ".head_sha=\"sibling\"", ".repository.id=43", ".head_repository.id=43",
        ".path=\".github/workflows/other.yml\"", ".id=51", ".run_attempt=2"
    };
    for (size_t i = 0; i < sizeof(run_mutations) / sizeof(run_mutations[0]); i += 1)
    {
        must_shell("cd '%s' && jq '.workflow_runs[] |= (%s)' run.good > run.json", work, run_mutations[i]);
        char scenario[256];
        snprintf(scenario, sizeof(scenario), "run-%zu", i + 1);
        check_case(scenario, false);
    }
    if (!copy_text(format_alloc("%s/run.good", work), format_alloc("%s/run.json", work)))
    {
        fail("cannot restore run fixture");
    }
    const char* artifact_mutations[] = {
        ".expired=true", ".name=\"compiler-objects-vector-thread-O3-1\"", ".workflow_run.id=51",
        ".workflow_run.head_sha=\"old\"", ".digest=\"sha256:bad\"", ".size_in_bytes=536870913"
    };
    for (size_t i = 0; i < sizeof(artifact_mutations) / sizeof(artifact_mutations[0]); i += 1)
    {
        must_shell("cd '%s' && jq '.artifacts[] |= (%s)' artifact.good > artifact.json", work, artifact_mutations[i]);
        char scenario[256];
        snprintf(scenario, sizeof(scenario), "artifact-%zu", i + 1);
        check_case(scenario, false);
    }
    if (!copy_text(format_alloc("%s/artifact.good", work), format_alloc("%s/artifact.json", work)))
    {
        fail("cannot restore artifact fixture");
    }
    must_shell("printf 'altered' >> '%s/archive.zip'", work);
    check_case("changed-archive", false);
    if (!file_contains(format_alloc("%s/log", runner_temp), "failed SHA-256 verification"))
    {
        fail("changed-archive did not report digest failure");
    }
    must_shell("cd '%s' && rm -f archive.zip && printf 'unexpected entry' > unexpected && zip -q archive.zip unexpected", work);
    char* changed_digest = capture("sha256sum '%s/archive.zip' | cut -c 1-64", work);
    must_shell("cd '%s' && jq --arg digest 'sha256:%s' '.artifacts[0].digest=$digest' artifact.good > artifact.json", work, changed_digest);
    free(changed_digest);
    check_case("unknown-archive-member", false);
    must_shell("cd '%s' && rm -f archive.zip && (cd records && zip -q '%s/archive.zip' a/b/*) && touch checker-0000000000000000000000000000000000000000000000000000000000000001-0000000000000000000000000000000000000000000000000000000000000002.zst && zip -q archive.zip checker-0000000000000000000000000000000000000000000000000000000000000001-0000000000000000000000000000000000000000000000000000000000000002.zst", work, work);
    changed_digest = capture("sha256sum '%s/archive.zip' | cut -c 1-64", work);
    must_shell("cd '%s' && jq --arg digest 'sha256:%s' '.artifacts[0].digest=$digest' artifact.good > artifact.json", work, changed_digest);
    free(changed_digest);
    check_case("checker-entry", false);
    refresh_archive();
    set_env("BUSTER_VECTOR_ITEM", "a2");
    check_case("address-item-2", false);
    set_env("BUSTER_VECTOR_ITEM", "a1");
    char launcher_line[PATH_MAX + 128];
    snprintf(launcher_line, sizeof(launcher_line), "BUSTER_QUEUE_OBJECT_LAUNCHER=%s", tool_path);
    if (!file_has_line(format_alloc("%s/env", runner_temp), launcher_line))
    {
        fail("address-item-2 did not record its launcher");
    }
    snprintf(launcher_line, sizeof(launcher_line), "BUSTER_CI_OBJECT_LAUNCHER=%s", tool_path);
    if (!file_has_line(format_alloc("%s/env", runner_temp), launcher_line))
    {
        fail("address-item-2 did not record its compiler launcher");
    }
    set_env("BUSTER_VECTOR_ITEM", "fl1");
    check_case("linker-fuzz-item", true);
    set_env("BUSTER_VECTOR_ITEM", "fl2");
    check_case("linker-fuzz-item-2", false);
    set_env("BUSTER_VECTOR_ITEM", "a1");
    must_write(format_alloc("%s/fail_downloads", work), "1\n");
    check_case("retry-transient-failure", true);
    if (!file_contains(format_alloc("%s/log", runner_temp), "download attempt 1/2 failed (exit 1") ||
        !file_contains(format_alloc("%s/log", runner_temp), "simulated artifact download failure"))
    {
        fail("transient download failure was not diagnosed");
    }
    must_write(format_alloc("%s/fail_downloads", work), "2\n");
    set_env("FIXTURE_DOWNLOAD_EXIT", "124");
    check_case("retry-timeout", false);
    if (!file_contains(format_alloc("%s/log", runner_temp), "timed out after"))
    {
        fail("download timeout was not diagnosed");
    }
    unsetenv("FIXTURE_DOWNLOAD_EXIT");
    must_shell("rm -f '%s/fail_downloads'", work);
    set_env("BUSTER_SANITIZER", "none");
    set_env("BUSTER_VECTOR_ITEM", "n1");
    check_case("queue-plain", true);
    char* saved = format_alloc("%s/gh-requests", runner_temp);
    if (!file_contains(saved, "artifacts?name=compiler-objects-vector-none-O3-1&") ||
        !file_contains(saved, "artifacts?name=compiler-objects-vector-thread-O3-1&"))
    {
        fail("queue-plain did not look up the expected rows");
    }
    free(saved);
    set_env("BUSTER_VECTOR_ITEM", "n2");
    check_case("queue-plain-consumer", false);
    if (!file_has_line(format_alloc("%s/env", runner_temp), launcher_line))
    {
        fail("queue-plain-consumer did not record its launcher");
    }
    set_env("GITHUB_EVENT_NAME", "pull_request");
    set_env("BUSTER_SANITIZER", "none");
    set_env("BUSTER_VECTOR_ITEM", "n1");
    check_case("pull-request-plain", true);
    saved = format_alloc("%s/gh-requests", runner_temp);
    if (!file_contains(saved, "artifacts?name=compiler-objects-vector-none-O3-1&") ||
        file_contains(saved, "artifacts?name=compiler-objects-vector-address-") ||
        file_contains(saved, "artifacts?name=compiler-objects-vector-memory-") ||
        file_contains(saved, "artifacts?name=compiler-objects-vector-thread-"))
    {
        fail("pull-request-plain looked up a sanitizer archive");
    }
    free(saved);
    set_env("GITHUB_EVENT_NAME", "merge_group");
    set_env("BUSTER_SANITIZER", "address");
    set_env("BUSTER_VECTOR_ITEM", "a1");
    must_shell("mkdir '%s/pull-request-sanitizer'", work);
    if (run_shell("cd '%s/repo' && GITHUB_EVENT_NAME=pull_request RUNNER_TEMP='%s/pull-request-sanitizer' GITHUB_ENV='%s/pull-request-sanitizer/env' '%s' setup > /dev/null 2>&1", work, work, work, tool_path) == 0)
    {
        fail("pull-request sanitizer setup was accepted");
    }
    int publish_status = run_shell("cd '%s/repo' && GITHUB_EVENT_NAME=pull_request RUNNER_TEMP='%s/pull-request-plain' GITHUB_OUTPUT=/dev/null '%s' publish > /dev/null 2>&1", work, work, tool_path);
    if (publish_status != 2)
    {
        fail("pull-request publish exit status was %d", publish_status);
    }
    must_shell("mv '%s/tool.tar.gz' '%s/tool.unavailable'", work, work);
    check_case("unavailable-tool", false);
    char* direct = capture("RUNNER_TEMP='%s/unavailable-tool' '%s' /bin/echo direct", work, tool_path);
    if (strcmp(direct, "direct") != 0)
    {
        fail("direct launcher mode printed %s", direct);
    }
    free(direct);
    free(tree);
    free(side);
    free(merge);
    free(parent);
    free(eighth);
    free(ninth);
    free(tool_digest);
    free(digest);
    free(head_sha);
    free(run_good);
    printf("first-parent object fixtures passed\n");
    return 0;
}
